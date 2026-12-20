/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     EvtExportLog writes .evtx files that EvtQuery(EvtQueryFilePath) reads back
 * COPYRIGHT:   Copyright 2026 LeewayOpenSoftware
 *
 * Reports events with the source "WevtapiExportTest" into the Application log,
 * exports them with a structured query, and checks the file format (header,
 * chunk and record checksums) and that every exported event renders exactly
 * as it does from the live channel.
 */

#include <apitest.h>
#include <windows.h>
#include <winevt.h>
#include <stdio.h>

#define EXPORT_SOURCE L"WevtapiExportTest"
#define EXPORT_QUERY  L"*[System[Provider[@Name='WevtapiExportTest']]]"
#define CHUNK_SIZE    0x10000

static DWORD crc_table[256];

static DWORD crc_update(DWORD state, const BYTE *p, SIZE_T n)
{
    DWORD i, j, c;

    if (!crc_table[1])
        for (i = 0; i < 256; i++)
        {
            for (c = i, j = 0; j < 8; j++)
                c = (c & 1) ? 0xEDB88320 ^ (c >> 1) : c >> 1;
            crc_table[i] = c;
        }
    while (n--)
        state = crc_table[(state ^ *p++) & 0xFF] ^ (state >> 8);
    return state;
}

static WCHAR *render_xml(EVT_HANDLE event)
{
    DWORD used = 0, count = 0;
    WCHAR *xml;

    if (EvtRender(NULL, event, EvtRenderEventXml, 0, NULL, &used, &count) ||
        GetLastError() != ERROR_INSUFFICIENT_BUFFER || !(xml = HeapAlloc(GetProcessHeap(), 0, used)))
        return NULL;
    if (!EvtRender(NULL, event, EvtRenderEventXml, used, xml, &used, &count))
    {
        HeapFree(GetProcessHeap(), 0, xml);
        return NULL;
    }
    return xml;
}

/* The rendered XML of every event a query returns, in order */
static DWORD collect(const WCHAR *path, const WCHAR *query, DWORD flags, WCHAR **out, DWORD max)
{
    EVT_HANDLE set, events[16];
    DWORD returned, n = 0, i;

    set = EvtQuery(NULL, path, query, flags);
    ok(set != NULL, "EvtQuery(%s) failed: %lu\n", wine_dbgstr_w(path), GetLastError());
    if (!set) return 0;
    while (EvtNext(set, ARRAY_SIZE(events), events, INFINITE, 0, &returned))
    {
        for (i = 0; i < returned; i++)
        {
            if (n < max) out[n] = render_xml(events[i]);
            n++;
            EvtClose(events[i]);
        }
    }
    ok(GetLastError() == ERROR_NO_MORE_ITEMS, "EvtNext ended with %lu\n", GetLastError());
    EvtClose(set);
    return n;
}

static void free_all(WCHAR **xml, DWORD n)
{
    while (n--) HeapFree(GetProcessHeap(), 0, xml[n]);
}

static BYTE *read_file(const WCHAR *path, DWORD *size)
{
    HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    BYTE *data = NULL;
    DWORD read;

    *size = 0;
    if (file == INVALID_HANDLE_VALUE) return NULL;
    *size = GetFileSize(file, NULL);
    if (*size != INVALID_FILE_SIZE && (data = HeapAlloc(GetProcessHeap(), 0, *size)))
        if (!ReadFile(file, data, *size, &read, NULL) || read != *size)
        {
            HeapFree(GetProcessHeap(), 0, data);
            data = NULL;
        }
    CloseHandle(file);
    return data;
}

/* Header, chunk and record structure and checksums; returns the record count */
static DWORD check_format(const WCHAR *path, DWORD *chunks_out)
{
    DWORD size, chunks, i, records = 0, off, free_off, state, rsize;
    BYTE *f = read_file(path, &size), *c;

    *chunks_out = 0;
    ok(f != NULL, "cannot read %s\n", wine_dbgstr_w(path));
    if (!f) return 0;
    ok(size >= 4096 && !memcmp(f, "ElfFile", 8), "not an evtx file (size %lu)\n", size);
    ok(*(DWORD *)(f + 32) == 128, "header size %lu\n", *(DWORD *)(f + 32));
    ok(*(WORD *)(f + 38) == 3, "major version %u\n", *(WORD *)(f + 38));
    ok(*(WORD *)(f + 40) == 4096, "header block size %u\n", *(WORD *)(f + 40));
    ok(~crc_update(0xFFFFFFFF, f, 120) == *(DWORD *)(f + 124), "file header checksum\n");
    chunks = *(WORD *)(f + 42);
    ok(size == 4096 + chunks * CHUNK_SIZE, "size %lu for %lu chunks\n", size, chunks);
    for (i = 0; i < chunks && 4096 + (i + 1) * CHUNK_SIZE <= size; i++)
    {
        c = f + 4096 + i * CHUNK_SIZE;
        ok(!memcmp(c, "ElfChnk", 8), "chunk %lu magic\n", i);
        free_off = *(DWORD *)(c + 48);
        ok(free_off >= 512 && free_off <= CHUNK_SIZE, "chunk %lu free offset %lu\n", i, free_off);
        if (free_off < 512 || free_off > CHUNK_SIZE) continue;
        ok(~crc_update(0xFFFFFFFF, c + 512, free_off - 512) == *(DWORD *)(c + 52), "chunk %lu record checksum\n", i);
        state = crc_update(0xFFFFFFFF, c, 120);
        state = crc_update(state, c + 128, 384);
        ok(~state == *(DWORD *)(c + 124), "chunk %lu header checksum\n", i);
        for (off = 512; off + 28 <= free_off; off += rsize)
        {
            rsize = *(DWORD *)(c + off + 4);
            ok(*(DWORD *)(c + off) == 0x00002a2a, "chunk %lu record at %lu magic\n", i, off);
            ok(rsize >= 28 && off + rsize <= free_off && *(DWORD *)(c + off + rsize - 4) == rsize,
               "chunk %lu record at %lu size %lu\n", i, off, rsize);
            if (rsize < 28 || off + rsize > free_off) break;
            ok(!(rsize & 7) && !c[off + rsize - 5], "chunk %lu record at %lu size %lu: not 8-aligned or no end of stream\n",
               i, off, rsize);
            records++;
        }
        ok(off == free_off, "chunk %lu records end at %lu, free space at %lu\n", i, off, free_off);
    }
    *chunks_out = chunks;
    HeapFree(GetProcessHeap(), 0, f);
    return records;
}

static void report(HANDLE source, DWORD id, WORD type, const WCHAR *s1, const WCHAR *s2, const BYTE *data, DWORD len)
{
    const WCHAR *strings[2] = { s1, s2 };
    ok(ReportEventW(source, type, (WORD)(id % 7), 0x40000000 | id, NULL, s2 ? 2 : 1, len, strings, (void *)data),
       "ReportEvent(%lu) failed: %lu\n", id, GetLastError());
}

static void temp_name(WCHAR *path, const WCHAR *tag)
{
    WCHAR dir[MAX_PATH];
    GetTempPathW(MAX_PATH, dir);
    _snwprintf(path, MAX_PATH, L"%sevtx-%s-%lu.evtx", dir, tag, GetCurrentProcessId());
    DeleteFileW(path);
}

/* --------------------------------------------------------------------------
 * A hand-made file with hostile offsets: the reader must skip those records and live
 * -------------------------------------------------------------------------- */

struct builder
{
    BYTE *c;                     /* the chunk */
    DWORD pos;
};

static void b8(struct builder *b, BYTE v) { if (b->pos < CHUNK_SIZE) b->c[b->pos++] = v; }
static void b16(struct builder *b, WORD v) { b8(b, (BYTE)v); b8(b, (BYTE)(v >> 8)); }
static void b32(struct builder *b, DWORD v) { b16(b, (WORD)v); b16(b, (WORD)(v >> 16)); }
static void b64(struct builder *b, ULONGLONG v) { b32(b, (DWORD)v); b32(b, (DWORD)(v >> 32)); }

/* a name reference with the name defined right here */
static void bname(struct builder *b, const WCHAR *name)
{
    DWORD i, len = lstrlenW(name);
    b32(b, b->pos + 4);
    b32(b, 0);
    b16(b, 0);
    b16(b, (WORD)len);
    for (i = 0; i < len; i++) b16(b, name[i]);
    b16(b, 0);
}

static void bopen(struct builder *b, const WCHAR *name)
{
    b8(b, 0x01);
    b16(b, 0xFFFF);
    b32(b, 0);                   /* data size: not used by readers */
    bname(b, name);
    b8(b, 0x02);
}

static void btext_element(struct builder *b, const WCHAR *name, const WCHAR *text)
{
    DWORD i, len = lstrlenW(text);
    bopen(b, name);
    b8(b, 0x05); b8(b, 0x01); b16(b, (WORD)len);
    for (i = 0; i < len; i++) b16(b, text[i]);
    b8(b, 0x04);
}

static DWORD brecord_start(struct builder *b, ULONGLONG id)
{
    DWORD start = b->pos;
    b32(b, 0x00002a2a);
    b32(b, 0);
    b64(b, id);
    b64(b, 0x01DB000000000000ULL);
    b8(b, 0x0F); b8(b, 1); b8(b, 1); b8(b, 0);
    return start;
}

static void brecord_end(struct builder *b, DWORD start)
{
    DWORD size = b->pos + 4 - start;
    b32(b, size);
    memcpy(b->c + start + 4, &size, 4);
}

static void bvalid(struct builder *b, ULONGLONG id, const WCHAR *idtext)
{
    DWORD r = brecord_start(b, id);
    bopen(b, L"Event");
    bopen(b, L"System");
    btext_element(b, L"EventID", L"7");
    btext_element(b, L"EventRecordID", idtext);
    btext_element(b, L"Channel", L"Malformed");
    b8(b, 0x04);
    b8(b, 0x04);
    b8(b, 0x00);
    b32(b, 0);                   /* no substitution values */
    brecord_end(b, r);
}

static void test_malformed(void)
{
    BYTE *f = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, 4096 + CHUNK_SIZE);
    struct builder b;
    WCHAR path[MAX_PATH], *xml[8] = { 0 };
    DWORD r, def, state, n, i, last = 0, done;
    HANDLE file;

    if (!f) return;
    b.c = f + 4096;
    b.pos = 512;

    last = b.pos;
    bvalid(&b, 1, L"1");

    /* element name offset that wraps a 32-bit sum (0xFFFFFFFA + 8 = 2) */
    last = b.pos;
    r = brecord_start(&b, 2);
    b8(&b, 0x01); b16(&b, 0xFFFF); b32(&b, 0); b32(&b, 0xFFFFFFFA); b8(&b, 0x03);
    b8(&b, 0x00); b32(&b, 0);
    brecord_end(&b, r);

    /* template definition offset that wraps (0xFFFFFFF0 + 24 = 8) */
    last = b.pos;
    r = brecord_start(&b, 3);
    b8(&b, 0x0C); b8(&b, 0x01); b32(&b, 0); b32(&b, 0xFFFFFFF0);
    b32(&b, 0);
    brecord_end(&b, r);

    /* a template whose body instantiates itself twice: exponential without a budget */
    last = b.pos;
    r = brecord_start(&b, 4);
    b8(&b, 0x0C); b8(&b, 0x01); b32(&b, 0x11111111);
    def = b.pos + 4;
    b32(&b, def);                /* inline definition */
    b32(&b, 0);                  /* next template */
    b32(&b, 0x11111111); b32(&b, 0); b32(&b, 0); b32(&b, 0);     /* GUID */
    b32(&b, 4 + 10 + 10 + 1);    /* body size */
    b8(&b, 0x0F); b8(&b, 1); b8(&b, 1); b8(&b, 0);
    b8(&b, 0x0C); b8(&b, 0x01); b32(&b, 0x11111111); b32(&b, def);
    b8(&b, 0x0C); b8(&b, 0x01); b32(&b, 0x11111111); b32(&b, def);
    b8(&b, 0x00);
    b32(&b, 0);                  /* no values */
    brecord_end(&b, r);

    last = b.pos;
    bvalid(&b, 5, L"5");

    /* chunk header and checksums, file header */
    memcpy(b.c, "ElfChnk", 8);
    *(ULONGLONG *)(b.c + 8) = 1; *(ULONGLONG *)(b.c + 16) = 5;
    *(ULONGLONG *)(b.c + 24) = 1; *(ULONGLONG *)(b.c + 32) = 5;
    *(DWORD *)(b.c + 40) = 128;
    *(DWORD *)(b.c + 44) = last;
    *(DWORD *)(b.c + 48) = b.pos;
    *(DWORD *)(b.c + 52) = ~crc_update(0xFFFFFFFF, b.c + 512, b.pos - 512);
    state = crc_update(0xFFFFFFFF, b.c, 120);
    state = crc_update(state, b.c + 128, 384);
    *(DWORD *)(b.c + 124) = ~state;
    memcpy(f, "ElfFile", 8);
    *(ULONGLONG *)(f + 16) = 0; *(ULONGLONG *)(f + 24) = 6;
    *(DWORD *)(f + 32) = 128; *(WORD *)(f + 36) = 1; *(WORD *)(f + 38) = 3;
    *(WORD *)(f + 40) = 4096; *(WORD *)(f + 42) = 1;
    *(DWORD *)(f + 124) = ~crc_update(0xFFFFFFFF, f, 120);

    temp_name(path, L"bad");
    file = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    ok(file != INVALID_HANDLE_VALUE, "cannot create %s: %lu\n", wine_dbgstr_w(path), GetLastError());
    if (file != INVALID_HANDLE_VALUE)
    {
        ok(WriteFile(file, f, 4096 + CHUNK_SIZE, &done, NULL), "WriteFile failed: %lu\n", GetLastError());
        CloseHandle(file);
        /* the three hostile records are skipped; the two around them are read */
        n = collect(path, NULL, EvtQueryFilePath, xml, ARRAY_SIZE(xml));
        ok(n == 2, "malformed file: %lu events, expected 2\n", n);
        ok(n >= 1 && xml[0] && wcsstr(xml[0], L"<EventRecordID>1</EventRecordID>") != NULL, "first event: %s\n",
           n >= 1 ? wine_dbgstr_w(xml[0]) : "none");
        ok(n >= 2 && xml[1] && wcsstr(xml[1], L"<EventRecordID>5</EventRecordID>") != NULL, "second event: %s\n",
           n >= 2 ? wine_dbgstr_w(xml[1]) : "none");
        for (i = 0; i < n && i < ARRAY_SIZE(xml); i++) HeapFree(GetProcessHeap(), 0, xml[i]);
        DeleteFileW(path);
    }
    HeapFree(GetProcessHeap(), 0, f);
}

START_TEST(Export)
{
    static const BYTE blob[] = { 0x00, 0x01, 0x7f, 0x80, 0xfe, 0xff };
    WCHAR file[MAX_PATH], file2[MAX_PATH], big[12000];
    WCHAR *live[512] = { 0 }, *exported[512] = { 0 }, *reversed[512] = { 0 };
    DWORD nlive, nexp, nrev, records, chunks, i;
    HANDLE source;
    BOOL ret;

    source = RegisterEventSourceW(NULL, EXPORT_SOURCE);
    ok(source != NULL, "RegisterEventSource failed: %lu\n", GetLastError());
    if (!source) return;
    report(source, 101, EVENTLOG_INFORMATION_TYPE, L"plain", L"second", NULL, 0);
    report(source, 102, EVENTLOG_WARNING_TYPE, L"markup & <tags> \"quoted\" 'apos'", NULL, blob, sizeof(blob));
    report(source, 103, EVENTLOG_ERROR_TYPE, L"unicode \x00e9\x4e2d\x0416", L"", NULL, 0);
    report(source, 104, EVENTLOG_AUDIT_SUCCESS, L"audit", NULL, NULL, 0);
    /* enough to need more than one 64 KiB chunk */
    for (i = 0; i < ARRAY_SIZE(big) - 1; i++) big[i] = L'a' + i % 26;
    big[ARRAY_SIZE(big) - 1] = 0;
    for (i = 0; i < 8; i++)
    {
        report(source, 200 + i, EVENTLOG_INFORMATION_TYPE, big, L"bulk", NULL, 0);
        Sleep(50);
    }
    DeregisterEventSource(source);

    test_malformed();

    temp_name(file, L"a");
    temp_name(file2, L"b");

    /* parameter and existence checks */
    SetLastError(0xdeadbeef);
    ret = EvtExportLog(NULL, L"Application", EXPORT_QUERY, file, 0);
    ok(!ret && GetLastError() == ERROR_INVALID_PARAMETER, "no source flag: %d, %lu\n", ret, GetLastError());
    ret = EvtExportLog(NULL, L"Application", EXPORT_QUERY, file, EvtExportLogChannelPath);
    ok(ret, "EvtExportLog failed: %lu\n", GetLastError());
    if (!ret) return;
    SetLastError(0xdeadbeef);
    ret = EvtExportLog(NULL, L"Application", EXPORT_QUERY, file, EvtExportLogChannelPath);
    ok(!ret && GetLastError() == ERROR_FILE_EXISTS, "existing file: %d, %lu\n", ret, GetLastError());
    ret = EvtExportLog(NULL, L"Application", EXPORT_QUERY, file, EvtExportLogChannelPath | EvtExportLogOverwrite);
    ok(ret, "overwrite failed: %lu\n", GetLastError());

    /* format */
    records = check_format(file, &chunks);
    ok(chunks >= 2, "expected at least 2 chunks, got %lu\n", chunks);

    /* same events, same rendering, same order */
    nlive = collect(L"Application", EXPORT_QUERY, EvtQueryChannelPath, live, ARRAY_SIZE(live));
    nexp = collect(file, NULL, EvtQueryFilePath, exported, ARRAY_SIZE(exported));
    ok(nlive >= 12, "live events %lu\n", nlive);
    ok(nexp == nlive, "exported %lu events, live %lu\n", nexp, nlive);
    ok(records == nexp, "file has %lu records, query returned %lu\n", records, nexp);
    for (i = 0; i < nexp && i < nlive && i < ARRAY_SIZE(live); i++)
        ok(exported[i] && live[i] && !wcscmp(exported[i], live[i]), "event %lu differs:\n%s\n%s\n", i,
           wine_dbgstr_w(exported[i]), wine_dbgstr_w(live[i]));

    /* reverse read of the file */
    nrev = collect(file, NULL, EvtQueryFilePath | EvtQueryReverseDirection, reversed, ARRAY_SIZE(reversed));
    ok(nrev == nexp, "reverse read %lu, forward %lu\n", nrev, nexp);
    for (i = 0; i < nrev && i < ARRAY_SIZE(reversed); i++)
        ok(reversed[i] && exported[nexp - 1 - i] && !wcscmp(reversed[i], exported[nexp - 1 - i]),
           "reverse event %lu differs\n", i);
    free_all(reversed, min(nrev, ARRAY_SIZE(reversed)));

    /* a filter on the file, and a file-to-file export with a filter */
    nrev = collect(file, L"*[System[EventID=102]]", EvtQueryFilePath, reversed, ARRAY_SIZE(reversed));
    ok(nrev >= 1, "EventID=102 in the file: %lu\n", nrev);
    ok(nrev && wcsstr(reversed[0], L"<Binary>00017F80FEFF</Binary>") != NULL, "binary data: %s\n",
       nrev ? wine_dbgstr_w(reversed[0]) : "none");
    ok(nrev && wcsstr(reversed[0], L"markup &amp; &lt;tags&gt;") != NULL, "escaped text: %s\n",
       nrev ? wine_dbgstr_w(reversed[0]) : "none");
    free_all(reversed, min(nrev, ARRAY_SIZE(reversed)));
    ret = EvtExportLog(NULL, file, L"*[System[EventID=103]]", file2, EvtExportLogFilePath);
    ok(ret, "file to file export failed: %lu\n", GetLastError());
    nrev = collect(file2, NULL, EvtQueryFilePath, reversed, ARRAY_SIZE(reversed));
    ok(nrev >= 1, "file to file: %lu events\n", nrev);
    ok(nrev && wcsstr(reversed[0], L"unicode \x00e9\x4e2d\x0416") != NULL, "unicode text: %s\n",
       nrev ? wine_dbgstr_w(reversed[0]) : "none");
    ok(nrev && wcsstr(reversed[0], L"<Channel>Application</Channel>") != NULL, "channel kept: %s\n",
       nrev ? wine_dbgstr_w(reversed[0]) : "none");
    free_all(reversed, min(nrev, ARRAY_SIZE(reversed)));

    /* an export that matches nothing is still a valid, empty file */
    ret = EvtExportLog(NULL, L"Application", L"*[System[EventID=65000]]", file2,
                       EvtExportLogChannelPath | EvtExportLogOverwrite);
    ok(ret, "empty export failed: %lu\n", GetLastError());
    ok(check_format(file2, &chunks) == 0 && chunks == 0, "empty export: %lu chunks\n", chunks);
    nrev = collect(file2, NULL, EvtQueryFilePath, reversed, ARRAY_SIZE(reversed));
    ok(nrev == 0, "empty export has %lu events\n", nrev);

    /* keep the file for the independent parser when asked to */
    if (GetEnvironmentVariableW(L"EVTX_KEEP", big, ARRAY_SIZE(big)))
    {
        ok(CopyFileW(file, big, FALSE), "keeping %s failed: %lu\n", wine_dbgstr_w(big), GetLastError());
        trace("kept %s\n", wine_dbgstr_w(big));
    }

    free_all(live, min(nlive, ARRAY_SIZE(live)));
    free_all(exported, min(nexp, ARRAY_SIZE(exported)));
    ok(DeleteFileW(file), "DeleteFile failed: %lu\n", GetLastError());
    ok(DeleteFileW(file2), "DeleteFile failed: %lu\n", GetLastError());
}
