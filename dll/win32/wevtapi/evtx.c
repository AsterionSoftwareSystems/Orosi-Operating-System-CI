/*
 * PROJECT:     LiberNT wevtapi
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     .evtx log files: writer (EvtExportLog) and reader (EvtQuery with EvtQueryFilePath)
 * COPYRIGHT:   Copyright 2026 LeewayOpenSoftware
 */

/*
 * Layout, after the public format documentation (libevtx "Windows XML Event Log (EVTX)"):
 * a 4096-byte file header block, then 64 KiB chunks. A chunk has a 128-byte header, a
 * 64-entry string bucket table and a 32-entry template table (512 bytes in all), then
 * event records. A record carries one Binary XML fragment. Offsets inside the Binary
 * XML are relative to the chunk. Records are written as template instances of the classic
 * event tree with typed substitutions; the reader also takes the templates, substitutions
 * and embedded Binary XML written by the Windows event log service. The reader works on
 * untrusted files: every offset is checked by subtraction, and each record has a work and
 * text budget against template fan-out.
 */

#include "wevtapi_private.h"

WINE_DEFAULT_DEBUG_CHANNEL(wevtapi);

#define EVTX_BLOCK          4096
#define EVTX_CHUNK          0x10000
#define EVTX_CHUNK_TABLES   512
#define EVTX_RECORD_MAGIC   0x00002a2a
#define EVTX_MAX_DEPTH      64
#define EVTX_MAX_WORK       20000              /* tokens, nodes and substitutions per record */
#define EVTX_MAX_TEXT       (4 * 1024 * 1024)  /* bytes of character content per record */

static const char file_magic[8] = { 'E', 'l', 'f', 'F', 'i', 'l', 'e', 0 };
static const char chunk_magic[8] = { 'E', 'l', 'f', 'C', 'h', 'n', 'k', 0 };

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

struct evtx_writer
{
    HANDLE file;
    BYTE *chunk;
    DWORD pos;                   /* encode cursor inside the chunk */
    DWORD used;                  /* end of the last complete record */
    DWORD last_record;           /* offset of the last complete record */
    DWORD records;               /* records in this chunk */
    ULONGLONG first_id, last_id;
    ULONGLONG chunks;            /* chunks written to the file */
    ULONGLONG next_id;
    BOOL overflow;
    DWORD ntemplates;            /* templates defined in this chunk */
    DWORD template_strings[64];  /* their shape: number of insertion strings */
    DWORD template_offsets[64];
};

static WORD name_hash(const WCHAR *name, DWORD len)
{
    DWORD hash = 0, i;

    for (i = 0; i < len; i++)
        hash = hash * 65599 + name[i];
    return (WORD)hash;
}

static void put(struct evtx_writer *w, const void *data, DWORD n)
{
    if (w->overflow || n > EVTX_CHUNK - w->pos)
    {
        w->overflow = TRUE;
        return;
    }
    memcpy(w->chunk + w->pos, data, n);
    w->pos += n;
}

static void put8(struct evtx_writer *w, BYTE v) { put(w, &v, 1); }

static void put16(struct evtx_writer *w, WORD v)
{
    BYTE b[2] = { (BYTE)v, (BYTE)(v >> 8) };
    put(w, b, 2);
}

static void put32(struct evtx_writer *w, DWORD v)
{
    put16(w, (WORD)v);
    put16(w, (WORD)(v >> 16));
}

static void put64(struct evtx_writer *w, ULONGLONG v)
{
    put32(w, (DWORD)v);
    put32(w, (DWORD)(v >> 32));
}

static void patch32(struct evtx_writer *w, DWORD at, DWORD v)
{
    if (w->overflow || at + 4 > EVTX_CHUNK) return;
    w->chunk[at] = (BYTE)v;
    w->chunk[at + 1] = (BYTE)(v >> 8);
    w->chunk[at + 2] = (BYTE)(v >> 16);
    w->chunk[at + 3] = (BYTE)(v >> 24);
}

/* A name: the offset of an existing definition in this chunk, or a new one right here */
static void put_name(struct evtx_writer *w, const WCHAR *name)
{
    DWORD len = lstrlenW(name), off, bucket;
    WORD hash = name_hash(name, len);

    bucket = hash % 64;
    for (off = get32(w->chunk + 128 + bucket * 4); off && off + 8 <= w->pos; off = get32(w->chunk + off))
    {
        if (get16(w->chunk + off + 4) == hash && get16(w->chunk + off + 6) == len &&
            off + 8 + len * sizeof(WCHAR) <= w->pos && !memcmp(w->chunk + off + 8, name, len * sizeof(WCHAR)))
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

static void put_text(struct evtx_writer *w, const WCHAR *text, DWORD len)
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
static DWORD open_element(struct evtx_writer *w, const WCHAR *name, BOOL attrs, DWORD *list_at)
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

static void end_attributes(struct evtx_writer *w, DWORD list_at)
{
    patch32(w, list_at, w->pos - list_at - 4);
}

static void put_sub(struct evtx_writer *w, BOOL optional, WORD index, BYTE type)
{
    put8(w, optional ? 0x0E : 0x0D);
    put16(w, index);
    put8(w, type);
}

static void close_element(struct evtx_writer *w, DWORD size_at, BOOL empty)
{
    if (!empty)
        put8(w, 0x04);                   /* end element */
    patch32(w, size_at, w->pos - size_at - 4);
}

/* <name>%index</name> */
static void sub_element(struct evtx_writer *w, const WCHAR *name, BOOL optional, WORD index, BYTE type)
{
    DWORD at = open_element(w, name, FALSE, NULL);
    put8(w, 0x02);
    put_sub(w, optional, index, type);
    close_element(w, at, FALSE);
}

/* <name attr="%index"/> */
static void sub_attr_element(struct evtx_writer *w, const WCHAR *name, const WCHAR *attr, BOOL optional, WORD index,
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
static void text_element(struct evtx_writer *w, const WCHAR *name, const WCHAR *text)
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
static void put_template_body(struct evtx_writer *w, DWORD nstrings)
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
static void put_template_instance(struct evtx_writer *w, DWORD nstrings)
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
static void put_event(struct evtx_writer *w, const EVENTLOGRECORD *r, const WCHAR *channel)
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

static void chunk_reset(struct evtx_writer *w)
{
    memset(w->chunk, 0, EVTX_CHUNK);
    w->pos = w->used = EVTX_CHUNK_TABLES;
    w->last_record = 0;
    w->records = 0;
    w->ntemplates = 0;
    w->overflow = FALSE;
}

static BOOL write_at(HANDLE file, ULONGLONG offset, const void *data, DWORD n)
{
    LARGE_INTEGER li;
    DWORD done;

    li.QuadPart = offset;
    return SetFilePointerEx(file, li, NULL, FILE_BEGIN) && WriteFile(file, data, n, &done, NULL) && done == n;
}

static BOOL chunk_flush(struct evtx_writer *w)
{
    BYTE *c = w->chunk;
    DWORD state;

    if (!w->records) return TRUE;
    w->overflow = FALSE;                 /* left set by the record that did not fit */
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
    if (!write_at(w->file, EVTX_BLOCK + w->chunks * EVTX_CHUNK, c, EVTX_CHUNK))
        return FALSE;
    w->chunks++;
    chunk_reset(w);
    return TRUE;
}

/* Encodes one record; FALSE only when it cannot fit even an empty chunk */
static BOOL add_record(struct evtx_writer *w, const EVENTLOGRECORD *r, const WCHAR *channel, BOOL *io_error)
{
    BYTE saved[EVTX_CHUNK_TABLES];
    DWORD start, saved_templates;
    int attempt;

    for (attempt = 0; attempt < 2; attempt++)
    {
        memcpy(saved, w->chunk, EVTX_CHUNK_TABLES);
        saved_templates = w->ntemplates;
        start = w->pos = w->used;
        w->overflow = FALSE;
        put32(w, EVTX_RECORD_MAGIC);
        put32(w, 0);
        put64(w, r->RecordNumber);
        put64(w, evt_record_filetime(r));
        put_event(w, r, channel);
        put32(w, w->pos + 4 - start);    /* trailing copy of the size */
        if (!w->overflow)
        {
            patch32(w, start + 4, w->pos - start);
            if (!w->records) w->first_id = r->RecordNumber;
            w->last_id = r->RecordNumber;
            w->last_record = start;
            w->used = w->pos;
            w->records++;
            return TRUE;
        }
        /* undo the names this record defined, then retry in a fresh chunk */
        memcpy(w->chunk, saved, EVTX_CHUNK_TABLES);
        w->ntemplates = saved_templates;
        memset(w->chunk + start, 0, EVTX_CHUNK - start);
        w->pos = w->used;
        if (!w->records) break;
        if (!chunk_flush(w))
        {
            *io_error = TRUE;
            return FALSE;
        }
    }
    return FALSE;
}

BOOL evtx_write(HANDLE file, const EVENTLOGRECORD * const *records, const WCHAR * const *channels, DWORD count)
{
    struct evtx_writer w = { file };
    BYTE header[EVTX_BLOCK] = { 0 };
    BOOL io_error = FALSE;
    DWORD i;

    if (!(w.chunk = heap_alloc(EVTX_CHUNK)))
    {
        SetLastError(ERROR_OUTOFMEMORY);
        return FALSE;
    }
    chunk_reset(&w);
    for (i = 0; i < count; i++)
    {
        if (!add_record(&w, records[i], channels[i], &io_error))
        {
            if (io_error) goto fail;
            WARN("record %lu does not fit a chunk, skipped\n", records[i]->RecordNumber);
            continue;
        }
        w.next_id = (ULONGLONG)records[i]->RecordNumber + 1;
    }
    if (!chunk_flush(&w))
        goto fail;

    memset(w.chunk, 0, 128);
    memcpy(w.chunk, file_magic, 8);
    w.overflow = FALSE;
    w.pos = 8;
    put64(&w, 0);                                    /* first chunk */
    put64(&w, w.chunks ? w.chunks - 1 : 0);          /* last chunk */
    put64(&w, w.next_id ? w.next_id : 1);            /* next record identifier */
    put32(&w, 128);                                  /* header size */
    put16(&w, 1);                                    /* minor version: 3.1 reads everywhere */
    put16(&w, 3);                                    /* major version */
    put16(&w, EVTX_BLOCK);
    put16(&w, (WORD)w.chunks);
    w.pos = 120;
    put32(&w, 0);                                    /* flags: clean, not full */
    put32(&w, crc32(w.chunk, 120));
    memcpy(header, w.chunk, 128);
    if (!write_at(file, 0, header, EVTX_BLOCK) || !FlushFileBuffers(file))
        goto fail;
    heap_free(w.chunk);
    return TRUE;

fail:
    {
        DWORD err = GetLastError();
        heap_free(w.chunk);
        SetLastError(err ? err : ERROR_WRITE_FAULT);
    }
    return FALSE;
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
        sprintf(buf, "{%08lX-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X}", get32(d), get16(d + 4), get16(d + 6),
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
        b->depth--;
        return n;
    }
    if (t != 0x02) goto bad;
    while (!b->error && *pos < end)
    {
        t = b->chunk[(*pos)++];
        if (t == 0x04)                                  /* end element */
        {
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
static EVENTLOGRECORD *record_from_tree(const struct xnode *event, ULONGLONG written, ULONGLONG id, WCHAR **channel)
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
 * Reader: file and records
 * -------------------------------------------------------------------------- */

void evtx_free_log(struct evtx_log *log)
{
    DWORD i;

    if (!log) return;
    for (i = 0; i < log->count; i++)
    {
        heap_free(log->records[i]);
        heap_free(log->channels[i]);
    }
    heap_free(log->records);
    heap_free(log->channels);
    heap_free(log);
}

static BOOL add_loaded(struct evtx_log *log, EVENTLOGRECORD *r, WCHAR *channel)
{
    if (log->count == log->capacity)
    {
        DWORD cap = log->capacity ? log->capacity * 2 : 64;
        EVENTLOGRECORD **records = heap_realloc(log->records, cap * sizeof(*records));
        WCHAR **channels;
        if (!records) return FALSE;
        log->records = records;
        if (!(channels = heap_realloc(log->channels, cap * sizeof(*channels)))) return FALSE;
        log->channels = channels;
        log->capacity = cap;
    }
    log->records[log->count] = r;
    log->channels[log->count] = channel;
    log->count++;
    return TRUE;
}

static void load_chunk(struct evtx_log *log, const BYTE *c)
{
    DWORD free_off = get32(c + 48), off = EVTX_CHUNK_TABLES, size;
    DWORD state;

    state = crc_update(0xFFFFFFFF, c, 120);
    state = crc_update(state, c + 128, EVTX_CHUNK_TABLES - 128);
    if (~state != get32(c + 124))
        WARN("chunk header checksum mismatch\n");
    if (free_off < EVTX_CHUNK_TABLES || free_off > EVTX_CHUNK)
        free_off = EVTX_CHUNK;
    else if (crc32(c + EVTX_CHUNK_TABLES, free_off - EVTX_CHUNK_TABLES) != get32(c + 52))
        WARN("chunk record checksum mismatch\n");

    while (off + 28 <= free_off && get32(c + off) == EVTX_RECORD_MAGIC)
    {
        struct bxml b = { c, free_off };
        struct xnode root = { 0 };
        const struct xnode *event;
        EVENTLOGRECORD *r = NULL;
        WCHAR *channel = NULL;
        DWORD pos = off + 24;

        size = get32(c + off + 4);
        if (size < 28 || size > free_off - off || get32(c + off + size - 4) != size)
            break;
        parse_fragment(&b, &pos, off + size - 4, NULL, 0, &root, FALSE);
        for (event = root.children; event && lstrcmpW(event->name, L"Event"); event = event->next) ;
        if (!b.error && event)
            r = record_from_tree(event, get64(c + off + 16), get64(c + off + 8), &channel);
        else
            WARN("record %I64u: malformed Binary XML\n", get64(c + off + 8));
        free_tree(root.children);
        heap_free(root.text);
        if (r && !add_loaded(log, r, channel))
        {
            heap_free(r);
            heap_free(channel);
        }
        off += size;
    }
}

BOOL evtx_is_file(const WCHAR *path)
{
    HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    char magic[8];
    DWORD read = 0;
    BOOL ok;

    if (file == INVALID_HANDLE_VALUE) return FALSE;
    ok = ReadFile(file, magic, sizeof(magic), &read, NULL) && read == sizeof(magic) && !memcmp(magic, file_magic, 8);
    CloseHandle(file);
    return ok;
}

struct evtx_log *evtx_open(const WCHAR *path)
{
    struct evtx_log *log;
    LARGE_INTEGER size;
    HANDLE file;
    BYTE *buf = NULL;
    DWORD read, err = ERROR_SUCCESS;
    ULONGLONG off;

    file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (file == INVALID_HANDLE_VALUE) return NULL;
    if (!(log = heap_alloc_zero(sizeof(*log))) || !(buf = heap_alloc(EVTX_CHUNK)))
    {
        err = ERROR_OUTOFMEMORY;
        goto done;
    }
    if (!GetFileSizeEx(file, &size) || size.QuadPart < EVTX_BLOCK ||
        !ReadFile(file, buf, EVTX_BLOCK, &read, NULL) || read != EVTX_BLOCK || memcmp(buf, file_magic, 8))
    {
        err = ERROR_EVT_INVALID_EVENT_DATA;
        goto done;
    }
    if (crc32(buf, 120) != get32(buf + 124))
        WARN("file header checksum mismatch\n");
    /* every complete chunk present, whatever the header counts (a dirty file may lag) */
    for (off = EVTX_BLOCK; off + EVTX_CHUNK <= (ULONGLONG)size.QuadPart; off += EVTX_CHUNK)
    {
        if (!ReadFile(file, buf, EVTX_CHUNK, &read, NULL) || read != EVTX_CHUNK)
            break;
        if (memcmp(buf, chunk_magic, 8))
            continue;
        load_chunk(log, buf);
    }

done:
    heap_free(buf);
    CloseHandle(file);
    if (err)
    {
        evtx_free_log(log);
        SetLastError(err);
        return NULL;
    }
    return log;
}
