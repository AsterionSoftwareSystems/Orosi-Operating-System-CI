/*
 * PROJECT:     Orosi API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Tests for FindFirstStreamW / FindNextStreamW
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "precomp.h"

static BOOL WriteStream(const WCHAR *Path, const void *Data, DWORD Size)
{
    DWORD Written;
    HANDLE File = CreateFileW(Path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (File == INVALID_HANDLE_VALUE)
        return FALSE;
    WriteFile(File, Data, Size, &Written, NULL);
    CloseHandle(File);
    return Written == Size;
}

/* Collects every stream of Path; returns the count, -1 when the first call fails (LastError kept) */
static int CollectStreams(const WCHAR *Path, WIN32_FIND_STREAM_DATA *Streams, int Max)
{
    HANDLE Find;
    int Count = 0;

    Find = FindFirstStreamW(Path, FindStreamInfoStandard, &Streams[0], 0);
    if (Find == INVALID_HANDLE_VALUE)
        return -1;
    Count = 1;
    while (Count < Max && FindNextStreamW(Find, &Streams[Count]))
        Count++;
    ok(GetLastError() == ERROR_HANDLE_EOF, "FindNextStreamW ended with %lu, expected ERROR_HANDLE_EOF\n", GetLastError());
    ok(FindClose(Find), "FindClose failed with %lu\n", GetLastError());
    return Count;
}

static const WIN32_FIND_STREAM_DATA *FindStream(const WIN32_FIND_STREAM_DATA *Streams, int Count, const WCHAR *Name)
{
    for (int i = 0; i < Count; i++)
        if (!_wcsicmp(Streams[i].cStreamName, Name))
            return &Streams[i];
    return NULL;
}

START_TEST(FindFirstStreamW)
{
    WCHAR TempPath[MAX_PATH], File[MAX_PATH], Stream[MAX_PATH + 16], Dir[MAX_PATH], FsName[16], Root[4];
    WIN32_FIND_STREAM_DATA Streams[8], Data;
    const WIN32_FIND_STREAM_DATA *S;
    static BYTE Big[4096];
    HANDLE Find;
    int Count;

    GetTempPathW(MAX_PATH, TempPath);
    Root[0] = TempPath[0]; Root[1] = L':'; Root[2] = L'\\'; Root[3] = 0;
    FsName[0] = 0;
    GetVolumeInformationW(Root, NULL, 0, NULL, NULL, NULL, FsName, ARRAYSIZE(FsName));
    GetTempFileNameW(TempPath, L"fss", 0, File);
    ok(WriteStream(File, "hello", 5), "cannot create %s\n", wine_dbgstr_w(File));

    /* Parameter validation */
    SetLastError(0xdeadbeef);
    Find = FindFirstStreamW(File, FindStreamInfoStandard, &Data, 1);
    ok(Find == INVALID_HANDLE_VALUE && GetLastError() == ERROR_INVALID_PARAMETER,
       "dwFlags=1: handle %p error %lu\n", Find, GetLastError());
    SetLastError(0xdeadbeef);
    Find = FindFirstStreamW(File, (STREAM_INFO_LEVELS)7, &Data, 0);
    ok(Find == INVALID_HANDLE_VALUE && GetLastError() == ERROR_INVALID_PARAMETER,
       "InfoLevel=7: handle %p error %lu\n", Find, GetLastError());
    SetLastError(0xdeadbeef);
    Find = FindFirstStreamW(File, FindStreamInfoStandard, NULL, 0);
    ok(Find == INVALID_HANDLE_VALUE && GetLastError() == ERROR_INVALID_PARAMETER,
       "NULL data: handle %p error %lu\n", Find, GetLastError());

    /* Missing file */
    wcscpy(Stream, File);
    wcscat(Stream, L".nope");
    SetLastError(0xdeadbeef);
    Find = FindFirstStreamW(Stream, FindStreamInfoStandard, &Data, 0);
    ok(Find == INVALID_HANDLE_VALUE && GetLastError() == ERROR_FILE_NOT_FOUND,
       "missing: handle %p error %lu\n", Find, GetLastError());

    /* FindNextStreamW on a bad handle */
    SetLastError(0xdeadbeef);
    ok(!FindNextStreamW(INVALID_HANDLE_VALUE, &Data) && GetLastError() == ERROR_INVALID_HANDLE,
       "bad handle: error %lu\n", GetLastError());

    /* A plain file has exactly its unnamed data stream */
    Count = CollectStreams(File, Streams, ARRAYSIZE(Streams));
    ok(Count == 1, "plain file: %d streams (error %lu)\n", Count, GetLastError());
    if (Count == 1)
    {
        ok(!wcscmp(Streams[0].cStreamName, L"::$DATA"), "name %s\n", wine_dbgstr_w(Streams[0].cStreamName));
        ok(Streams[0].StreamSize.QuadPart == 5, "size %I64d\n", Streams[0].StreamSize.QuadPart);
    }

    if (_wcsicmp(FsName, L"NTFS"))
    {
        skip("%ls is not NTFS, no named streams\n", FsName);
        DeleteFileW(File);
        return;
    }

    /* Named streams: a resident one and a nonresident one; the unnamed one keeps its size */
    swprintf(Stream, ARRAYSIZE(Stream), L"%ls:alpha", File);
    ok(WriteStream(Stream, "abc", 3), "cannot create %s (%lu)\n", wine_dbgstr_w(Stream), GetLastError());
    memset(Big, 0xA5, sizeof(Big));
    swprintf(Stream, ARRAYSIZE(Stream), L"%ls:beta", File);
    ok(WriteStream(Stream, Big, sizeof(Big)), "cannot create %s (%lu)\n", wine_dbgstr_w(Stream), GetLastError());

    Count = CollectStreams(File, Streams, ARRAYSIZE(Streams));
    ok(Count == 3, "3-stream file: %d streams\n", Count);
    S = FindStream(Streams, Count, L"::$DATA");
    ok(S && S->StreamSize.QuadPart == 5, "::$DATA %s size %I64d\n", S ? "found" : "missing", S ? S->StreamSize.QuadPart : -1);
    S = FindStream(Streams, Count, L":alpha:$DATA");
    ok(S && S->StreamSize.QuadPart == 3, ":alpha %s size %I64d\n", S ? "found" : "missing", S ? S->StreamSize.QuadPart : -1);
    S = FindStream(Streams, Count, L":beta:$DATA");
    ok(S && S->StreamSize.QuadPart == 4096, ":beta %s size %I64d\n", S ? "found" : "missing", S ? S->StreamSize.QuadPart : -1);

    /* The enumeration is reachable through the stream path itself too (same file) */
    swprintf(Stream, ARRAYSIZE(Stream), L"%ls:alpha", File);
    Count = CollectStreams(Stream, Streams, ARRAYSIZE(Streams));
    ok(Count == 3, "via stream path: %d streams\n", Count);

    /* A directory without streams has nothing to enumerate: ERROR_HANDLE_EOF */
    swprintf(Dir, ARRAYSIZE(Dir), L"%ls.d", File);
    ok(CreateDirectoryW(Dir, NULL), "cannot create %s (%lu)\n", wine_dbgstr_w(Dir), GetLastError());
    SetLastError(0xdeadbeef);
    Count = CollectStreams(Dir, Streams, ARRAYSIZE(Streams));
    ok(Count == -1 && GetLastError() == ERROR_HANDLE_EOF, "empty dir: %d streams error %lu\n", Count, GetLastError());

    /* A directory can carry a named stream */
    swprintf(Stream, ARRAYSIZE(Stream), L"%ls:dstream", Dir);
    ok(WriteStream(Stream, "dir", 3), "cannot create %s (%lu)\n", wine_dbgstr_w(Stream), GetLastError());
    Count = CollectStreams(Dir, Streams, ARRAYSIZE(Streams));
    ok(Count == 1, "dir with stream: %d streams\n", Count);
    S = FindStream(Streams, Count, L":dstream:$DATA");
    ok(S && S->StreamSize.QuadPart == 3, ":dstream %s size %I64d\n", S ? "found" : "missing", S ? S->StreamSize.QuadPart : -1);

    RemoveDirectoryW(Dir);
    DeleteFileW(File);
}
