/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     std::ifstream and the C stdio functions position a FILE through one CRT
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

// The C++ headers come first: apitest.h defines ok() and friends as macros.
#include <cstdio>
#include <fstream>
#include <string>
#include <apitest.h>

namespace
{

const long long PayloadSize = 4096;

struct Probe
{
    char path[MAX_PATH];
    long long tellg;
    bool ifstreamRead;
    long long ftell;
    long long ftelli64;
    bool fileOpened;
};

// A FILE opened by one CRT and positioned by another never returns, so the file work runs on
// a worker thread that the test waits for with a timeout.
DWORD WINAPI Worker(LPVOID parameter)
{
    Probe& probe = *static_cast<Probe*>(parameter);

    std::ifstream in(probe.path, std::ios::binary | std::ios::ate);
    probe.tellg = in.good() ? static_cast<long long>(in.tellg()) : -1;
    in.seekg(0, std::ios::beg);
    char buffer[16] = {};
    in.read(buffer, sizeof(buffer));
    probe.ifstreamRead = in.gcount() == sizeof(buffer) && buffer[0] == 'O';
    in.close();

    FILE* file = fopen(probe.path, "rb");
    probe.fileOpened = file != NULL;
    if (file)
    {
        fseek(file, 0, SEEK_END);
        probe.ftell = ftell(file);
        _fseeki64(file, 4, SEEK_SET);
        probe.ftelli64 = _ftelli64(file);
        fclose(file);
    }
    return 0;
}

} // namespace

START_TEST(stdio)
{
    Probe probe = {};
    char directory[MAX_PATH];
    ok(GetTempPathA(_countof(directory), directory) != 0, "GetTempPathA failed: %lu\n", GetLastError());
    ok(GetTempFileNameA(directory, "c17", 0, probe.path) != 0, "GetTempFileNameA failed: %lu\n", GetLastError());

    {
        std::ofstream out(probe.path, std::ios::binary);
        std::string payload(static_cast<size_t>(PayloadSize), 'x');
        payload[0] = 'O';
        out.write(payload.data(), static_cast<std::streamsize>(payload.size()));
        ok(out.good(), "std::ofstream could not write %s\n", probe.path);
    }

    HANDLE thread = CreateThread(NULL, 0, Worker, &probe, 0, NULL);
    ok(thread != NULL, "CreateThread failed: %lu\n", GetLastError());
    if (thread)
    {
        DWORD wait = WaitForSingleObject(thread, 10000);
        ok(wait == WAIT_OBJECT_0, "the stdio worker hung: a FILE was positioned through another CRT\n");
        if (wait == WAIT_OBJECT_0)
        {
            ok(probe.tellg == PayloadSize, "ifstream tellg at end: %lld\n", probe.tellg);
            ok(probe.ifstreamRead, "ifstream did not read the payload after seekg\n");
            ok(probe.fileOpened, "fopen failed\n");
            ok(probe.ftell == PayloadSize, "ftell at end: %lld\n", probe.ftell);
            ok(probe.ftelli64 == 4, "_ftelli64 after _fseeki64(4): %lld\n", probe.ftelli64);
        }
        CloseHandle(thread);
    }

    DeleteFileA(probe.path);
}
