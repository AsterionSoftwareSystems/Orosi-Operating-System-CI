/*
 * PROJECT:     LiberNT wevtapi
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     .evtx log files: export writer (EvtExportLog) and file reader (EvtQuery with EvtQueryFilePath)
 * COPYRIGHT:   Copyright 2026 LeewayOpenSoftware
 */

/* The format itself (chunks, Binary XML, templates, checksums) is sdk/lib/evtxlib, shared with wevtsvc. */

#include "wevtapi_private.h"
#include "evtxlib.h"

WINE_DEFAULT_DEBUG_CHANNEL(wevtapi);

static BOOL write_at(HANDLE file, ULONGLONG offset, const void *data, DWORD n)
{
    LARGE_INTEGER li;
    DWORD done;

    li.QuadPart = offset;
    return SetFilePointerEx(file, li, NULL, FILE_BEGIN) && WriteFile(file, data, n, &done, NULL) && done == n;
}

BOOL evtx_write(HANDLE file, const EVENTLOGRECORD * const *records, const WCHAR * const *channels, DWORD count)
{
    BYTE *chunk, header[EVTX_FILE_HEADER_SIZE];
    EVTX_CHUNK_WRITER w;
    ULONGLONG chunks = 0, next_id = 0;
    EVTX_ADD_RESULT added;
    DWORD i, err;

    if (!(chunk = heap_alloc(EVTX_CHUNK_SIZE)))
    {
        SetLastError(ERROR_OUTOFMEMORY);
        return FALSE;
    }
    EvtxChunkInit(&w, chunk);
    for (i = 0; i < count; i++)
    {
        const EVENTLOGRECORD *r = records[i];
        ULONGLONG written = EVTX_FILETIME_1970 + (ULONGLONG)r->TimeGenerated * 10000000;

        added = EvtxChunkAddRecord(&w, r, channels[i], r->RecordNumber, written);
        if (added == EVTX_ADD_FULL)
        {
            EvtxChunkFinish(&w);
            if (!write_at(file, EVTX_FILE_HEADER_SIZE + chunks * EVTX_CHUNK_SIZE, chunk, EVTX_CHUNK_SIZE))
                goto fail;
            chunks++;
            EvtxChunkInit(&w, chunk);
            added = EvtxChunkAddRecord(&w, r, channels[i], r->RecordNumber, written);
        }
        if (added != EVTX_ADD_OK)
        {
            WARN("record %lu does not fit a chunk, skipped\n", r->RecordNumber);
            continue;
        }
        next_id = (ULONGLONG)r->RecordNumber + 1;
    }
    if (w.records)
    {
        EvtxChunkFinish(&w);
        if (!write_at(file, EVTX_FILE_HEADER_SIZE + chunks * EVTX_CHUNK_SIZE, chunk, EVTX_CHUNK_SIZE))
            goto fail;
        chunks++;
    }
    EvtxBuildFileHeader(header, 0, chunks ? chunks - 1 : 0, next_id ? next_id : 1, (DWORD)chunks, 0);
    if (!write_at(file, 0, header, EVTX_FILE_HEADER_SIZE) || !FlushFileBuffers(file))
        goto fail;
    heap_free(chunk);
    return TRUE;

fail:
    err = GetLastError();
    heap_free(chunk);
    SetLastError(err ? err : ERROR_WRITE_FAULT);
    return FALSE;
}

void evtx_free_log(struct evtx_log *log)
{
    DWORD i;

    if (!log) return;
    for (i = 0; i < log->count; i++)
    {
        EvtxFree(log->records[i]);
        EvtxFree(log->channels[i]);
        EvtxFree(log->xmls[i]);
    }
    heap_free(log->records);
    heap_free(log->channels);
    heap_free(log->xmls);
    heap_free(log->times);
    heap_free(log);
}

static BOOL add_loaded(struct evtx_log *log, EVENTLOGRECORD *r, WCHAR *channel, WCHAR *xml, ULONGLONG time)
{
    if (log->count == log->capacity)
    {
        DWORD cap = log->capacity ? log->capacity * 2 : 64;
        EVENTLOGRECORD **records = heap_realloc(log->records, cap * sizeof(*records));
        WCHAR **channels, **xmls;
        ULONGLONG *times;
        if (!records) return FALSE;
        log->records = records;
        if (!(channels = heap_realloc(log->channels, cap * sizeof(*channels)))) return FALSE;
        log->channels = channels;
        if (!(xmls = heap_realloc(log->xmls, cap * sizeof(*xmls)))) return FALSE;
        log->xmls = xmls;
        if (!(times = heap_realloc(log->times, cap * sizeof(*times)))) return FALSE;
        log->times = times;
        log->capacity = cap;
    }
    log->records[log->count] = r;
    log->channels[log->count] = channel;
    log->xmls[log->count] = xml;
    log->times[log->count] = time;
    log->count++;
    return TRUE;
}

struct loaded
{
    EVENTLOGRECORD *record;
    WCHAR *channel;
    WCHAR *xml;
    ULONGLONG time;
};

static int compare_loaded(const void *a, const void *b)
{
    DWORD x = ((const struct loaded *)a)->record->RecordNumber, y = ((const struct loaded *)b)->record->RecordNumber;
    return x < y ? -1 : x > y;
}

/* A live log wraps: chunk order is not record order */
static BOOL sort_loaded(struct evtx_log *log)
{
    struct loaded *all = heap_alloc(log->count * sizeof(*all));
    DWORD i;

    if (!all) return FALSE;
    for (i = 0; i < log->count; i++)
    {
        all[i].record = log->records[i];
        all[i].channel = log->channels[i];
        all[i].xml = log->xmls[i];
        all[i].time = log->times[i];
    }
    qsort(all, log->count, sizeof(*all), compare_loaded);
    for (i = 0; i < log->count; i++)
    {
        log->records[i] = all[i].record;
        log->channels[i] = all[i].channel;
        log->xmls[i] = all[i].xml;
        log->times[i] = all[i].time;
    }
    heap_free(all);
    return TRUE;
}

BOOL evtx_is_file(const WCHAR *path)
{
    HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    BYTE magic[8];
    DWORD read = 0;
    BOOL ok;

    if (file == INVALID_HANDLE_VALUE) return FALSE;
    ok = ReadFile(file, magic, sizeof(magic), &read, NULL) && EvtxIsFileHeader(magic, read);
    CloseHandle(file);
    return ok;
}

/* Stored XML kept per open file; past it, records render from their classic form instead */
#define EVTX_XML_BUDGET ((SIZE_T)64 * 1024 * 1024)

struct evtx_log *evtx_open(const WCHAR *path)
{
    SIZE_T xml_bytes = 0;
    struct evtx_log *log;
    LARGE_INTEGER size;
    HANDLE file;
    BYTE *buf = NULL;
    DWORD read, err = ERROR_SUCCESS, end, off, rsize;
    ULONGLONG pos, id, written;
    BOOL intact, sorted = TRUE;

    file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (file == INVALID_HANDLE_VALUE) return NULL;
    if (!(log = heap_alloc_zero(sizeof(*log))) || !(buf = heap_alloc(EVTX_CHUNK_SIZE)))
    {
        err = ERROR_OUTOFMEMORY;
        goto done;
    }
    if (!GetFileSizeEx(file, &size) || size.QuadPart < EVTX_FILE_HEADER_SIZE ||
        !ReadFile(file, buf, EVTX_FILE_HEADER_SIZE, &read, NULL) || read != EVTX_FILE_HEADER_SIZE ||
        !EvtxIsFileHeader(buf, read))
    {
        err = ERROR_EVT_INVALID_EVENT_DATA;
        goto done;
    }
    /* every complete chunk present, whatever the header counts (a live or dirty file may lag) */
    for (pos = EVTX_FILE_HEADER_SIZE; pos + EVTX_CHUNK_SIZE <= (ULONGLONG)size.QuadPart; pos += EVTX_CHUNK_SIZE)
    {
        if (!ReadFile(file, buf, EVTX_CHUNK_SIZE, &read, NULL) || read != EVTX_CHUNK_SIZE)
            break;
        if (!EvtxIsChunk(buf))
            continue;
        end = EvtxChunkValidEnd(buf, &intact);
        if (!intact) WARN("chunk at %I64u: checksum mismatch, records up to %lu kept\n", pos, end);
        for (off = EVTX_CHUNK_DATA_START; EvtxChunkNextRecord(buf, end, &off, &rsize, &id, &written); off += rsize)
        {
            WCHAR *channel, *xml;
            ULONGLONG time;
            EVENTLOGRECORD *r = EvtxDecodeRecordXmlTime(buf, end, off, &channel, &xml, &time);
            if (!r)
            {
                WARN("record %I64u: malformed Binary XML\n", id);
                continue;
            }
            if (xml && xml_bytes + (lstrlenW(xml) + 1) * sizeof(WCHAR) > EVTX_XML_BUDGET)
            {
                EvtxFree(xml);
                xml = NULL;
            }
            else if (xml)
                xml_bytes += (lstrlenW(xml) + 1) * sizeof(WCHAR);
            if (log->count && r->RecordNumber < log->records[log->count - 1]->RecordNumber) sorted = FALSE;
            if (!add_loaded(log, r, channel, xml, time))
            {
                EvtxFree(r);
                EvtxFree(channel);
                EvtxFree(xml);
                err = ERROR_OUTOFMEMORY;
                goto done;
            }
        }
    }
    if (!sorted && !sort_loaded(log))
        err = ERROR_OUTOFMEMORY;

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
