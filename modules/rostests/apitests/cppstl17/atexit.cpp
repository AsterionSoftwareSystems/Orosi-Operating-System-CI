/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     atexit handlers and static destructors run when a UCRT executable exits
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <apitest.h>

namespace
{

// The child process appends marks to the file named on its command line while it exits.
HANDLE marker = INVALID_HANDLE_VALUE;

void WriteMark(const char* mark)
{
    DWORD written;
    if (marker != INVALID_HANDLE_VALUE)
        WriteFile(marker, mark, static_cast<DWORD>(strlen(mark)), &written, NULL);
}

void OnExit()
{
    WriteMark("atexit;");
}

struct StaticObject
{
    ~StaticObject()
    {
        WriteMark("dtor;");
    }
};

StaticObject staticObject;

void RunChild(const char* markerPath)
{
    marker = CreateFileA(markerPath, FILE_APPEND_DATA, 0, NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    ok(marker != INVALID_HANDLE_VALUE, "CreateFileA(%s) failed: %lu\n", markerPath, GetLastError());
    ok(atexit(OnExit) == 0, "atexit failed\n");
}

} // namespace

START_TEST(atexit)
{
    char** argv;
    int argc = winetest_get_mainargs(&argv);
    if (argc >= 4 && strcmp(argv[2], "--child") == 0)
    {
        RunChild(argv[3]);
        return;
    }

    char directory[MAX_PATH], markerPath[MAX_PATH], image[MAX_PATH], commandLine[2 * MAX_PATH + 32];
    ok(GetTempPathA(_countof(directory), directory) != 0, "GetTempPathA failed: %lu\n", GetLastError());
    ok(GetTempFileNameA(directory, "c17", 0, markerPath) != 0, "GetTempFileNameA failed: %lu\n", GetLastError());
    ok(GetModuleFileNameA(NULL, image, _countof(image)) != 0, "GetModuleFileNameA failed: %lu\n", GetLastError());
    snprintf(commandLine, sizeof(commandLine), "\"%s\" atexit --child %s", image, markerPath);

    STARTUPINFOA startupInfo = { sizeof(startupInfo) };
    PROCESS_INFORMATION processInfo;
    BOOL created = CreateProcessA(NULL, commandLine, NULL, NULL, FALSE, 0, NULL, NULL, &startupInfo, &processInfo);
    ok(created, "CreateProcessA failed: %lu\n", GetLastError());
    if (created)
    {
        winetest_wait_child_process(processInfo.hProcess);
        CloseHandle(processInfo.hThread);
        CloseHandle(processInfo.hProcess);

        char marks[64] = {};
        FILE* file = fopen(markerPath, "rb");
        ok(file != NULL, "fopen(%s) failed\n", markerPath);
        if (file)
        {
            fread(marks, 1, sizeof(marks) - 1, file);
            fclose(file);
        }
        // LIFO: the handler registered by the test runs before the destructor registered at startup.
        ok(strcmp(marks, "atexit;dtor;") == 0, "exit ran '%s', expected 'atexit;dtor;'\n", marks);
    }

    DeleteFileA(markerPath);
}
