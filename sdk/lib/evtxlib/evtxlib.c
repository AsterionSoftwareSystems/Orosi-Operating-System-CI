/*
 * PROJECT:     LiberNT event log
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     .evtx (Windows XML Event Log) codec and log store, shared by wevtapi and wevtsvc
 * COPYRIGHT:   Copyright 2026 LeewayOpenSoftware
 */

/*
 * Layout, after the public format documentation (libevtx "Windows XML Event Log (EVTX)"):
 * a 4096-byte file header block, then 64 KiB chunks. A chunk has a 128-byte header, a
 * 64-entry string bucket table and a 32-entry template table (512 bytes in all), then
 * event records. A record carries one Binary XML fragment. Offsets inside the Binary
 * XML are relative to the chunk. Records are written as template instances of the
 * classic event tree with typed substitutions; the reader also takes the templates,
 * substitutions and embedded Binary XML written by the Windows event log service.
 */

#define WIN32_NO_STATUS
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>
#include <windef.h>
#include <winbase.h>
#include <winnls.h>
#include <sddl.h>
#undef WIN32_NO_STATUS
typedef LONG NTSTATUS;          /* as in the NDK: the store API is shared with evtlib */
#include <ntstatus.h>
#ifndef NT_SUCCESS
#define NT_SUCCESS(s) ((NTSTATUS)(s) >= 0)
#endif

#include "evtxlib.h"
#include "evtxstore.h"

#define EVTX_BLOCK          EVTX_FILE_HEADER_SIZE
#define EVTX_CHUNK          EVTX_CHUNK_SIZE
#define EVTX_CHUNK_TABLES   EVTX_CHUNK_DATA_START
#define EVTX_RECORD_MAGIC   0x00002a2a
#define EVTX_MAX_DEPTH      64
#define EVTX_MAX_WORK       20000              /* tokens, nodes and substitutions per record */
#define EVTX_MAX_TEXT       (4 * 1024 * 1024)  /* bytes of character content per record */
#define EVT_FILETIME_1970   EVTX_FILETIME_1970

#ifndef ARRAY_SIZE
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#endif
#define WARN(...) do { } while (0)

static const char file_magic[8] = { 'E', 'l', 'f', 'F', 'i', 'l', 'e', 0 };
static const char chunk_magic[8] = { 'E', 'l', 'f', 'C', 'h', 'n', 'k', 0 };

static void *heap_alloc(SIZE_T n) { return HeapAlloc(GetProcessHeap(), 0, n); }
static void *heap_alloc_zero(SIZE_T n) { return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, n); }
static void *heap_realloc(void *p, SIZE_T n)
{
    return p ? HeapReAlloc(GetProcessHeap(), 0, p, n) : HeapAlloc(GetProcessHeap(), 0, n);
}
static void heap_free(void *p) { if (p) HeapFree(GetProcessHeap(), 0, p); }

VOID EvtxFree(PVOID Ptr) { heap_free(Ptr); }

static WCHAR *evt_strdupW(const WCHAR *s)
{
    WCHAR *r = heap_alloc((lstrlenW(s) + 1) * sizeof(WCHAR));
    if (r) lstrcpyW(r, s);
    return r;
}

/* The classic record's Level, Keywords and time, as wevtapi renders them */
static BYTE evt_record_level(const EVENTLOGRECORD *r)
{
    switch (r->EventType)
    {
    case EVENTLOG_ERROR_TYPE:        return 2;
    case EVENTLOG_WARNING_TYPE:      return 3;
    case EVENTLOG_AUDIT_SUCCESS:
    case EVENTLOG_AUDIT_FAILURE:     return 0;
    default:                         return 4;
    }
}

static ULONGLONG evt_record_keywords(const EVENTLOGRECORD *r)
{
    if (r->EventType == EVENTLOG_AUDIT_SUCCESS) return 0x8020000000000000ULL;
    if (r->EventType == EVENTLOG_AUDIT_FAILURE) return 0x8010000000000000ULL;
    return 0x0080000000000000ULL;
}

static ULONGLONG evt_record_filetime(const EVENTLOGRECORD *r)
{
    return EVT_FILETIME_1970 + (ULONGLONG)r->TimeGenerated * 10000000;
}

/* --------------------------------------------------------------------------
 * CRC32 (IEEE 802.3, as zlib)
 * -------------------------------------------------------------------------- */

static DWORD crc_table[256];

static void crc_init(void)
{
    DWORD i, j, c;

    if (crc_table[1]) return;
    for (i = 0; i < 256; i++)
    {
        for (c = i, j = 0; j < 8; j++)
            c = (c & 1) ? 0xEDB88320 ^ (c >> 1) : c >> 1;
        crc_table[i] = c;
    }
}

/* state starts at 0xFFFFFFFF; the CRC is ~state */
static DWORD crc_update(DWORD state, const BYTE *p, SIZE_T n)
{
    crc_init();
    while (n--)
        state = crc_table[(state ^ *p++) & 0xFF] ^ (state >> 8);
    return state;
}

static DWORD crc32(const BYTE *p, SIZE_T n)
{
    return ~crc_update(0xFFFFFFFF, p, n);
}

static WORD get16(const BYTE *p) { return p[0] | (p[1] << 8); }
static DWORD get32(const BYTE *p) { return get16(p) | ((DWORD)get16(p + 2) << 16); }
static ULONGLONG get64(const BYTE *p) { return get32(p) | ((ULONGLONG)get32(p + 4) << 32); }

/* --------------------------------------------------------------------------
 * Writer
 * -------------------------------------------------------------------------- */


static WORD name_hash(const WCHAR *name, DWORD len)
{
    DWORD hash = 0, i;

    for (i = 0; i < len; i++)
        hash = hash * 65599 + name[i];
    return (WORD)hash;
}

static void put(EVTX_CHUNK_WRITER *w, const void *data, DWORD n)
{
    if (w->overflow || n > EVTX_CHUNK - w->pos)
    {
        w->overflow = TRUE;
        return;
    }
    memcpy(w->chunk + w->pos, data, n);
    w->pos += n;
}

static void put8(EVTX_CHUNK_WRITER *w, BYTE v) { put(w, &v, 1); }

static void put16(EVTX_CHUNK_WRITER *w, WORD v)
{
    BYTE b[2] = { (BYTE)v, (BYTE)(v >> 8) };
    put(w, b, 2);
}

static void put32(EVTX_CHUNK_WRITER *w, DWORD v)
{
    put16(w, (WORD)v);
    put16(w, (WORD)(v >> 16));
}

static void put64(EVTX_CHUNK_WRITER *w, ULONGLONG v)
{
    put32(w, (DWORD)v);
    put32(w, (DWORD)(v >> 32));
}

static void patch32(EVTX_CHUNK_WRITER *w, DWORD at, DWORD v)
{
    if (w->overflow || at + 4 > EVTX_CHUNK) return;
    w->chunk[at] = (BYTE)v;
    w->chunk[at + 1] = (BYTE)(v >> 8);
    w->chunk[at + 2] = (BYTE)(v >> 16);
    w->chunk[at + 3] = (BYTE)(v >> 24);
}

/* A name: the offset of an existing definition in this chunk, or a new one right here */
static void put_name(EVTX_CHUNK_WRITER *w, const WCHAR *name)
{
    DWORD len = lstrlenW(name), off, bucket, guard;
    WORD hash = name_hash(name, len);

    bucket = hash % 64;
    for (off = get32(w->chunk + 128 + bucket * 4), guard = 0;
         off >= EVTX_CHUNK_TABLES && w->pos >= 8 && off <= w->pos - 8 && guard < 1024;
         off = get32(w->chunk + off), guard++)
    {
        if (get16(w->chunk + off + 4) == hash && get16(w->chunk + off + 6) == len &&
            len <= (w->pos - off - 8) / sizeof(WCHAR) && !memcmp(w->chunk + off + 8, name, len * sizeof(WCHAR)))
        {
            put32(w, off);
            return;
        }
    }
    off = w->pos + 4;
    put32(w, off);
    put32(w, get32(w->chunk + 128 + bucket * 4));    /* chain to the previous head */
    put16(w, hash);
    put16(w, (WORD)len);
    put(w, name, len * sizeof(WCHAR));
    put16(w, 0);
    if (!w->overflow)
        patch32(w, 128 + bucket * 4, off);
}

static void put_text(EVTX_CHUNK_WRITER *w, const WCHAR *text, DWORD len)
{
    if (len > 0xFFFF) len = 0xFFFF;
    put8(w, 0x05);      /* value text */
    put8(w, 0x01);      /* string */
    put16(w, (WORD)len);
    put(w, text, len * sizeof(WCHAR));
}

/* Value types of substitutions (libevtx "value types") */
#define VT_STRING       0x01
#define VT_UINT8        0x04
#define VT_UINT16       0x06
#define VT_UINT64       0x0A
#define VT_BINARY       0x0E
#define VT_FILETIME     0x11
#define VT_SID          0x13
#define VT_HEXINT64     0x15

/* Substitution indexes of the classic event template */
enum
{
    SUB_PROVIDER, SUB_QUALIFIERS, SUB_EVENTID, SUB_LEVEL, SUB_TASK, SUB_KEYWORDS, SUB_TIME,
    SUB_RECORDID, SUB_CHANNEL, SUB_COMPUTER, SUB_SID, SUB_BINARY, SUB_STRINGS
};

/* Opens an element; returns the offset of its size field. The caller writes the attributes. */
static DWORD open_element(EVTX_CHUNK_WRITER *w, const WCHAR *name, BOOL attrs, DWORD *list_at)
{
    DWORD size_at;

    put8(w, attrs ? 0x41 : 0x01);
    put16(w, 0xFFFF);                    /* no dependency */
    size_at = w->pos;
    put32(w, 0);
    put_name(w, name);
    if (attrs)
    {
        *list_at = w->pos;
        put32(w, 0);
    }
    return size_at;
}

static void end_attributes(EVTX_CHUNK_WRITER *w, DWORD list_at)
{
    patch32(w, list_at, w->pos - list_at - 4);
}

static void put_sub(EVTX_CHUNK_WRITER *w, BOOL optional, WORD index, BYTE type)
{
    put8(w, optional ? 0x0E : 0x0D);
    put16(w, index);
    put8(w, type);
}

static void close_element(EVTX_CHUNK_WRITER *w, DWORD size_at, BOOL empty)
{
    if (!empty)
        put8(w, 0x04);                   /* end element */
    patch32(w, size_at, w->pos - size_at - 4);
}

/* <name>%index</name> */
static void sub_element(EVTX_CHUNK_WRITER *w, const WCHAR *name, BOOL optional, WORD index, BYTE type)
{
    DWORD at = open_element(w, name, FALSE, NULL);
    put8(w, 0x02);
    put_sub(w, optional, index, type);
    close_element(w, at, FALSE);
}

/* <name attr="%index"/> */
static void sub_attr_element(EVTX_CHUNK_WRITER *w, const WCHAR *name, const WCHAR *attr, BOOL optional, WORD index,
                             BYTE type)
{
    DWORD list_at, at = open_element(w, name, TRUE, &list_at);
    put8(w, 0x06);
    put_name(w, attr);
    put_sub(w, optional, index, type);
    end_attributes(w, list_at);
    put8(w, 0x03);                       /* close empty element */
    close_element(w, at, TRUE);
}

/* <name>text</name> or <name/> */
static void text_element(EVTX_CHUNK_WRITER *w, const WCHAR *name, const WCHAR *text)
{
    DWORD at = open_element(w, name, FALSE, NULL);
    if (text)
    {
        put8(w, 0x02);
        put_text(w, text, lstrlenW(text));
        close_element(w, at, FALSE);
    }
    else
    {
        put8(w, 0x03);
        close_element(w, at, TRUE);
    }
}

/* The template body: the same tree evt_event_xml renders, values as substitutions */
static void put_template_body(EVTX_CHUNK_WRITER *w, DWORD nstrings)
{
    DWORD list_at, ev, sys, at, i;

    put8(w, 0x0F); put8(w, 1); put8(w, 1); put8(w, 0);       /* fragment header 1.1 */
    ev = open_element(w, L"Event", TRUE, &list_at);
    put8(w, 0x06);
    put_name(w, L"xmlns");
    put_text(w, L"http://schemas.microsoft.com/win/2004/08/events/event", 53);
    end_attributes(w, list_at);
    put8(w, 0x02);
    sys = open_element(w, L"System", FALSE, NULL);
    put8(w, 0x02);
    sub_attr_element(w, L"Provider", L"Name", FALSE, SUB_PROVIDER, VT_STRING);
    at = open_element(w, L"EventID", TRUE, &list_at);
    put8(w, 0x06);
    put_name(w, L"Qualifiers");
    put_sub(w, FALSE, SUB_QUALIFIERS, VT_UINT16);
    end_attributes(w, list_at);
    put8(w, 0x02);
    put_sub(w, FALSE, SUB_EVENTID, VT_UINT16);
    close_element(w, at, FALSE);
    text_element(w, L"Version", L"0");
    sub_element(w, L"Level", FALSE, SUB_LEVEL, VT_UINT8);
    sub_element(w, L"Task", FALSE, SUB_TASK, VT_UINT16);
    text_element(w, L"Opcode", L"0");
    sub_element(w, L"Keywords", FALSE, SUB_KEYWORDS, VT_HEXINT64);
    sub_attr_element(w, L"TimeCreated", L"SystemTime", FALSE, SUB_TIME, VT_FILETIME);
    sub_element(w, L"EventRecordID", FALSE, SUB_RECORDID, VT_UINT64);
    text_element(w, L"Correlation", NULL);
    sub_element(w, L"Channel", FALSE, SUB_CHANNEL, VT_STRING);
    sub_element(w, L"Computer", FALSE, SUB_COMPUTER, VT_STRING);
    sub_attr_element(w, L"Security", L"UserID", TRUE, SUB_SID, VT_SID);
    close_element(w, sys, FALSE);
    at = open_element(w, L"EventData", FALSE, NULL);
    put8(w, 0x02);
    for (i = 0; i < nstrings; i++)
        sub_element(w, L"Data", FALSE, (WORD)(SUB_STRINGS + i), VT_STRING);
    sub_element(w, L"Binary", TRUE, SUB_BINARY, VT_BINARY);
    close_element(w, at, FALSE);
    close_element(w, ev, FALSE);
    put8(w, 0x00);                       /* end of stream */
}

/* Template of a record shape (number of insertion strings), defined once per chunk */
static void put_template_instance(EVTX_CHUNK_WRITER *w, DWORD nstrings)
{
    DWORD i, def = 0, size_at, body, bucket;
    GUID guid = { 0x45767478, 0x434c, 0x5353, { 'L', 'i', 'b', 'e', 'r', 'N', 'T', 0 } };

    guid.Data3 = (WORD)nstrings;         /* one template per shape */
    for (i = 0; i < w->ntemplates; i++)
        if (w->template_strings[i] == nstrings) def = w->template_offsets[i];

    put8(w, 0x0C);                       /* template instance */
    put8(w, 0x01);
    put32(w, guid.Data1);
    if (def)
    {
        put32(w, def);
        return;
    }
    def = w->pos + 4;
    put32(w, def);
    bucket = guid.Data1 % 32;
    put32(w, get32(w->chunk + 384 + bucket * 4));   /* chain to the previous template */
    put(w, &guid, sizeof(guid));
    size_at = w->pos;
    put32(w, 0);
    body = w->pos;
    put_template_body(w, nstrings);
    patch32(w, size_at, w->pos - body);
    if (!w->overflow && w->ntemplates < ARRAY_SIZE(w->template_offsets))
    {
        patch32(w, 384 + bucket * 4, def);
        w->template_strings[w->ntemplates] = nstrings;
        w->template_offsets[w->ntemplates++] = def;
    }
}

static const WCHAR *rec_string(const EVENTLOGRECORD *r, DWORD n)
{
    const WCHAR *p = (const WCHAR *)((const BYTE *)r + r->StringOffset);
    const WCHAR *end = (const WCHAR *)((const BYTE *)r + r->Length);

    while (n--)
    {
        while (p < end && *p) p++;
        if (++p >= end) return NULL;
    }
    return p < end ? p : NULL;
}

static void format_time(ULONGLONG filetime, WCHAR *out, SIZE_T count)
{
    FILETIME ft;
    SYSTEMTIME st;

    ft.dwLowDateTime = (DWORD)filetime;
    ft.dwHighDateTime = (DWORD)(filetime >> 32);
    if (!FileTimeToSystemTime(&ft, &st))
        memset(&st, 0, sizeof(st));
    _snwprintf(out, count - 1, L"%04u-%02u-%02uT%02u:%02u:%02u.%07luZ", st.wYear, st.wMonth, st.wDay,
               st.wHour, st.wMinute, st.wSecond, (ULONG)(filetime % 10000000));
    out[count - 1] = 0;
}

#define MAX_EXPORT_STRINGS 256

/* One record: a template instance and its substitution values */
static void put_event(EVTX_CHUNK_WRITER *w, const EVENTLOGRECORD *r, const WCHAR *channel)
{
    const WCHAR *source = (const WCHAR *)(r + 1);
    const WCHAR *computer = source + lstrlenW(source) + 1;
    const WCHAR *strings[MAX_EXPORT_STRINGS];
    const void *data[SUB_STRINGS + MAX_EXPORT_STRINGS];
    DWORD size[SUB_STRINGS + MAX_EXPORT_STRINGS];
    BYTE type[SUB_STRINGS + MAX_EXPORT_STRINGS];
    WORD qual = (WORD)(r->EventID >> 16), id = (WORD)r->EventID, task = r->EventCategory;
    BYTE level = evt_record_level(r);
    ULONGLONG keywords = evt_record_keywords(r), time = evt_record_filetime(r), recid = r->RecordNumber;
    DWORD nstrings, count, i;

    for (nstrings = 0; nstrings < r->NumStrings && nstrings < MAX_EXPORT_STRINGS; nstrings++)
        if (!(strings[nstrings] = rec_string(r, nstrings))) break;

    put8(w, 0x0F); put8(w, 1); put8(w, 1); put8(w, 0);       /* fragment header 1.1 */
    put_template_instance(w, nstrings);

#define SET(i, t, p, n) (type[i] = (t), data[i] = (p), size[i] = (n))
    SET(SUB_PROVIDER, VT_STRING, source, lstrlenW(source) * sizeof(WCHAR));
    SET(SUB_QUALIFIERS, VT_UINT16, &qual, 2);
    SET(SUB_EVENTID, VT_UINT16, &id, 2);
    SET(SUB_LEVEL, VT_UINT8, &level, 1);
    SET(SUB_TASK, VT_UINT16, &task, 2);
    SET(SUB_KEYWORDS, VT_HEXINT64, &keywords, 8);
    SET(SUB_TIME, VT_FILETIME, &time, 8);
    SET(SUB_RECORDID, VT_UINT64, &recid, 8);
    SET(SUB_CHANNEL, VT_STRING, channel, lstrlenW(channel) * sizeof(WCHAR));
    SET(SUB_COMPUTER, VT_STRING, computer, lstrlenW(computer) * sizeof(WCHAR));
    if (r->UserSidLength)
        SET(SUB_SID, VT_SID, (const BYTE *)r + r->UserSidOffset, r->UserSidLength);
    else
        SET(SUB_SID, 0, NULL, 0);        /* null: the optional UserID is left out */
    if (r->DataLength)
        SET(SUB_BINARY, VT_BINARY, (const BYTE *)r + r->DataOffset, r->DataLength);
    else
        SET(SUB_BINARY, 0, NULL, 0);
    for (i = 0; i < nstrings; i++)
        SET(SUB_STRINGS + i, VT_STRING, strings[i], lstrlenW(strings[i]) * sizeof(WCHAR));
#undef SET
    count = SUB_STRINGS + nstrings;
    put32(w, count);
    for (i = 0; i < count; i++)
    {
        put16(w, (WORD)(size[i] > 0xFFFF ? 0xFFFF : size[i]));
        put8(w, type[i]);
        put8(w, 0);
    }
    for (i = 0; i < count; i++)
        put(w, data[i], size[i] > 0xFFFF ? 0xFFFF : size[i]);
}


/* --------------------------------------------------------------------------
 * Chunk writer API
 * -------------------------------------------------------------------------- */

VOID EvtxChunkInit(EVTX_CHUNK_WRITER *w, BYTE *chunk)
{
    memset(w, 0, sizeof(*w));
    w->chunk = chunk;
    memset(chunk, 0, EVTX_CHUNK);
    w->pos = w->used = EVTX_CHUNK_TABLES;
}

/* Continues a chunk read back from a file: records up to End stay, appends go after them */
BOOL EvtxChunkResume(EVTX_CHUNK_WRITER *w, BYTE *chunk, DWORD end)
{
    DWORD off = EVTX_CHUNK_TABLES, size, bucket, def, guard;
    ULONGLONG id, written;

    memset(w, 0, sizeof(*w));
    w->chunk = chunk;
    if (memcmp(chunk, chunk_magic, 8) || end < EVTX_CHUNK_TABLES || end > EVTX_CHUNK)
        return FALSE;
    while (EvtxChunkNextRecord(chunk, end, &off, &size, &id, &written))
    {
        if (!w->records) w->first_id = id;
        w->last_id = id;
        w->last_record = off;
        w->records++;
        off += size;
    }
    w->pos = w->used = off;
    memset(chunk + off, 0, EVTX_CHUNK - off);
    /* the templates this writer defined: ours carry 'xtvE' 'LC' and the shape in Data3 */
    for (bucket = 0; bucket < 32; bucket++)
    {
        for (def = get32(chunk + 384 + bucket * 4), guard = 0;
             def >= EVTX_CHUNK_TABLES && off >= 24 && def <= off - 24 && guard < 64;
             def = get32(chunk + def), guard++)
        {
            if (get32(chunk + def + 4) == 0x45767478 && get16(chunk + def + 8) == 0x434c &&
                w->ntemplates < ARRAY_SIZE(w->template_offsets))
            {
                w->template_strings[w->ntemplates] = get16(chunk + def + 10);
                w->template_offsets[w->ntemplates++] = def;
            }
        }
    }
    return TRUE;
}

EVTX_ADD_RESULT EvtxChunkAddRecord(EVTX_CHUNK_WRITER *w, const EVENTLOGRECORD *r, PCWSTR channel,
                                   ULONGLONG id, ULONGLONG written)
{
    BYTE saved[EVTX_CHUNK_TABLES];
    DWORD start = w->used, saved_templates = w->ntemplates;

    memcpy(saved, w->chunk, EVTX_CHUNK_TABLES);
    w->pos = start;
    w->overflow = FALSE;
    put32(w, EVTX_RECORD_MAGIC);
    put32(w, 0);
    put64(w, id);
    put64(w, written);
    put_event(w, r, channel ? channel : L"");
    put8(w, 0x00);
    while (!w->overflow && ((w->pos + 4 - start) & 7))
        put8(w, 0);
    put32(w, w->pos + 4 - start);        /* trailing copy of the size */
    if (!w->overflow)
    {
        patch32(w, start + 4, w->pos - start);
        if (!w->records) w->first_id = id;
        w->last_id = id;
        w->last_record = start;
        w->used = w->pos;
        w->records++;
        return EVTX_ADD_OK;
    }
    /* undo the names and templates this record defined */
    memcpy(w->chunk, saved, EVTX_CHUNK_TABLES);
    w->ntemplates = saved_templates;
    memset(w->chunk + start, 0, EVTX_CHUNK - start);
    w->pos = w->used = start;
    w->overflow = FALSE;
    return w->records ? EVTX_ADD_FULL : EVTX_ADD_TOO_BIG;
}

/* Chunk header and checksums for what the chunk holds now (may be called again after more records) */
VOID EvtxChunkFinish(EVTX_CHUNK_WRITER *w)
{
    BYTE *c = w->chunk;
    DWORD state, pos = w->pos;

    w->overflow = FALSE;
    memcpy(c, chunk_magic, 8);
    w->pos = 8;
    put64(w, w->first_id);               /* first/last event record number */
    put64(w, w->last_id);
    put64(w, w->first_id);               /* first/last event record identifier */
    put64(w, w->last_id);
    put32(w, 128);                       /* header size */
    put32(w, w->last_record);
    put32(w, w->used);                   /* free space offset */
    put32(w, crc32(c + EVTX_CHUNK_TABLES, w->used - EVTX_CHUNK_TABLES));
    /* header checksum: bytes 0-119 and the tables 128-511 */
    state = crc_update(0xFFFFFFFF, c, 120);
    state = crc_update(state, c + 128, EVTX_CHUNK_TABLES - 128);
    w->pos = 124;
    put32(w, ~state);
    w->pos = pos;
}

VOID EvtxBuildFileHeader(BYTE *header, ULONGLONG first_chunk, ULONGLONG last_chunk, ULONGLONG next_id,
                         DWORD chunk_count, DWORD flags)
{
    EVTX_CHUNK_WRITER w = { 0 };

    memset(header, 0, EVTX_BLOCK);
    memcpy(header, file_magic, 8);
    w.chunk = header;
    w.pos = 8;
    put64(&w, first_chunk);
    put64(&w, last_chunk);
    put64(&w, next_id);
    put32(&w, 128);                                  /* header size */
    put16(&w, 1);                                    /* minor version: 3.1 reads everywhere */
    put16(&w, 3);                                    /* major version */
    put16(&w, EVTX_BLOCK);
    put16(&w, (WORD)chunk_count);
    w.pos = 120;
    put32(&w, flags);
    put32(&w, crc32(header, 120));
}

/* --------------------------------------------------------------------------
 * Reader: Binary XML to a small tree
 * -------------------------------------------------------------------------- */

struct xnode
{
    WCHAR *name;
    struct xnode *attrs;         /* name + text */
    struct xnode *children;
    struct xnode *next;
    WCHAR *text;                 /* character content */
    SIZE_T text_len;
    BOOL empty;                  /* closed with the empty-element token: rendered as <x/> */
    BOOL omit;                   /* only content was an empty optional substitution: not rendered */
    BOOL array;                  /* text came from a string array: items are NUL separated */
};

struct bxml_value
{
    BYTE type;
    WORD size;
    const BYTE *data;
};

struct bxml
{
    const BYTE *chunk;           /* the whole chunk: offsets are relative to it */
    DWORD chunk_size;
    int depth;
    BOOL error;
    DWORD work;                  /* against template fan-out: a record is malformed past the budget */
    SIZE_T text;
};

static BOOL spend(struct bxml *b)
{
    if (++b->work > EVTX_MAX_WORK)
        b->error = TRUE;
    return !b->error;
}

static void free_tree(struct xnode *n)
{
    while (n)
    {
        struct xnode *next = n->next;
        free_tree(n->attrs);
        free_tree(n->children);
        heap_free(n->name);
        heap_free(n->text);
        heap_free(n);
        n = next;
    }
}

static void append_text(struct bxml *b, struct xnode *n, const WCHAR *s, SIZE_T len)
{
    WCHAR *grown;

    if (!n || !len) return;
    if (len > EVTX_MAX_TEXT / sizeof(WCHAR) || b->text > EVTX_MAX_TEXT - len * sizeof(WCHAR))
    {
        b->error = TRUE;
        return;
    }
    b->text += len * sizeof(WCHAR);
    if (!(grown = heap_realloc(n->text, (n->text_len + len + 1) * sizeof(WCHAR))))
    {
        b->error = TRUE;
        return;
    }
    memcpy(grown + n->text_len, s, len * sizeof(WCHAR));
    n->text_len += len;
    grown[n->text_len] = 0;
    n->text = grown;
}

static void append_textA(struct bxml *b, struct xnode *n, const char *s)
{
    WCHAR buf[128];
    int len = MultiByteToWideChar(CP_ACP, 0, s, -1, buf, ARRAY_SIZE(buf));
    if (len > 1) append_text(b, n, buf, len - 1);
}

/* A name definition at chunk offset off */
static WCHAR *read_name(struct bxml *b, DWORD off)
{
    DWORD len;
    WCHAR *name;

    if (off < EVTX_CHUNK_TABLES || b->chunk_size < 8 || off > b->chunk_size - 8) goto bad;
    len = get16(b->chunk + off + 6);
    if (len + 1 > (b->chunk_size - off - 8) / sizeof(WCHAR)) goto bad;
    if (!(name = heap_alloc((len + 1) * sizeof(WCHAR)))) goto bad;
    memcpy(name, b->chunk + off + 8, len * sizeof(WCHAR));
    name[len] = 0;
    return name;
bad:
    b->error = TRUE;
    return NULL;
}

/* Reads a name reference at *pos; skips an inline definition */
static WCHAR *take_name(struct bxml *b, DWORD *pos, DWORD end)
{
    DWORD off;

    if (*pos + 4 > end) { b->error = TRUE; return NULL; }
    off = get32(b->chunk + *pos);
    *pos += 4;
    if (off == *pos)
    {
        if (off + 8 > end) { b->error = TRUE; return NULL; }
        *pos += 8 + (get16(b->chunk + off + 6) + 1) * sizeof(WCHAR);
        if (*pos > end) { b->error = TRUE; return NULL; }
    }
    return read_name(b, off);
}

static void format_filetime(struct bxml *b, struct xnode *n, ULONGLONG ft)
{
    WCHAR time[40];
    format_time(ft, time, ARRAY_SIZE(time));
    append_text(b, n, time, lstrlenW(time));
}

static void parse_fragment(struct bxml *b, DWORD *pos, DWORD end, const struct bxml_value *values, DWORD nvalues,
                           struct xnode *parent, BOOL single);

/* Text of one substitution value (type 0x21 adds a subtree instead) */
static void value_text(struct bxml *b, struct xnode *n, const struct bxml_value *v)
{
    const BYTE *d = v->data;
    char buf[64];
    DWORD i;

    if ((v->type & 0x80) && v->type != 0x81)
    {
        WARN("array value type %#x rendered as nothing\n", v->type);
        return;
    }
    switch (v->type)
    {
    case 0x00: return;
    case 0x01: case 0x81:                               /* UTF-16 (an array: NUL separated) */
    {
        DWORD len = v->size / sizeof(WCHAR);
        while (len && !((const WCHAR *)d)[len - 1]) len--;
        append_text(b, n, (const WCHAR *)d, len);
        if (v->type == 0x81 && n) n->array = TRUE;
        return;
    }
    case 0x02:
    {
        int len = MultiByteToWideChar(CP_ACP, 0, (const char *)d, v->size, NULL, 0);
        WCHAR *w = len > 0 ? heap_alloc(len * sizeof(WCHAR)) : NULL;
        if (w)
        {
            MultiByteToWideChar(CP_ACP, 0, (const char *)d, v->size, w, len);
            while (len && !w[len - 1]) len--;
            append_text(b, n, w, len);
            heap_free(w);
        }
        return;
    }
    case 0x03: if (v->size < 1) break; sprintf(buf, "%d", (signed char)d[0]); break;
    case 0x04: if (v->size < 1) break; sprintf(buf, "%u", d[0]); break;
    case 0x05: if (v->size < 2) break; sprintf(buf, "%d", (short)get16(d)); break;
    case 0x06: if (v->size < 2) break; sprintf(buf, "%u", get16(d)); break;
    case 0x07: if (v->size < 4) break; sprintf(buf, "%ld", (LONG)get32(d)); break;
    case 0x08: if (v->size < 4) break; sprintf(buf, "%lu", get32(d)); break;
    case 0x09: if (v->size < 8) break; sprintf(buf, "%I64d", (LONGLONG)get64(d)); break;
    case 0x0A: if (v->size < 8) break; sprintf(buf, "%I64u", get64(d)); break;
    case 0x0B: if (v->size < 4) break; { float f; memcpy(&f, d, 4); sprintf(buf, "%g", f); } break;
    case 0x0C: if (v->size < 8) break; { double f; memcpy(&f, d, 8); sprintf(buf, "%g", f); } break;
    case 0x0D: if (v->size < 4) break; strcpy(buf, get32(d) ? "true" : "false"); break;
    case 0x0E:
        for (i = 0; i < v->size; i++)
        {
            sprintf(buf, "%02X", d[i]);
            append_textA(b, n, buf);
        }
        return;
    case 0x0F:
        if (v->size < 16) break;
        sprintf(buf, "{%08lx-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x}", get32(d), get16(d + 4), get16(d + 6),
                d[8], d[9], d[10], d[11], d[12], d[13], d[14], d[15]);
        break;
    case 0x10:
        if (v->size == 8) sprintf(buf, "0x%I64x", get64(d));
        else if (v->size == 4) sprintf(buf, "0x%lx", get32(d));
        else return;
        break;
    case 0x11: if (v->size < 8) break; format_filetime(b, n, get64(d)); return;
    case 0x12:
    {
        SYSTEMTIME st;
        FILETIME ft;
        if (v->size < 16) break;
        memcpy(&st, d, sizeof(st));
        if (!SystemTimeToFileTime(&st, &ft)) break;
        format_filetime(b, n, ((ULONGLONG)ft.dwHighDateTime << 32) | ft.dwLowDateTime);
        return;
    }
    case 0x13:
    {
        WCHAR *str;
        if (v->size < 8 || !IsValidSid((PSID)d) || GetLengthSid((PSID)d) > v->size) break;
        if (ConvertSidToStringSidW((PSID)d, &str))
        {
            append_text(b, n, str, lstrlenW(str));
            LocalFree(str);
        }
        return;
    }
    case 0x14: if (v->size < 4) break; sprintf(buf, "0x%lx", get32(d)); break;
    case 0x15: if (v->size < 8) break; sprintf(buf, "0x%I64x", get64(d)); break;
    case 0x21:
    {
        /* embedded Binary XML: its offsets are still chunk relative */
        DWORD start = (DWORD)(d - b->chunk);
        parse_fragment(b, &start, start + v->size, NULL, 0, n, FALSE);
        return;
    }
    default:
        WARN("value type %#x not rendered\n", v->type);
        return;
    }
    append_textA(b, n, buf);
}

/* A value text token or a substitution, after its token byte, at *pos */
static BOOL parse_value_token(struct bxml *b, BYTE token, DWORD *pos, DWORD end, const struct bxml_value *values,
                              DWORD nvalues, struct xnode *n)
{
    static const WCHAR amp[] = L"&", lt[] = L"<", gt[] = L">", quot[] = L"\"", apos[] = L"'";
    WCHAR c, *name;
    DWORD len, index;

    if (!spend(b)) return FALSE;
    switch (token & 0x1F)
    {
    case 0x05:                                          /* value text: always a string */
        if (*pos + 3 > end || b->chunk[*pos] != 0x01) { b->error = TRUE; return FALSE; }
        len = get16(b->chunk + *pos + 1);
        *pos += 3;
        if (*pos + len * sizeof(WCHAR) > end) { b->error = TRUE; return FALSE; }
        append_text(b, n, (const WCHAR *)(b->chunk + *pos), len);
        *pos += len * sizeof(WCHAR);
        return TRUE;
    case 0x07:                                          /* CDATA */
        if (*pos + 2 > end) { b->error = TRUE; return FALSE; }
        len = get16(b->chunk + *pos);
        *pos += 2;
        if (*pos + len * sizeof(WCHAR) > end) { b->error = TRUE; return FALSE; }
        append_text(b, n, (const WCHAR *)(b->chunk + *pos), len);
        *pos += len * sizeof(WCHAR);
        return TRUE;
    case 0x08:                                          /* character reference */
        if (*pos + 2 > end) { b->error = TRUE; return FALSE; }
        c = get16(b->chunk + *pos);
        *pos += 2;
        append_text(b, n, &c, 1);
        return TRUE;
    case 0x09:                                          /* entity reference */
        if (!(name = take_name(b, pos, end))) return FALSE;
        if (!lstrcmpW(name, L"amp")) append_text(b, n, amp, 1);
        else if (!lstrcmpW(name, L"lt")) append_text(b, n, lt, 1);
        else if (!lstrcmpW(name, L"gt")) append_text(b, n, gt, 1);
        else if (!lstrcmpW(name, L"quot")) append_text(b, n, quot, 1);
        else if (!lstrcmpW(name, L"apos")) append_text(b, n, apos, 1);
        heap_free(name);
        return TRUE;
    case 0x0D:                                          /* normal substitution */
    case 0x0E:                                          /* optional substitution */
        if (*pos + 3 > end) { b->error = TRUE; return FALSE; }
        index = get16(b->chunk + *pos);
        *pos += 3;
        if (index < nvalues)
            value_text(b, n, &values[index]);
        return TRUE;
    }
    b->error = TRUE;
    return FALSE;
}

static BOOL is_value_token(BYTE t)
{
    t &= 0x1F;
    return t == 0x05 || t == 0x07 || t == 0x08 || t == 0x09 || t == 0x0D || t == 0x0E;
}

/* An optional substitution whose value is empty removes its element or attribute */
static BOOL optional_empty(struct bxml *b, DWORD pos, DWORD end, const struct bxml_value *values, DWORD nvalues)
{
    DWORD index;

    if (pos + 4 > end || (b->chunk[pos] & 0x1F) != 0x0E) return FALSE;
    index = get16(b->chunk + pos + 1);
    return index >= nvalues || !values[index].type || !values[index].size;
}

static struct xnode *parse_element(struct bxml *b, BYTE token, DWORD *pos, DWORD end,
                                   const struct bxml_value *values, DWORD nvalues)
{
    struct xnode *n, **attr_tail, **child_tail;
    DWORD list_end;
    BYTE t;

    if (++b->depth > EVTX_MAX_DEPTH || !spend(b) || *pos + 6 > end)
    {
        b->error = TRUE;
        return NULL;
    }
    if (!(n = heap_alloc_zero(sizeof(*n))))
    {
        b->error = TRUE;
        return NULL;
    }
    *pos += 2 + 4;                                      /* dependency, data size */
    n->name = take_name(b, pos, end);
    attr_tail = &n->attrs;
    child_tail = &n->children;
    if (token & 0x40)
    {
        if (*pos + 4 > end) goto bad;
        list_end = *pos + 4 + get32(b->chunk + *pos);
        *pos += 4;
        if (list_end > end) goto bad;
        while (!b->error && *pos < list_end && ((t = b->chunk[*pos]) & 0x1F) == 0x06)
        {
            struct xnode *a = heap_alloc_zero(sizeof(*a));
            BOOL skip;
            if (!a) goto bad;
            (*pos)++;
            a->name = take_name(b, pos, end);
            skip = optional_empty(b, *pos, end, values, nvalues);
            while (!b->error && *pos < end && is_value_token(b->chunk[*pos]) && (b->chunk[*pos] & 0x1F) != 0x06)
            {
                BYTE vt = b->chunk[(*pos)++];
                parse_value_token(b, vt, pos, end, values, nvalues, a);
            }
            if (skip) free_tree(a);
            else { *attr_tail = a; attr_tail = &a->next; }
        }
    }
    if (b->error || *pos >= end) goto bad;
    t = b->chunk[(*pos)++];
    if (t == 0x03)                                      /* close empty element */
    {
        n->empty = TRUE;
        b->depth--;
        return n;
    }
    if (t != 0x02) goto bad;
    while (!b->error && *pos < end)
    {
        t = b->chunk[(*pos)++];
        if (t == 0x04)                                  /* end element */
        {
            /* an element whose only content was an empty optional value is dropped, as on Win11 */
            if (n->omit && (n->text_len || n->children)) n->omit = FALSE;
            b->depth--;
            return n;
        }
        if ((t & 0x1F) == 0x01)
        {
            struct xnode *c = parse_element(b, t, pos, end, values, nvalues);
            if (!c) goto bad;
            *child_tail = c;
            child_tail = &c->next;
        }
        else if ((t & 0x1F) == 0x0E && optional_empty(b, *pos - 1, end, values, nvalues))
        {
            *pos += 3;
            n->omit = TRUE;
        }
        else if (is_value_token(t))
        {
            /* a BinXML substitution value adds child elements */
            struct xnode holder = { 0 };
            parse_value_token(b, t, pos, end, values, nvalues, &holder);
            if (holder.children)
            {
                *child_tail = holder.children;
                while (*child_tail) child_tail = &(*child_tail)->next;
            }
            append_text(b, n, holder.text, holder.text_len);
            if (holder.array) n->array = TRUE;
            heap_free(holder.text);
            free_tree(holder.attrs);
        }
        else if ((t & 0x1F) == 0x0A || (t & 0x1F) == 0x0B)
        {
            /* processing instruction target / data: skipped */
            if ((t & 0x1F) == 0x0A) heap_free(take_name(b, pos, end));
            else
            {
                if (*pos + 2 > end) goto bad;
                *pos += 2 + get16(b->chunk + *pos) * sizeof(WCHAR);
            }
        }
        else if (t == 0x0C)
        {
            (*pos)--;
            parse_fragment(b, pos, end, values, nvalues, n, TRUE);
            child_tail = &n->children;
            while (*child_tail) child_tail = &(*child_tail)->next;
        }
        else
            goto bad;
    }
bad:
    b->error = TRUE;
    free_tree(n);
    return NULL;
}

/* A template instance at *pos (token 0x0C): definition (inline or earlier) plus its values */
static void parse_template(struct bxml *b, DWORD *pos, DWORD end, struct xnode *parent)
{
    struct bxml_value *values = NULL;
    DWORD def, body, body_end, count, i, data;

    if (!spend(b) || *pos + 10 > end) { b->error = TRUE; return; }
    def = get32(b->chunk + *pos + 6);
    *pos += 10;
    if (def < EVTX_CHUNK_TABLES || b->chunk_size < 24 || def > b->chunk_size - 24) { b->error = TRUE; return; }
    body = def + 24;
    if (get32(b->chunk + def + 20) > b->chunk_size - body) { b->error = TRUE; return; }
    body_end = body + get32(b->chunk + def + 20);
    if (def == *pos)
        *pos = body_end;                                /* inline definition */

    if (*pos + 4 > end) { b->error = TRUE; return; }
    count = get32(b->chunk + *pos);
    *pos += 4;
    if (count > 0x10000 || *pos + count * 4 > end) { b->error = TRUE; return; }
    if (count && !(values = heap_alloc(count * sizeof(*values)))) { b->error = TRUE; return; }
    data = *pos + count * 4;
    for (i = 0; i < count; i++)
    {
        values[i].size = get16(b->chunk + *pos + i * 4);
        values[i].type = b->chunk[*pos + i * 4 + 2];
        values[i].data = b->chunk + data;
        data += values[i].size;
    }
    if (data > end)
    {
        heap_free(values);
        b->error = TRUE;
        return;
    }
    *pos = data;
    parse_fragment(b, &body, body_end, values, count, parent, FALSE);
    heap_free(values);
}

/* Tokens up to end of stream (0x00) or the limit; elements become children of parent */
static void parse_fragment(struct bxml *b, DWORD *pos, DWORD end, const struct bxml_value *values, DWORD nvalues,
                           struct xnode *parent, BOOL single)
{
    struct xnode **tail = &parent->children;
    BYTE t;

    if (++b->depth > EVTX_MAX_DEPTH)
    {
        b->error = TRUE;
        return;
    }
    while (*tail) tail = &(*tail)->next;
    while (!b->error && *pos < end)
    {
        t = b->chunk[*pos];
        if (t == 0x00) { (*pos)++; break; }
        if (t == 0x0F) { *pos += 4; continue; }         /* fragment header */
        if (t == 0x0C)
        {
            parse_template(b, pos, end, parent);
            while (*tail) tail = &(*tail)->next;
            if (single) break;
            continue;
        }
        if ((t & 0x1F) == 0x01)
        {
            struct xnode *c;
            (*pos)++;
            if (!(c = parse_element(b, t, pos, end, values, nvalues))) break;
            *tail = c;
            tail = &c->next;
            continue;
        }
        if (is_value_token(t))
        {
            (*pos)++;
            parse_value_token(b, t, pos, end, values, nvalues, parent);
            continue;
        }
        b->error = TRUE;
    }
    b->depth--;
}

static const struct xnode *child(const struct xnode *n, const WCHAR *name)
{
    for (n = n ? n->children : NULL; n; n = n->next)
        if (n->name && !lstrcmpW(n->name, name)) return n;
    return NULL;
}

static const WCHAR *attr(const struct xnode *n, const WCHAR *name)
{
    for (n = n ? n->attrs : NULL; n; n = n->next)
        if (n->name && !lstrcmpW(n->name, name)) return n->text ? n->text : L"";
    return NULL;
}

static const WCHAR *text(const struct xnode *n)
{
    return n && n->text ? n->text : L"";
}

static ULONGLONG number(const WCHAR *s)
{
    return s ? _wcstoui64(s, NULL, 0) : 0;
}

/* "YYYY-MM-DDThh:mm:ss.fffffffZ" */
static BOOL parse_time(const WCHAR *s, ULONGLONG *ft)
{
    SYSTEMTIME st = { 0 };
    FILETIME f;
    ULONG frac = 0, scale = 10000000;
    unsigned int y, mo, d, h, mi, se;

    if (!s || swscanf(s, L"%u-%u-%uT%u:%u:%u", &y, &mo, &d, &h, &mi, &se) != 6)
        return FALSE;
    st.wYear = y; st.wMonth = mo; st.wDay = d; st.wHour = h; st.wMinute = mi; st.wSecond = se;
    if (!SystemTimeToFileTime(&st, &f)) return FALSE;
    if ((s = wcschr(s, '.')))
        for (s++; *s >= '0' && *s <= '9' && scale > 1; s++)
        {
            scale /= 10;
            frac += (*s - '0') * scale;
        }
    *ft = (((ULONGLONG)f.dwHighDateTime << 32) | f.dwLowDateTime) + frac;
    return TRUE;
}

/* Strings of UserData: the text of its leaf elements, in order */
static void leaf_texts(const struct xnode *n, const WCHAR **out, DWORD *count, DWORD max)
{
    for (n = n ? n->children : NULL; n && *count < max; n = n->next)
    {
        if (n->children) leaf_texts(n, out, count, max);
        else out[(*count)++] = text(n);
    }
}

static int hexval(WCHAR c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

#define MAX_STRINGS 256

/* A classic record (the model the rest of wevtapi works on) from an Event tree */
static EVENTLOGRECORD *record_from_tree(const struct xnode *event, ULONGLONG written, ULONGLONG id,
                                      WCHAR **channel, ULONGLONG *time_created)
{
    const struct xnode *sys = child(event, L"System"), *data, *n;
    const WCHAR *strings[MAX_STRINGS], *source, *computer, *sidstr, *hex = NULL;
    DWORD nstrings = 0, i, size, sidlen = 0, datalen = 0, level, qual;
    ULONGLONG ft, keywords;
    PSID sid = NULL;
    EVENTLOGRECORD *r;
    BYTE *p;

    if (!sys) return NULL;
    source = attr(child(sys, L"Provider"), L"EventSourceName");
    if (!source || !*source) source = attr(child(sys, L"Provider"), L"Name");
    if (!source) source = L"";
    computer = text(child(sys, L"Computer"));
    sidstr = attr(child(sys, L"Security"), L"UserID");
    if (sidstr && *sidstr && ConvertStringSidToSidW(sidstr, &sid))
        sidlen = GetLengthSid(sid);

    if ((data = child(event, L"EventData")))
    {
        for (n = data->children; n && nstrings < MAX_STRINGS; n = n->next)
        {
            if (!lstrcmpW(n->name, L"Data")) strings[nstrings++] = text(n);
            else if (!lstrcmpW(n->name, L"Binary")) hex = text(n);
        }
    }
    else if ((data = child(event, L"UserData")))
        leaf_texts(data, strings, &nstrings, MAX_STRINGS);
    if (hex) datalen = lstrlenW(hex) / 2;

    size = sizeof(*r) + (lstrlenW(source) + 1 + lstrlenW(computer) + 1) * sizeof(WCHAR);
    size = (size + 3) & ~3;
    size += sidlen;
    for (i = 0; i < nstrings; i++)
        size += (lstrlenW(strings[i]) + 1) * sizeof(WCHAR);
    size += datalen;
    size = ((size + 3) & ~3) + sizeof(DWORD);
    if (!(r = heap_alloc_zero(size)))
    {
        LocalFree(sid);
        return NULL;
    }
    r->Length = size;
    r->Reserved = 0x654c664c;                           /* 'LfLe' */
    r->RecordNumber = (DWORD)(id > 0xFFFFFFFF ? 0xFFFFFFFF : id);
    if (!parse_time(attr(child(sys, L"TimeCreated"), L"SystemTime"), &ft)) ft = written;
    if (time_created) *time_created = ft;
    r->TimeGenerated = ft > EVT_FILETIME_1970 ? (DWORD)((ft - EVT_FILETIME_1970) / 10000000) : 0;
    r->TimeWritten = written > EVT_FILETIME_1970 ? (DWORD)((written - EVT_FILETIME_1970) / 10000000) : 0;
    qual = (DWORD)number(attr(child(sys, L"EventID"), L"Qualifiers"));
    r->EventID = (qual << 16) | ((DWORD)number(text(child(sys, L"EventID"))) & 0xFFFF);
    level = (DWORD)number(text(child(sys, L"Level")));
    keywords = number(text(child(sys, L"Keywords")));
    if (keywords & 0x0020000000000000ULL) r->EventType = EVENTLOG_AUDIT_SUCCESS;
    else if (keywords & 0x0010000000000000ULL) r->EventType = EVENTLOG_AUDIT_FAILURE;
    else if (level == 1 || level == 2) r->EventType = EVENTLOG_ERROR_TYPE;
    else if (level == 3) r->EventType = EVENTLOG_WARNING_TYPE;
    else r->EventType = EVENTLOG_INFORMATION_TYPE;
    r->EventCategory = (WORD)number(text(child(sys, L"Task")));

    p = (BYTE *)(r + 1);
    memcpy(p, source, (lstrlenW(source) + 1) * sizeof(WCHAR));
    p += (lstrlenW(source) + 1) * sizeof(WCHAR);
    memcpy(p, computer, (lstrlenW(computer) + 1) * sizeof(WCHAR));
    p += (lstrlenW(computer) + 1) * sizeof(WCHAR);
    p = (BYTE *)r + (((p - (BYTE *)r) + 3) & ~3);
    if (sidlen)
    {
        r->UserSidOffset = (DWORD)(p - (BYTE *)r);
        r->UserSidLength = sidlen;
        CopySid(sidlen, p, sid);
        p += sidlen;
    }
    LocalFree(sid);
    r->StringOffset = (DWORD)(p - (BYTE *)r);
    r->NumStrings = (WORD)nstrings;
    for (i = 0; i < nstrings; i++)
    {
        DWORD len = (lstrlenW(strings[i]) + 1) * sizeof(WCHAR);
        memcpy(p, strings[i], len);
        p += len;
    }
    r->DataOffset = (DWORD)(p - (BYTE *)r);
    for (i = 0; i < datalen; i++)
    {
        int hi = hexval(hex[i * 2]), lo = hexval(hex[i * 2 + 1]);
        if (hi < 0 || lo < 0) { datalen = i; break; }
        *p++ = (BYTE)((hi << 4) | lo);
    }
    r->DataLength = datalen;
    *(DWORD *)((BYTE *)r + size - sizeof(DWORD)) = size;

    n = child(sys, L"Channel");
    *channel = evt_strdupW(n ? text(n) : L"");
    return r;
}


/* --------------------------------------------------------------------------
 * Reader API
 * -------------------------------------------------------------------------- */

BOOL EvtxIsFileHeader(const BYTE *data, SIZE_T size)
{
    return size >= 8 && !memcmp(data, file_magic, 8);
}

BOOL EvtxIsChunk(const BYTE *chunk)
{
    return !memcmp(chunk, chunk_magic, 8);
}

/* One record's framing at off, inside [512, end) */
static BOOL record_framed(const BYTE *c, DWORD end, DWORD off, DWORD *size)
{
    DWORD s;

    if (off < EVTX_CHUNK_TABLES || off + 28 > end || get32(c + off) != EVTX_RECORD_MAGIC)
        return FALSE;
    s = get32(c + off + 4);
    if (s < 28 || s > end - off || get32(c + off + s - 4) != s)
        return FALSE;
    *size = s;
    return TRUE;
}

/*
 * End of the records that can be trusted. With both checksums right that is the free space
 * offset (Intact). Otherwise (a write torn by a crash) the run of well-framed records from
 * the start of the data.
 */
DWORD EvtxChunkValidEnd(const BYTE *c, BOOL *intact)
{
    DWORD free_off = get32(c + 48), off = EVTX_CHUNK_TABLES, size, state;
    ULONGLONG prev = 0;

    *intact = FALSE;
    if (!EvtxIsChunk(c))
        return EVTX_CHUNK_TABLES;
    state = crc_update(0xFFFFFFFF, c, 120);
    state = crc_update(state, c + 128, EVTX_CHUNK_TABLES - 128);
    if (~state == get32(c + 124) && free_off >= EVTX_CHUNK_TABLES && free_off <= EVTX_CHUNK &&
        crc32(c + EVTX_CHUNK_TABLES, free_off - EVTX_CHUNK_TABLES) == get32(c + 52))
    {
        *intact = TRUE;
        return free_off;
    }
    /* a torn rewrite of a reused slot can leave older records after the new ones: stop at a gap */
    while (record_framed(c, EVTX_CHUNK, off, &size))
    {
        ULONGLONG id = get64(c + off + 8);
        if (off > EVTX_CHUNK_TABLES && id != prev + 1) break;
        prev = id;
        off += size;
    }
    return off;
}

BOOL EvtxChunkNextRecord(const BYTE *c, DWORD end, DWORD *off, DWORD *size, ULONGLONG *id, ULONGLONG *written)
{
    if (!record_framed(c, end, *off, size))
        return FALSE;
    *id = get64(c + *off + 8);
    *written = get64(c + *off + 16);
    return TRUE;
}

struct xbuf
{
    WCHAR *s;
    SIZE_T len, cap;
    BOOL error;
};

static void xb_put(struct xbuf *x, const WCHAR *s, SIZE_T n)
{
    WCHAR *grown;
    SIZE_T cap;

    if (x->error) return;
    if (x->len + n + 1 > x->cap)
    {
        cap = x->cap ? x->cap : 512;
        while (cap < x->len + n + 1) cap *= 2;
        if (cap * sizeof(WCHAR) > EVTX_MAX_TEXT || !(grown = heap_realloc(x->s, cap * sizeof(WCHAR))))
        {
            x->error = TRUE;
            return;
        }
        x->s = grown;
        x->cap = cap;
    }
    memcpy(x->s + x->len, s, n * sizeof(WCHAR));
    x->len += n;
    x->s[x->len] = 0;
}

static void xb_str(struct xbuf *x, const WCHAR *s)
{
    if (s) xb_put(x, s, lstrlenW(s));
}

static void xb_escaped(struct xbuf *x, const WCHAR *s, SIZE_T n, BOOL attribute)
{
    SIZE_T i, run = 0;

    for (i = 0; i < n; i++)
    {
        const WCHAR *entity = s[i] == '&' ? L"&amp;" : s[i] == '<' ? L"&lt;" : s[i] == '>' ? L"&gt;" :
                              (attribute && s[i] == '\'') ? L"&apos;" : NULL;
        if (!entity) continue;
        xb_put(x, s + run, i - run);
        xb_str(x, entity);
        run = i + 1;
    }
    xb_put(x, s + run, n - run);
}

static void tree_open(struct xbuf *x, const struct xnode *n)
{
    const struct xnode *a;

    xb_str(x, L"<");
    xb_str(x, n->name);
    for (a = n->attrs; a; a = a->next)
    {
        xb_str(x, L" ");
        xb_str(x, a->name);
        xb_str(x, L"='");
        if (a->text) xb_escaped(x, a->text, a->text_len, TRUE);
        xb_str(x, L"'");
    }
}

static void tree_close(struct xbuf *x, const struct xnode *n)
{
    xb_str(x, L"</");
    xb_str(x, n->name);
    xb_str(x, L">");
}

/* An element as Win11 renders stored events: single-quoted attributes, <x/> only for elements closed empty */
static void tree_xml(struct xbuf *x, const struct xnode *n)
{
    const struct xnode *c;
    SIZE_T i, start;

    tree_open(x, n);
    if (n->empty && !n->text_len && !n->children)
    {
        xb_str(x, L"/>");
        return;
    }
    xb_str(x, L">");
    if (n->array && n->text && !n->children && wmemchr(n->text, 0, n->text_len))
    {
        /* A string array substitution: one element per item, as Win11 renders it */
        for (i = start = 0; i <= n->text_len; i++)
        {
            if (i < n->text_len && n->text[i]) continue;
            if (start)
            {
                tree_open(x, n);
                xb_str(x, L">");
            }
            xb_escaped(x, n->text + start, i - start, FALSE);
            tree_close(x, n);
            start = i + 1;
        }
        return;
    }
    if (n->text) xb_escaped(x, n->text, n->text_len, FALSE);
    for (c = n->children; c; c = c->next)
        if (c->name && !c->omit) tree_xml(x, c);
    tree_close(x, n);
}

EVENTLOGRECORD *EvtxDecodeRecordXmlTime(const BYTE *c, DWORD end, DWORD off, PWSTR *channel,
                                      PWSTR *xml, ULONGLONG *time_created)
{
    struct bxml b = { c, end };
    struct xnode root = { 0 };
    const struct xnode *event;
    EVENTLOGRECORD *r = NULL;
    DWORD size, pos = off + 24;

    *channel = NULL;
    if (xml) *xml = NULL;
    if (!record_framed(c, end, off, &size))
        return NULL;
    parse_fragment(&b, &pos, off + size - 4, NULL, 0, &root, FALSE);
    for (event = root.children; event && (!event->name || lstrcmpW(event->name, L"Event")); event = event->next) ;
    if (!b.error && event)
        r = record_from_tree(event, get64(c + off + 16), get64(c + off + 8), channel, time_created);
    if (r && xml)
    {
        struct xbuf x = { 0 };
        tree_xml(&x, event);
        if (x.error) heap_free(x.s);
        else *xml = x.s;
    }
    free_tree(root.children);
    heap_free(root.text);
    return r;
}

EVENTLOGRECORD *EvtxDecodeRecordXml(const BYTE *c, DWORD end, DWORD off, PWSTR *channel, PWSTR *xml)
{
    return EvtxDecodeRecordXmlTime(c, end, off, channel, xml, NULL);
}

EVENTLOGRECORD *EvtxDecodeRecord(const BYTE *c, DWORD end, DWORD off, PWSTR *channel)
{
    return EvtxDecodeRecordXml(c, end, off, channel, NULL);
}


/* --------------------------------------------------------------------------
 * Log store (wevtsvc, through evtlib)
 * -------------------------------------------------------------------------- */

typedef struct
{
    ULONG number;
    DWORD slot;
    DWORD offset;
    DWORD size;
    DWORD written;               /* classic TimeWritten */
    ULONG rank;                  /* newest number in its slot: of two copies, the newer slot wins */
} STORE_RECORD;

typedef struct
{
    EVTX_STORE_IO io;
    BOOL readonly;
    BOOL full;
    DWORD max_slots;
    ULONG retention;
    WCHAR channel[256];
    DWORD nslots;                /* chunk slots in the file */
    STORE_RECORD *index;         /* by record number, oldest first */
    DWORD count, capacity;
    ULONG next;                  /* record number written next */
    DWORD cur_slot;              /* slot of the chunk being filled, or NO_SLOT */
    BYTE *chunk;                 /* that chunk */
    EVTX_CHUNK_WRITER writer;
    BYTE *rbuf;                  /* one other chunk, read for a lookup */
    DWORD rbuf_slot;
    BOOL fresh;                  /* the chunk being filled was never written whole: write all 64 KiB */
} STORE;

#define NO_SLOT 0xFFFFFFFF

static ULONGLONG slot_offset(DWORD slot)
{
    return EVTX_BLOCK + (ULONGLONG)slot * EVTX_CHUNK;
}

static NTSTATUS io_read(STORE *s, ULONGLONG off, void *buf, ULONG len, ULONG *done)
{
    *done = 0;
    return s->io.Read(s->io.Context, off, buf, len, done);
}

/* "...\Logs\Microsoft-Windows-X%4Operational.evtx" -> "Microsoft-Windows-X/Operational" */
static void channel_from_name(STORE *s, PCWSTR name, ULONG len)
{
    PCWSTR base = name, end = name + len, dot = NULL, p;
    DWORD n = 0;

    for (p = name; p < end; p++)
    {
        if (*p == '\\' || *p == '/') base = p + 1;
        if (*p == '.') dot = p;
    }
    if (!dot || dot < base) dot = end;
    for (p = base; p < dot && n + 1 < ARRAY_SIZE(s->channel); p++)
    {
        if (p[0] == '%' && p + 1 < dot && p[1] == '4') { s->channel[n++] = '/'; p++; }
        else s->channel[n++] = *p;
    }
    s->channel[n] = 0;
}

BOOLEAN NTAPI EvtxStoreProbe(const EVTX_STORE_IO *io, PCWSTR name, ULONG len, BOOLEAN create_new)
{
    BYTE magic[8];
    ULONG done = 0;

    /* a .evtx name is always this store, so a damaged one is recovered, never reformatted as classic */
    if (len >= 5 && !_wcsnicmp(name + len - 5, L".evtx", 5))
        return TRUE;
    if (create_new)
        return FALSE;
    return NT_SUCCESS(io->Read(io->Context, 0, magic, sizeof(magic), &done)) && EvtxIsFileHeader(magic, done);
}

static int compare_records(const void *a, const void *b)
{
    const STORE_RECORD *x = a, *y = b;
    if (x->number != y->number) return x->number < y->number ? -1 : 1;
    return x->rank > y->rank ? -1 : x->rank < y->rank;   /* newer slot first */
}

static BOOL index_add(STORE *s, ULONG number, DWORD slot, DWORD off, DWORD size, DWORD written)
{
    if (s->count == s->capacity)
    {
        DWORD cap = s->capacity ? s->capacity * 2 : 256;
        STORE_RECORD *grown = heap_realloc(s->index, cap * sizeof(*grown));
        if (!grown) return FALSE;
        s->index = grown;
        s->capacity = cap;
    }
    s->index[s->count].number = number;
    s->index[s->count].slot = slot;
    s->index[s->count].offset = off;
    s->index[s->count].size = size;
    s->index[s->count].written = written;
    s->index[s->count].rank = number;
    s->count++;
    return TRUE;
}

static DWORD classic_time(ULONGLONG ft)
{
    return ft > EVT_FILETIME_1970 ? (DWORD)((ft - EVT_FILETIME_1970) / 10000000) : 0;
}

static NTSTATUS write_header(STORE *s)
{
    BYTE header[EVTX_BLOCK];
    DWORD first = s->count ? s->index[0].slot : 0, last = s->cur_slot == NO_SLOT ? 0 : s->cur_slot;

    EvtxBuildFileHeader(header, first, last, s->next, s->nslots, s->full ? EVTX_FILE_FULL : 0);
    return s->io.Write(s->io.Context, 0, header, EVTX_BLOCK);
}

/* Scans every chunk slot: the index, the next number and the chunk to append to */
static NTSTATUS rebuild_current(STORE *s, DWORD slot);

static NTSTATUS load(STORE *s)
{
    BYTE *buf = heap_alloc(EVTX_CHUNK), *torn = NULL;
    DWORD slot, end, off, size, i, first, last_slot = NO_SLOT, last_end = 0;
    ULONGLONG id, written;
    ULONG done, newest;
    BOOL intact;
    NTSTATUS status = STATUS_SUCCESS;

    if (!buf) return STATUS_NO_MEMORY;
    for (slot = 0; ; slot++)
    {
        if (!NT_SUCCESS(io_read(s, slot_offset(slot), buf, EVTX_CHUNK, &done)) || done < EVTX_CHUNK)
            break;
        s->nslots = slot + 1;
        {
            BYTE *grown = heap_realloc(torn, s->nslots);
            if (!grown) { status = STATUS_NO_MEMORY; break; }
            torn = grown;
            torn[slot] = FALSE;
        }
        if (!EvtxIsChunk(buf))
            continue;
        end = EvtxChunkValidEnd(buf, &intact);
        torn[slot] = !intact;
        first = s->count;
        newest = 0;
        for (off = EVTX_CHUNK_TABLES; EvtxChunkNextRecord(buf, end, &off, &size, &id, &written); off += size)
        {
            if (id == 0 || id > 0xFFFFFFFF) continue;
            if (!intact)
            {
                /* after a torn write the tables may not match the records: keep what decodes */
                PWSTR channel;
                EVENTLOGRECORD *r = EvtxDecodeRecord(buf, end, off, &channel);
                if (!r) break;
                heap_free(r);
                heap_free(channel);
            }
            if (!index_add(s, (ULONG)id, slot, off, size, classic_time(written)))
            {
                status = STATUS_NO_MEMORY;
                break;
            }
            if (id > newest) newest = (ULONG)id;
        }
        for (i = first; i < s->count; i++)
            s->index[i].rank = newest;
        if (!NT_SUCCESS(status)) break;
    }
    heap_free(buf);
    if (!NT_SUCCESS(status))
    {
        heap_free(torn);
        return status;
    }
    if (s->nslots > s->max_slots && !s->readonly)
        s->max_slots = s->nslots;               /* MaxSize lowered below the file: keep what is there */
    qsort(s->index, s->count, sizeof(*s->index), compare_records);
    /* a number seen twice (a header that lagged after a wrap, a torn reuse) keeps the newer slot's copy */
    for (i = 1; i < s->count; )
    {
        if (s->index[i].number == s->index[i - 1].number)
        {
            memmove(&s->index[i], &s->index[i + 1], (s->count - i - 1) * sizeof(*s->index));
            s->count--;
        }
        else i++;
    }
    s->next = s->count ? s->index[s->count - 1].number + 1 : 1;
    if (s->count)
    {
        last_slot = s->index[s->count - 1].slot;
        last_end = s->index[s->count - 1].offset + s->index[s->count - 1].size;
    }
    s->cur_slot = NO_SLOT;
    if (last_slot != NO_SLOT && !s->readonly)
    {
        if (torn[last_slot])
            status = rebuild_current(s, last_slot);
        else if (!NT_SUCCESS(io_read(s, slot_offset(last_slot), s->chunk, EVTX_CHUNK, &done)) ||
                 done < EVTX_CHUNK || !EvtxChunkResume(&s->writer, s->chunk, last_end))
            status = STATUS_EVENTLOG_FILE_CORRUPT;
        else
            s->cur_slot = last_slot;
    }
    heap_free(torn);
    return status;
}

/*
 * The chunk being appended to was torn by a crash: re-encode its surviving records into a
 * fresh chunk so the string and template tables match them again, then write it whole.
 */
static NTSTATUS rebuild_current(STORE *s, DWORD slot)
{
    BYTE *old = heap_alloc(EVTX_CHUNK);
    DWORD i, first = s->count, kept = 0;
    EVENTLOGRECORD *r;
    PWSTR channel;
    ULONG done;
    NTSTATUS status;

    if (!old) return STATUS_NO_MEMORY;
    status = io_read(s, slot_offset(slot), old, EVTX_CHUNK, &done);
    if (NT_SUCCESS(status) && done < EVTX_CHUNK) status = STATUS_EVENTLOG_FILE_CORRUPT;
    for (i = 0; i < s->count; i++)
        if (s->index[i].slot == slot) { first = i; break; }
    EvtxChunkInit(&s->writer, s->chunk);
    s->cur_slot = slot;
    s->fresh = TRUE;
    for (i = first; NT_SUCCESS(status) && i < s->count && s->index[i].slot == slot; i++)
    {
        if (!(r = EvtxDecodeRecord(old, EVTX_CHUNK, s->index[i].offset, &channel)))
            break;
        if (EvtxChunkAddRecord(&s->writer, r, channel ? channel : s->channel, s->index[i].number,
                               EVT_FILETIME_1970 + (ULONGLONG)s->index[i].written * 10000000) == EVTX_ADD_OK)
        {
            s->index[i].offset = s->writer.last_record;
            s->index[i].size = s->writer.used - s->writer.last_record;
            kept++;
        }
        heap_free(r);
        heap_free(channel);
        if (s->index[i].offset != s->writer.last_record) break;
    }
    /* whatever did not survive goes from the index (it is the tail: the newest numbers) */
    s->count = first + kept;
    s->next = s->count ? s->index[s->count - 1].number + 1 : 1;
    heap_free(old);
    if (NT_SUCCESS(status) && kept)
    {
        EvtxChunkFinish(&s->writer);
        status = s->io.Write(s->io.Context, slot_offset(slot), s->chunk, EVTX_CHUNK);
        if (NT_SUCCESS(status)) status = write_header(s);
        if (NT_SUCCESS(status)) status = s->io.Flush(s->io.Context);
        if (NT_SUCCESS(status)) s->fresh = FALSE;
    }
    else if (NT_SUCCESS(status))
        s->cur_slot = NO_SLOT;                  /* nothing left in it: the next write starts a chunk */
    return status;
}

NTSTATUS NTAPI EvtxStoreOpen(const EVTX_STORE_IO *io, PCWSTR name, ULONG len, BOOLEAN create_new, BOOLEAN readonly,
                             ULONG max_size, ULONG retention, PVOID *out)
{
    STORE *s;
    NTSTATUS status;

    *out = NULL;
    if (!(s = heap_alloc_zero(sizeof(*s))) || !(s->chunk = heap_alloc(EVTX_CHUNK)))
    {
        heap_free(s);
        return STATUS_NO_MEMORY;
    }
    s->io = *io;
    s->readonly = readonly;
    s->retention = retention;
    s->max_slots = max_size > EVTX_BLOCK + EVTX_CHUNK ? (max_size - EVTX_BLOCK) / EVTX_CHUNK : 1;
    if (!max_size) s->max_slots = 16;
    s->rbuf_slot = NO_SLOT;
    s->cur_slot = NO_SLOT;
    s->next = 1;
    channel_from_name(s, name, len);

    if (create_new)
    {
        status = s->io.SetSize(s->io.Context, EVTX_BLOCK);
        if (NT_SUCCESS(status)) status = write_header(s);
        if (NT_SUCCESS(status)) status = s->io.Flush(s->io.Context);
    }
    else
    {
        BYTE header[EVTX_BLOCK];
        ULONG done;

        status = io_read(s, 0, header, EVTX_BLOCK, &done);
        if (status == STATUS_END_OF_FILE || (NT_SUCCESS(status) && !done && !readonly))
        {
            /* an empty file: make it a log */
            status = s->io.SetSize(s->io.Context, EVTX_BLOCK);
            if (NT_SUCCESS(status)) status = write_header(s);
        }
        else if (NT_SUCCESS(status))
        {
            /* the header is only a hint: whatever chunks survive are kept */
            BOOL header_ok = done == EVTX_BLOCK && EvtxIsFileHeader(header, done);
            status = load(s);
            if (NT_SUCCESS(status) && !header_ok)
            {
                if (!s->count && !s->nslots)
                    status = STATUS_EVENTLOG_FILE_CORRUPT;   /* nothing of a log in it */
                else if (!readonly)
                    status = write_header(s);
            }
        }
    }
    if (!NT_SUCCESS(status))
    {
        EvtxStoreClose(s);
        return status;
    }
    *out = s;
    return STATUS_SUCCESS;
}

VOID NTAPI EvtxStoreClose(PVOID store)
{
    STORE *s = store;

    if (!s) return;
    if (!s->readonly) s->io.Flush(s->io.Context);
    heap_free(s->index);
    heap_free(s->chunk);
    heap_free(s->rbuf);
    heap_free(s);
}

ULONG NTAPI EvtxStoreOldest(PVOID store)
{
    STORE *s = store;
    return s->count ? s->index[0].number : 0;
}

ULONG NTAPI EvtxStoreCurrent(PVOID store)
{
    return ((STORE *)store)->next;
}

ULONG NTAPI EvtxStoreFlags(PVOID store)
{
    return ((STORE *)store)->full ? EVTX_STORE_LOGFULL_WRITTEN : 0;
}

NTSTATUS NTAPI EvtxStoreFlush(PVOID store)
{
    STORE *s = store;
    return s->readonly ? STATUS_SUCCESS : s->io.Flush(s->io.Context);
}

static STORE_RECORD *find(STORE *s, ULONG number)
{
    DWORD lo = 0, hi = s->count;

    while (lo < hi)
    {
        DWORD mid = (lo + hi) / 2;
        if (s->index[mid].number == number) return &s->index[mid];
        if (s->index[mid].number < number) lo = mid + 1;
        else hi = mid;
    }
    return NULL;
}

/* The bytes of the chunk holding a record: the chunk being filled, or one read from the file */
static const BYTE *chunk_of(STORE *s, DWORD slot)
{
    ULONG done;

    if (slot == s->cur_slot) return s->chunk;
    if (slot == s->rbuf_slot) return s->rbuf;
    if (!s->rbuf && !(s->rbuf = heap_alloc(EVTX_CHUNK))) return NULL;
    s->rbuf_slot = NO_SLOT;
    if (!NT_SUCCESS(io_read(s, slot_offset(slot), s->rbuf, EVTX_CHUNK, &done)) || done < EVTX_CHUNK)
        return NULL;
    s->rbuf_slot = slot;
    return s->rbuf;
}

NTSTATUS NTAPI EvtxStoreRead(PVOID store, ULONG number, PVOID out, SIZE_T bufsize, PSIZE_T read, PSIZE_T needed)
{
    STORE *s = store;
    STORE_RECORD *rec;
    const BYTE *c;
    EVENTLOGRECORD *r;
    PWSTR channel;

    if (read) *read = 0;
    if (needed) *needed = 0;
    if (!(rec = find(s, number)))
        return STATUS_NOT_FOUND;
    if (!(c = chunk_of(s, rec->slot)))
        return STATUS_EVENTLOG_FILE_CORRUPT;
    /* a record that does not decode (damaged or hostile) reads as absent: readers step over it */
    if (!(r = EvtxDecodeRecord(c, EVTX_CHUNK, rec->offset, &channel)))
        return STATUS_NOT_FOUND;
    heap_free(channel);
    r->RecordNumber = number;
    r->TimeWritten = rec->written;
    if (bufsize < r->Length)
    {
        if (needed) *needed = r->Length;
        heap_free(r);
        return STATUS_BUFFER_TOO_SMALL;
    }
    memcpy(out, r, r->Length);
    if (read) *read = r->Length;
    heap_free(r);
    return STATUS_SUCCESS;
}

/* A slot for a new chunk: grow the file, or reuse the oldest chunk when retention allows */
static NTSTATUS new_slot(STORE *s, DWORD now)
{
    DWORD slot, newest = 0, i, drop = 0;

    if (s->nslots < s->max_slots)
        slot = s->nslots++;
    else
    {
        if (!s->count) return STATUS_LOG_FILE_FULL;
        slot = s->index[0].slot;
        for (i = 0; i < s->count && s->index[i].slot == slot; i++)
            if (s->index[i].written > newest) newest = s->index[i].written;
        drop = i;
        if (s->retention == 0xFFFFFFFF ||
            (s->retention && (now < newest || now - newest < s->retention)))
        {
            s->full = TRUE;
            return STATUS_LOG_FILE_FULL;
        }
        memmove(s->index, s->index + drop, (s->count - drop) * sizeof(*s->index));
        s->count -= drop;
        if (s->rbuf_slot == slot) s->rbuf_slot = NO_SLOT;
    }
    EvtxChunkInit(&s->writer, s->chunk);
    s->cur_slot = slot;
    s->fresh = TRUE;
    return STATUS_SUCCESS;
}

/*
 * Per-record durability, chosen on purpose: the record is on disk when the write returns.
 * A chunk written whole once only needs its tables (512 bytes) and the new record after
 * that; a fresh chunk (new or reused slot) is written whole so no old bytes remain.
 */
static NTSTATUS persist(STORE *s)
{
    ULONGLONG base = slot_offset(s->cur_slot);
    NTSTATUS status;

    EvtxChunkFinish(&s->writer);
    if (s->fresh)
        status = s->io.Write(s->io.Context, base, s->chunk, EVTX_CHUNK);
    else
    {
        status = s->io.Write(s->io.Context, base + s->writer.last_record, s->chunk + s->writer.last_record,
                             s->writer.used - s->writer.last_record);
        if (NT_SUCCESS(status))
            status = s->io.Write(s->io.Context, base, s->chunk, EVTX_CHUNK_TABLES);
    }
    if (NT_SUCCESS(status)) status = write_header(s);
    if (NT_SUCCESS(status)) status = s->io.Flush(s->io.Context);
    if (NT_SUCCESS(status)) s->fresh = FALSE;
    return status;
}

NTSTATUS NTAPI EvtxStoreWrite(PVOID store, PVOID record, SIZE_T size)
{
    STORE *s = store;
    EVENTLOGRECORD *r = record;
    EVTX_CHUNK_WRITER saved_writer;
    BYTE *saved_chunk = NULL;
    DWORD saved_slot = s->cur_slot, saved_nslots = s->nslots, saved_count = s->count;
    BOOL saved_fresh = s->fresh;
    STORE_RECORD *saved_index = NULL;
    EVTX_ADD_RESULT added;
    NTSTATUS status;
    ULONGLONG written;

    if (s->readonly) return STATUS_ACCESS_DENIED;
    if (!r || size < sizeof(*r) || r->Length > size) return STATUS_INVALID_PARAMETER;
    r->RecordNumber = s->next;
    written = EVT_FILETIME_1970 + (ULONGLONG)r->TimeWritten * 10000000;

    /* keep what a failed write must restore: the chunk, the writer and the index */
    if (!(saved_chunk = heap_alloc(EVTX_CHUNK)) ||
        (s->count && !(saved_index = heap_alloc(s->count * sizeof(*s->index)))))
    {
        heap_free(saved_chunk);
        return STATUS_NO_MEMORY;
    }
    memcpy(saved_chunk, s->chunk, EVTX_CHUNK);
    saved_writer = s->writer;
    if (s->count) memcpy(saved_index, s->index, s->count * sizeof(*s->index));

    status = STATUS_SUCCESS;
    if (s->cur_slot == NO_SLOT)
        status = new_slot(s, r->TimeWritten);
    added = NT_SUCCESS(status) ? EvtxChunkAddRecord(&s->writer, r, s->channel, s->next, written) : EVTX_ADD_OK;
    if (NT_SUCCESS(status) && added == EVTX_ADD_FULL)
    {
        status = new_slot(s, r->TimeWritten);
        if (NT_SUCCESS(status))
            added = EvtxChunkAddRecord(&s->writer, r, s->channel, s->next, written);
    }
    if (NT_SUCCESS(status) && added != EVTX_ADD_OK)
        status = STATUS_INVALID_PARAMETER;   /* larger than a chunk can hold */
    if (NT_SUCCESS(status) &&
        !index_add(s, s->next, s->cur_slot, s->writer.last_record, s->writer.used - s->writer.last_record,
                   r->TimeWritten))
        status = STATUS_NO_MEMORY;
    if (NT_SUCCESS(status))
    {
        s->next++;
        s->full = FALSE;
        status = persist(s);
        if (!NT_SUCCESS(status)) s->next--;
    }
    if (!NT_SUCCESS(status))
    {
        BOOL full = s->full;
        memcpy(s->chunk, saved_chunk, EVTX_CHUNK);
        s->writer = saved_writer;
        s->writer.chunk = s->chunk;
        s->cur_slot = saved_slot;
        s->nslots = saved_nslots;
        if (saved_count) memcpy(s->index, saved_index, saved_count * sizeof(*s->index));
        s->count = saved_count;
        s->fresh = saved_fresh;
        s->full = full;
        s->rbuf_slot = NO_SLOT;
    }
    heap_free(saved_chunk);
    heap_free(saved_index);
    return status;
}

NTSTATUS NTAPI EvtxStoreClear(PVOID store)
{
    STORE *s = store;
    NTSTATUS status;

    if (s->readonly) return STATUS_ACCESS_DENIED;
    s->count = 0;
    s->nslots = 0;
    s->cur_slot = NO_SLOT;
    s->rbuf_slot = NO_SLOT;
    s->full = FALSE;
    /* record numbers go on, as the classic store does */
    status = s->io.SetSize(s->io.Context, EVTX_BLOCK);
    if (NT_SUCCESS(status)) status = write_header(s);
    if (NT_SUCCESS(status)) status = s->io.Flush(s->io.Context);
    return status;
}

/* A compacted copy of every record, oldest first */
NTSTATUS NTAPI EvtxStoreBackup(PVOID store, const EVTX_STORE_IO *target)
{
    STORE *s = store;
    BYTE *chunk = heap_alloc(EVTX_CHUNK), header[EVTX_BLOCK];
    EVTX_CHUNK_WRITER w;
    NTSTATUS status = STATUS_SUCCESS;
    DWORD i, slots = 0, size;
    EVENTLOGRECORD *r;
    EVTX_ADD_RESULT added;
    const BYTE *c;
    PWSTR channel;

    if (!chunk) return STATUS_NO_MEMORY;
    EvtxChunkInit(&w, chunk);
    for (i = 0; i < s->count && NT_SUCCESS(status); i++)
    {
        if (!(c = chunk_of(s, s->index[i].slot)))
        {
            status = STATUS_EVENTLOG_FILE_CORRUPT;
            break;
        }
        if (!(r = EvtxDecodeRecord(c, EVTX_CHUNK, s->index[i].offset, &channel)))
            continue;                           /* undecodable: not carried into the backup */
        size = r->Length;
        (void)size;
        added = EvtxChunkAddRecord(&w, r, channel ? channel : s->channel, s->index[i].number,
                                   EVT_FILETIME_1970 + (ULONGLONG)s->index[i].written * 10000000);
        if (added == EVTX_ADD_FULL)
        {
            EvtxChunkFinish(&w);
            status = target->Write(target->Context, slot_offset(slots++), chunk, EVTX_CHUNK);
            EvtxChunkInit(&w, chunk);
            if (NT_SUCCESS(status))
                added = EvtxChunkAddRecord(&w, r, channel ? channel : s->channel, s->index[i].number,
                                           EVT_FILETIME_1970 + (ULONGLONG)s->index[i].written * 10000000);
        }
        heap_free(r);
        heap_free(channel);
    }
    if (NT_SUCCESS(status) && w.records)
    {
        EvtxChunkFinish(&w);
        status = target->Write(target->Context, slot_offset(slots++), chunk, EVTX_CHUNK);
    }
    if (NT_SUCCESS(status))
    {
        EvtxBuildFileHeader(header, 0, slots ? slots - 1 : 0, s->next, slots, 0);
        status = target->Write(target->Context, 0, header, EVTX_BLOCK);
    }
    if (NT_SUCCESS(status)) status = target->Flush(target->Context);
    heap_free(chunk);
    return status;
}

/* Migration keeps record numbers: an empty store continues from the old log's oldest */
NTSTATUS NTAPI EvtxStoreSetNextRecord(PVOID store, ULONG next)
{
    STORE *s = store;

    if (s->readonly) return STATUS_ACCESS_DENIED;
    if (s->count) return STATUS_INVALID_DEVICE_STATE;
    s->next = next ? next : 1;
    return write_header(s);
}

/* A damaged file can have gaps in its numbers: readers step over them with this */
ULONG NTAPI EvtxStoreNextRecord(PVOID store, ULONG number, BOOLEAN forward)
{
    STORE *s = store;
    DWORD lo = 0, hi = s->count;

    /* first index whose number is > number */
    while (lo < hi)
    {
        DWORD mid = (lo + hi) / 2;
        if (s->index[mid].number <= number) lo = mid + 1;
        else hi = mid;
    }
    if (forward)
        return lo < s->count ? s->index[lo].number : 0;
    while (lo > 0 && s->index[lo - 1].number >= number) lo--;
    return lo > 0 ? s->index[lo - 1].number : 0;
}
