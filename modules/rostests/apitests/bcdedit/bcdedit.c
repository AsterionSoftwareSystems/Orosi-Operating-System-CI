/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Tests for bcdedit.exe: debugger settings and element writes on an exported store
 * COPYRIGHT:   Copyright 2026 LeewayOpenSoftware <281492504+LeewayOpenSoftware@users.noreply.github.com>
 *
 * The system store is only exported; every write goes to that copy, which is deleted at the end.
 */

#include <apitest.h>
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_OUTPUT (256 * 1024)

static char store_path[MAX_PATH];

static char *run_bcdedit(const char *args, DWORD *exit_code)
{
    SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, TRUE };
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    HANDLE read_pipe, write_pipe;
    char cmdline[1024], system_dir[MAX_PATH];
    char *output;
    DWORD total = 0, got;

    *exit_code = (DWORD)-1;
    if (!CreatePipe(&read_pipe, &write_pipe, &sa, 0))
        return NULL;
    SetHandleInformation(read_pipe, HANDLE_FLAG_INHERIT, 0);
    GetSystemDirectoryA(system_dir, ARRAYSIZE(system_dir));
    snprintf(cmdline, sizeof(cmdline), "\"%s\\bcdedit.exe\" %s", system_dir, args);

    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    si.hStdOutput = write_pipe;
    si.hStdError = write_pipe;
    if (!CreateProcessA(NULL, cmdline, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi))
    {
        trace("CreateProcess(%s) failed: %lu\n", cmdline, GetLastError());
        CloseHandle(write_pipe);
        CloseHandle(read_pipe);
        return NULL;
    }
    CloseHandle(write_pipe);
    CloseHandle(pi.hThread);

    output = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, MAX_OUTPUT + 1);
    if (output)
    {
        while (total < MAX_OUTPUT && ReadFile(read_pipe, output + total, MAX_OUTPUT - total, &got, NULL) && got)
            total += got;
        output[total] = 0;
    }
    CloseHandle(read_pipe);
    if (WaitForSingleObject(pi.hProcess, 60000) != WAIT_OBJECT_0)
    {
        ok(0, "bcdedit %s did not exit within 60 s, terminating it\n", args);
        TerminateProcess(pi.hProcess, (UINT)-1);
        WaitForSingleObject(pi.hProcess, 10000);
    }
    GetExitCodeProcess(pi.hProcess, exit_code);
    CloseHandle(pi.hProcess);
    return output;
}

/* The value column of the first line that starts with the element name, or "" */
static void element_value(const char *output, const char *name, char *value, size_t size)
{
    const char *p = output, *end;
    size_t len = strlen(name);

    value[0] = 0;
    while (p)
    {
        if (!strncmp(p, name, len) && (p[len] == ' ' || p[len] == '\t'))
        {
            p += len;
            while (*p == ' ' || *p == '\t')
                p++;
            end = p;
            while (*end && *end != '\r' && *end != '\n')
                end++;
            while (end > p && (end[-1] == ' ' || end[-1] == '\t'))
                end--;
            snprintf(value, size, "%.*s", (int)(end - p), p);
            return;
        }
        p = strchr(p, '\n');
        if (p) p++;
    }
}

static char *run_store(const char *args, DWORD *exit_code)
{
    char cmdline[1024];

    snprintf(cmdline, sizeof(cmdline), "/store \"%s\" %s", store_path, args);
    return run_bcdedit(cmdline, exit_code);
}

static void check_store(const char *args, BOOL success, int line)
{
    DWORD code;
    char *output = run_store(args, &code);

    ok_(__FILE__, line)(output != NULL, "bcdedit %s did not run\n", args);
    ok_(__FILE__, line)(success ? code == 0 : code != 0, "bcdedit %s: exit %lu; output: %s\n", args, code,
                        output ? output : "(none)");
    HeapFree(GetProcessHeap(), 0, output);
}
#define check_store(a, s) check_store(a, s, __LINE__)

static void check_dbgsettings(const char *type, const char *port, const char *baud, int line)
{
    char value[64];
    DWORD code;
    char *output = run_store("/dbgsettings", &code);

    ok_(__FILE__, line)(output != NULL && code == 0, "bcdedit /dbgsettings: exit %lu; output: %s\n", code,
                        output ? output : "(none)");
    if (!output)
        return;
    element_value(output, "debugtype", value, sizeof(value));
    ok_(__FILE__, line)(!strcmp(value, type), "debugtype is '%s', expected '%s'\n", value, type);
    element_value(output, "debugport", value, sizeof(value));
    ok_(__FILE__, line)(!strcmp(value, port), "debugport is '%s', expected '%s'\n", value, port);
    element_value(output, "baudrate", value, sizeof(value));
    ok_(__FILE__, line)(!strcmp(value, baud), "baudrate is '%s', expected '%s'\n", value, baud);
    HeapFree(GetProcessHeap(), 0, output);
}
#define check_dbgsettings(t, p, b) check_dbgsettings(t, p, b, __LINE__)

/* Compares the leading output lines, without line endings, with the expected lines separated by '\n' */
static void check_refused(const char *args, const char *lines, int line)
{
    const char *out, *want = lines;
    DWORD code;
    size_t len;
    char *output = run_store(args, &code);

    ok_(__FILE__, line)(output != NULL && code != 0, "bcdedit %s: exit %lu; output: %s\n", args, code,
                        output ? output : "(none)");
    if (!output)
        return;
    out = output;
    while (*want)
    {
        len = strcspn(want, "\n");
        ok_(__FILE__, line)(!strncmp(out, want, len) && (out[len] == '\r' || out[len] == '\n' || !out[len]),
                            "bcdedit %s: line '%.80s', expected '%.*s'\n", args, out, (int)len, want);
        want += len;
        if (*want)
            want++;
        out += strcspn(out, "\n");
        if (*out)
            out++;
    }
    HeapFree(GetProcessHeap(), 0, output);
}
#define check_refused(a, f) check_refused(a, f, __LINE__)

START_TEST(bcdedit)
{
    char temp_dir[MAX_PATH], args[MAX_PATH + 32];
    DWORD code;
    char *output;

    GetTempPathA(ARRAYSIZE(temp_dir), temp_dir);
    snprintf(store_path, sizeof(store_path), "%sbcdedit_apitest.bcd", temp_dir);
    DeleteFileA(store_path);

    snprintf(args, sizeof(args), "/export \"%s\"", store_path);
    output = run_bcdedit(args, &code);
    if (!output || code != 0)
    {
        skip("bcdedit /export failed (exit %lu): needs an elevated administrator and a system store; output: %s\n",
             code, output ? output : "(none)");
        HeapFree(GetProcessHeap(), 0, output);
        return;
    }
    HeapFree(GetProcessHeap(), 0, output);

    check_store("/dbgsettings serial debugport:2 baudrate:9600", TRUE);
    check_dbgsettings("Serial", "2", "9600");
    check_store("/dbgsettings serial debugport:1 baudrate:57600", TRUE);
    check_dbgsettings("Serial", "1", "57600");

    check_store("/set {dbgsettings} baudrate 115200", TRUE);
    check_dbgsettings("Serial", "1", "115200");
    check_store("/deletevalue {dbgsettings} baudrate", TRUE);
    check_dbgsettings("Serial", "1", "");
    check_refused("/deletevalue {dbgsettings} baudrate",
                  "An error occurred while attempting to delete the specified data element.\n"
                  "Element not found.");

    check_refused("/dbgsettings serial debugport:0",
                  "The settings are not valid for the debugger type specified.\n"
                  "Run \"bcdedit /?\" for command line assistance.\n"
                  "The parameter is incorrect.");
    check_refused("/dbgsettings serial baudrate:abc",
                  "The settings are not valid for the debugger type specified.\n"
                  "Run \"bcdedit /?\" for command line assistance.\n"
                  "The parameter is incorrect.");
    check_dbgsettings("Serial", "1", "");

    DeleteFileA(store_path);
}
