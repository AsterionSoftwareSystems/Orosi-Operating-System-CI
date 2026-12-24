/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Time predicates and reverse queries of a circular event log
 * COPYRIGHT:   Copyright 2026 LeewayOpenSoftware
 */

#include <apitest.h>
#include <windows.h>
#include <strsafe.h>
#include <winevt.h>
#include "evtxlib.h"

static DWORD read_dword(const BYTE *data)
{
    DWORD value;
    memcpy(&value, data, sizeof(value));
    return value;
}

static BOOL set_record_time(EVTX_CHUNK_WRITER *writer, ULONGLONG time)
{
    BYTE *chunk = writer->chunk;
    DWORD pos = writer->last_record + 28, definition, count, values, i, size;

    if (pos + 10 > writer->used || chunk[pos] != 0x0c) return FALSE;
    definition = read_dword(chunk + pos + 6);
    pos += 10;
    if (definition == pos)
    {
        if (pos + 24 > writer->used) return FALSE;
        size = read_dword(chunk + pos + 20);
        if (size > writer->used - pos - 24) return FALSE;
        pos += 24 + size;
    }
    if (pos + 4 > writer->used) return FALSE;
    count = read_dword(chunk + pos);
    pos += 4;
    if (count > (writer->used - pos) / 4) return FALSE;
    values = pos + count * 4;
    for (i = 0; i < count; i++)
    {
        size = chunk[pos + 4 * i] | (chunk[pos + 4 * i + 1] << 8);
        if (size > writer->used - values) return FALSE;
        if (chunk[pos + 4 * i + 2] == 0x11 && size == sizeof(time))
        {
            memcpy(chunk + values, &time, sizeof(time));
            return TRUE;
        }
        values += size;
    }
    return FALSE;
}

static BOOL make_log(const WCHAR *path, DWORD fraction)
{
    static const DWORD first[] = {5, 1, 3};
    BYTE *data;
    EVENTLOGRECORD *record;
    EVTX_CHUNK_WRITER writer;
    SYSTEMTIME st = {2026, 12, 0, 22, 21, 45, 0, 0};
    FILETIME ft;
    ULONGLONG base;
    DWORD slot, id, done, size = EVTX_FILE_HEADER_SIZE + 3 * EVTX_CHUNK_SIZE;
    HANDLE file;
    BOOL ret = FALSE;

    if (!SystemTimeToFileTime(&st, &ft)) return FALSE;
    base = ((ULONGLONG)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
    data = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size);
    record = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, 128);
    if (!data || !record) goto done;
    record->Length = 128;
    record->Reserved = 0x654c664c;
    record->EventType = EVENTLOG_INFORMATION_TYPE;
    record->StringOffset = record->DataOffset = 124;
    lstrcpyW((WCHAR *)(record + 1), L"TimeQuery");
    lstrcpyW((WCHAR *)(record + 1) + 10, L"localhost");
    *(DWORD *)((BYTE *)record + 124) = 128;
    for (slot = 0; slot < ARRAYSIZE(first); slot++)
    {
        EvtxChunkInit(&writer, data + EVTX_FILE_HEADER_SIZE + slot * EVTX_CHUNK_SIZE);
        for (id = first[slot]; id < first[slot] + 2; id++)
        {
            record->RecordNumber = record->EventID = id;
            record->TimeGenerated = record->TimeWritten = (DWORD)((base - EVTX_FILETIME_1970) / 10000000) + id;
            if (EvtxChunkAddRecord(&writer, record, L"TimeQuery", id, base + id * 10000000ULL) != EVTX_ADD_OK)
                goto done;
            if (!set_record_time(&writer, base + id * 10000000ULL + fraction)) goto done;
        }
        EvtxChunkFinish(&writer);
    }
    EvtxBuildFileHeader(data, 1, 3, 7, 3, EVTX_FILE_FULL);
    file = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    if (file == INVALID_HANDLE_VALUE) goto done;
    ret = WriteFile(file, data, size, &done, NULL) && done == size;
    CloseHandle(file);
done:
    HeapFree(GetProcessHeap(), 0, record);
    HeapFree(GetProcessHeap(), 0, data);
    return ret;
}

static void query_ids(const WCHAR *path, const WCHAR *xpath, DWORD flags, const DWORD *ids, DWORD count)
{
    EVT_HANDLE query, context, events[2];
    EVT_VARIANT values[EvtSystemPropertyIdEND + 64];
    DWORD returned, used, properties, i, found = 0, error;
    BOOL ret;

    query = EvtQuery(NULL, path, xpath, EvtQueryFilePath | flags);
    ok(query != NULL, "EvtQuery(%ls): error %lu\n", xpath, GetLastError());
    if (!query) return;
    context = EvtCreateRenderContext(0, NULL, EvtRenderContextSystem);
    ok(context != NULL, "EvtCreateRenderContext: %lu\n", GetLastError());
    if (!context)
    {
        EvtClose(query);
        return;
    }
    while (EvtNext(query, ARRAYSIZE(events), events, 0, 0, &returned))
    {
        for (i = 0; i < returned; i++)
        {
            ret = EvtRender(context, events[i], EvtRenderEventValues, sizeof(values), values, &used, &properties);
            ok(ret, "EvtRender: %lu\n", GetLastError());
            if (ret)
            {
                ok(properties > EvtSystemEventRecordId, "property count %lu\n", properties);
                ok(found < count, "extra record %I64u for %ls\n", values[EvtSystemEventRecordId].UInt64Val, xpath);
                if (found < count)
                    ok(values[EvtSystemEventRecordId].UInt64Val == ids[found],
                       "%ls: index %lu, record %I64u, expected %lu\n", xpath, found,
                       values[EvtSystemEventRecordId].UInt64Val, ids[found]);
            }
            found++;
            EvtClose(events[i]);
        }
    }
    error = GetLastError();
    ok(error == ERROR_NO_MORE_ITEMS, "%ls: terminal error %lu\n", xpath, error);
    ok(found == count, "%ls: got %lu records, expected %lu\n", xpath, found, count);
    EvtClose(context);
    EvtClose(query);
}

static void query_time_strings(const WCHAR *path, const DWORD *all, const DWORD *from3, const DWORD *third)
{
    /* Values from Windows 11 26100 */
    static const WCHAR *readable[] =
    {
        L"2026-12-22T21:45:03", L"2026-12-22T21:45:03.000000000Z", L"2026-12-22T21:45:3Z",
        L" 2026-12-22T21:45:03Z", L"2026-12-22T21:45:03Z ", L"2026-12-22T21:45:03Zx",
    };
    static const WCHAR *impossible[] =
    {
        L"2026-13-01T00:00:00Z", L"2026-00-01T00:00:00Z", L"2026-02-30T00:00:00Z",
        L"2026-12-22T24:00:00Z", L"2026-12-22T21:60:00Z", L"1600-01-01T00:00:00Z",
    };
    static const WCHAR *unreadable[] =
    {
        L"2026-12-22T21:45:03.0000000000Z", L"2026-12-22T21:45:03.Z", L"2026-12-22",
        L"2026-12-22T21:45Z", L"2026-12-22T21:45:03+03:00", L"2026-12-22T21:45:03+00:00",
        L"2026-12-22T21:45:03z", L"2026-12-22 21:45:03Z", L"abc", L"",
    };
    static const WCHAR *ops[] = { L"=", L"!=", L">=", L"<=", L">", L"<" };
    WCHAR query[256];
    unsigned int i, op;

    for (i = 0; i < ARRAYSIZE(readable); i++)
    {
        StringCchPrintfW(query, ARRAYSIZE(query), L"*[System[TimeCreated[@SystemTime >= '%s']]]", readable[i]);
        query_ids(path, query, 0, from3, 4);
        StringCchPrintfW(query, ARRAYSIZE(query), L"*[System[TimeCreated[@SystemTime = '%s']]]", readable[i]);
        query_ids(path, query, 0, third, 1);
    }
    for (i = 0; i < ARRAYSIZE(impossible); i++)
    {
        for (op = 0; op < ARRAYSIZE(ops); op++)
        {
            /* != >= > hold for every event */
            StringCchPrintfW(query, ARRAYSIZE(query), L"*[System[TimeCreated[@SystemTime %s '%s']]]", ops[op], impossible[i]);
            query_ids(path, query, 0, all, (op == 1 || op == 2 || op == 4) ? 6 : 0);
        }
    }
    for (i = 0; i < ARRAYSIZE(unreadable); i++)
    {
        for (op = 0; op < ARRAYSIZE(ops); op++)
        {
            StringCchPrintfW(query, ARRAYSIZE(query), L"*[System[TimeCreated[@SystemTime %s '%s']]]", ops[op], unreadable[i]);
            query_ids(path, query, 0, all, 0);
        }
        StringCchPrintfW(query, ARRAYSIZE(query), L"*[System[TimeCreated[@SystemTime = '%s' or @SystemTime >= '2026-12-22T21:45:03Z']]]", unreadable[i]);
        query_ids(path, query, 0, from3, 4);
    }
}

START_TEST(TimeQuery)
{
    static const DWORD forward[] = {1, 2, 3, 4, 5, 6}, reverse[] = {6, 5, 4, 3, 2, 1};
    static const DWORD ge[] = {3, 4, 5, 6}, le[] = {1, 2, 3}, range[] = {3, 4};
    static const DWORD gt[] = {4, 5, 6}, lt[] = {1, 2}, equal[] = {3}, ne[] = {1, 2, 4, 5, 6};
    WCHAR dir[MAX_PATH], path[MAX_PATH];
    DWORD length;
    BOOL made;

    length = GetTempPathW(ARRAYSIZE(dir), dir);
    if (!length || length >= ARRAYSIZE(dir) || !GetTempFileNameW(dir, L"tq", 0, path))
    {
        skip("No temporary path: %lu\n", GetLastError());
        return;
    }
    made = make_log(path, 0);
    ok(made, "Cannot create circular fixture: %lu\n", GetLastError());
    if (made)
    {
        query_ids(path, L"*", EvtQueryForwardDirection, forward, ARRAYSIZE(forward));
        query_ids(path, L"*", EvtQueryReverseDirection, reverse, ARRAYSIZE(reverse));
        query_ids(path, L"*[System[TimeCreated[@SystemTime >= '2026-12-22T21:45:03.000Z']]]", 0, ge, ARRAYSIZE(ge));
        query_ids(path, L"*[System[TimeCreated[@SystemTime <= '2026-12-22T21:45:03Z']]]", 0, le, ARRAYSIZE(le));
        query_ids(path, L"*[System[TimeCreated[@SystemTime > '2026-12-22T21:45:03Z']]]", 0, gt, ARRAYSIZE(gt));
        query_ids(path, L"*[System[TimeCreated[@SystemTime < '2026-12-22T21:45:03Z']]]", 0, lt, ARRAYSIZE(lt));
        query_ids(path, L"*[System[TimeCreated[@SystemTime = '2026-12-22T21:45:03.0000000Z']]]", 0, equal, ARRAYSIZE(equal));
        query_ids(path, L"*[System[TimeCreated[@SystemTime != '2026-12-22T21:45:03Z']]]", 0, ne, ARRAYSIZE(ne));
        query_ids(path, L"*[System[TimeCreated[@SystemTime >= '2026-12-22T21:45:03Z' and @SystemTime <= '2026-12-22T21:45:04Z']]]", 0, range, ARRAYSIZE(range));
        query_ids(path, L"*[System[TimeCreated[@SystemTime >= '2026-12-22T21:45:03.0000001Z']]]", 0, gt, ARRAYSIZE(gt));
        query_ids(path, L"*[System[TimeCreated[@SystemTime <= '2026-12-22T21:45:02.9999999Z']]]", 0, lt, ARRAYSIZE(lt));
        query_ids(path, L"*[System[TimeCreated[timediff(@SystemTime) <= 9000000000000]]]", 0, forward, ARRAYSIZE(forward));
        query_ids(path, L"*[System[TimeCreated[timediff(@SystemTime) >= -9000000000000]]]", 0, forward, ARRAYSIZE(forward));
        query_time_strings(path, forward, ge, equal);
        query_ids(path, L"*[System[TimeCreated[@SystemTime >= '2026-13-01T00:00:00Z']]]", EvtQueryReverseDirection, reverse, ARRAYSIZE(reverse));
        query_ids(path, L"*[System[TimeCreated[@SystemTime = '2026-12-22']]]", EvtQueryReverseDirection, reverse, 0);
    }
    made = make_log(path, 1234567);
    ok(made, "Cannot create fractional timestamp fixture: %lu\n", GetLastError());
    if (made)
    {
        query_ids(path, L"*[System[TimeCreated[@SystemTime = '2026-12-22T21:45:03.1234567Z']]]", 0, equal, ARRAYSIZE(equal));
        query_ids(path, L"*[System[TimeCreated[@SystemTime >= '2026-12-22T21:45:03.1234567Z']]]", 0, ge, ARRAYSIZE(ge));
        query_ids(path, L"*[System[TimeCreated[@SystemTime <= '2026-12-22T21:45:03.1234567Z']]]", 0, le, ARRAYSIZE(le));
        query_ids(path, L"*[System[TimeCreated[@SystemTime >= '2026-12-22T21:45:03.1234568Z']]]", 0, gt, ARRAYSIZE(gt));
        query_ids(path, L"*[System[TimeCreated[@SystemTime <= '2026-12-22T21:45:03.1234566Z']]]", 0, lt, ARRAYSIZE(lt));
        query_ids(path, L"*[System[TimeCreated[@SystemTime >= '2026-12-22T21:45:03.1234567Z']]]", EvtQueryReverseDirection, reverse, 4);
    }
    ok(DeleteFileW(path), "DeleteFile: %lu\n", GetLastError());
}
