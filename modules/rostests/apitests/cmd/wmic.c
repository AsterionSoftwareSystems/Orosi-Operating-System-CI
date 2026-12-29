/*
 * PROJECT:     Orosi API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test for wmic.exe <alias> where <condition> call <method>
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "precomp.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static BOOL RunWmic(const char *Args, char **Text, DWORD *ExitCode)
{
    SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, TRUE };
    STARTUPINFOA si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    HANDLE hRead, hWrite;
    char CommandLine[512];
    size_t Size = 0, Capacity = 65536;
    DWORD Read;

    *Text = NULL;
    *ExitCode = 0xdeadbeef;
    if (!CreatePipe(&hRead, &hWrite, &sa, 0))
        return FALSE;
    SetHandleInformation(hRead, HANDLE_FLAG_INHERIT, 0);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    si.hStdOutput = hWrite;
    si.hStdError = hWrite;

    sprintf(CommandLine, "wmic.exe %s", Args);
    if (!CreateProcessA(NULL, CommandLine, NULL, NULL, TRUE, 0, NULL, NULL, &si, &pi))
    {
        ok(0, "CreateProcessA(%s) failed with %lu\n", CommandLine, GetLastError());
        CloseHandle(hRead);
        CloseHandle(hWrite);
        return FALSE;
    }
    CloseHandle(hWrite);
    *Text = malloc(Capacity);
    while (*Text && ReadFile(hRead, *Text + Size, (DWORD)(Capacity - Size - 1), &Read, NULL) && Read)
        Size += Read;
    CloseHandle(hRead);
    ok(WaitForSingleObject(pi.hProcess, 60000) == WAIT_OBJECT_0, "wmic %s did not finish\n", Args);
    GetExitCodeProcess(pi.hProcess, ExitCode);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    if (!*Text)
        return FALSE;
    (*Text)[Size] = 0;
    trace("wmic %s -> %lu:\n%s\n", Args, *ExitCode, *Text);
    return TRUE;
}

static BOOL StartChild(PROCESS_INFORMATION *pi)
{
    STARTUPINFOA si = { sizeof(si) };
    char CommandLine[] = "ping.exe -n 120 127.0.0.1";

    if (!CreateProcessA(NULL, CommandLine, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, pi))
    {
        skip("cannot start ping.exe, error %lu\n", GetLastError());
        return FALSE;
    }
    CloseHandle(pi->hThread);
    return TRUE;
}

static void TestTerminate(const char *Reason, DWORD Expected)
{
    PROCESS_INFORMATION pi;
    char Args[128], *Text;
    DWORD ExitCode, ChildCode;

    if (!StartChild(&pi))
        return;
    sprintf(Args, "process where processid=%lu call terminate%s%s", pi.dwProcessId, *Reason ? " " : "", Reason);
    if (RunWmic(Args, &Text, &ExitCode))
    {
        ok(ExitCode == 0, "terminate %s: wmic exit code %lu\n", Reason, ExitCode);
        ok(strstr(Text, "not supported") == NULL, "terminate %s: the call verb is not supported\n", Reason);
        /* as on Windows 11 26100: the out parameters are printed as MOF */
        ok(strstr(Text, "ReturnValue = 0;") != NULL, "terminate %s: no ReturnValue = 0\n", Reason);
        free(Text);
    }
    ok(WaitForSingleObject(pi.hProcess, 10000) == WAIT_OBJECT_0, "terminate %s: the process still runs\n", Reason);
    ChildCode = 0xdeadbeef;
    GetExitCodeProcess(pi.hProcess, &ChildCode);
    ok(ChildCode == Expected, "terminate %s: exit code %lu, expected %lu\n", Reason, ChildCode, Expected);
    if (WaitForSingleObject(pi.hProcess, 0) == WAIT_TIMEOUT)
        TerminateProcess(pi.hProcess, 1);
    CloseHandle(pi.hProcess);
}

static void TestNoInstance(void)
{
    char *Text;
    DWORD ExitCode;

    if (!RunWmic("process where \"name='no-such-process.exe'\" call terminate", &Text, &ExitCode))
        return;
    ok(strstr(Text, "not supported") == NULL, "no instance: the call verb is not supported\n");
    /* as on Windows 11 26100 */
    ok(strstr(Text, "No Instance(s) Available.") != NULL, "no instance: no 'No Instance(s) Available.'\n");
    free(Text);
}

/* Two values separated by a comma, as on Windows 11 26100: CommandLine and CurrentDirectory */
static void TestCreate(void)
{
    char Args[256], *Text, Dir[] = "C:\\wmtcreate", File[] = "C:\\wmtcreate\\out.txt";
    DWORD ExitCode, i;

    CreateDirectoryA(Dir, NULL);
    DeleteFileA(File);
    sprintf(Args, "process call create \"cmd.exe /c echo x> out.txt\",\"%s\"", Dir);
    if (!RunWmic(Args, &Text, &ExitCode))
        return;
    ok(ExitCode == 0, "create: wmic exit code %lu\n", ExitCode);
    ok(strstr(Text, "ReturnValue = 0;") != NULL, "create: no ReturnValue = 0\n");
    ok(strstr(Text, "ProcessId = ") != NULL, "create: no ProcessId\n");
    /* as on Windows 11 26100: the out parameters in alphabetical order */
    ok(strstr(Text, "ProcessId = ") == NULL || strstr(Text, "ReturnValue = ") == NULL ||
       strstr(Text, "ProcessId = ") < strstr(Text, "ReturnValue = "), "create: out parameters not in order\n");
    free(Text);
    for (i = 0; i < 100 && GetFileAttributesA(File) == INVALID_FILE_ATTRIBUTES; i++)
        Sleep(100);
    ok(GetFileAttributesA(File) != INVALID_FILE_ATTRIBUTES, "create: the command did not run in %s\n", Dir);
    DeleteFileA(File);
    RemoveDirectoryA(Dir);
}

/* A compound condition with LIKE in front of call, as on Windows 11 26100 */
static void TestTerminateLike(void)
{
    PROCESS_INFORMATION pi;
    char Args[192], *Text;
    DWORD ExitCode, ChildCode;

    if (!StartChild(&pi))
        return;
    sprintf(Args, "process where \"name='ping.exe' and processid=%lu and commandline like '%%127.0.0.1%%'\" call terminate 5",
            pi.dwProcessId);
    if (RunWmic(Args, &Text, &ExitCode))
    {
        ok(ExitCode == 0, "terminate like: wmic exit code %lu\n", ExitCode);
        ok(strstr(Text, "not supported") == NULL, "terminate like: the call verb is not supported\n");
        ok(strstr(Text, "ReturnValue = 0;") != NULL, "terminate like: no ReturnValue = 0\n");
        free(Text);
    }
    ok(WaitForSingleObject(pi.hProcess, 10000) == WAIT_OBJECT_0, "terminate like: the process still runs\n");
    ChildCode = 0xdeadbeef;
    GetExitCodeProcess(pi.hProcess, &ChildCode);
    ok(ChildCode == 5, "terminate like: exit code %lu, expected 5\n", ChildCode);
    if (WaitForSingleObject(pi.hProcess, 0) == WAIT_TIMEOUT)
        TerminateProcess(pi.hProcess, 1);
    CloseHandle(pi.hProcess);
}

/* The output without its carriage returns */
static void StripCr(char *Text)
{
    char *To = Text;

    for (; *Text; Text++)
        if (*Text != '\r')
            *To++ = *Text;
    *To = 0;
}

/* /format:csv as on Windows 11 26100: an empty line, "Node," and the property names, then one line per instance that starts with the computer name; no
   line end after the last one */
static void TestCsv(void)
{
    char *Text, Node[MAX_COMPUTERNAME_LENGTH + 2], Expected[64];
    DWORD ExitCode, Size = MAX_COMPUTERNAME_LENGTH + 1;
    size_t Length;

    if (!GetComputerNameA(Node, &Size))
    {
        skip("GetComputerNameA failed with %lu\n", GetLastError());
        return;
    }
    if (RunWmic("os get caption,version /format:csv", &Text, &ExitCode))
    {
        StripCr(Text);
        ok(ExitCode == 0, "csv: wmic exit code %lu\n", ExitCode);
        ok(!strncmp(Text, "\nNode,Caption,Version\n", 22), "csv: header is '%.40s'\n", Text);
        sprintf(Expected, "\nNode,Caption,Version\n%s,", Node);
        ok(!strncmp(Text, Expected, strlen(Expected)), "csv: the line does not start with %s\n", Node);
        Length = strlen(Text);
        ok(Length > 0 && Text[Length - 1] != '\n', "csv: a line end after the last line\n");
        ok(strstr(Text, "Invalid") == NULL, "csv: '%s'\n", Text);
        free(Text);
    }
    /* the quoted form, which the command line parser unquotes */
    if (RunWmic("os get caption /format:\"csv\"", &Text, &ExitCode))
    {
        StripCr(Text);
        ok(!strncmp(Text, "\nNode,Caption\n", 14), "csv quoted: header is '%.40s'\n", Text);
        free(Text);
    }
    if (RunWmic("process where \"name='no-such-process.exe'\" get name /format:csv", &Text, &ExitCode))
    {
        StripCr(Text);
        ok(ExitCode == 0, "csv none: wmic exit code %lu\n", ExitCode);
        ok(strstr(Text, "No Instance(s) Available.") != NULL, "csv none: no 'No Instance(s) Available.'\n");
        Length = strlen(Text);
        ok(Length >= 6 && !strcmp(Text + Length - 6, "\nNode,"), "csv none: does not end with an empty header\n");
        free(Text);
    }
}

/* get in the table format, as on Windows 11 26100: the class's own property names, and each
   column as wide as its widest entry plus two spaces */
static void TestTable(void)
{
    PROCESS_INFORMATION pi;
    char Args[128], *Text, *Line;
    DWORD ExitCode;

    if (!StartChild(&pi))
        return;
    sprintf(Args, "process where processid=%lu get name,processid", pi.dwProcessId);
    if (RunWmic(Args, &Text, &ExitCode))
    {
        StripCr(Text);
        ok(ExitCode == 0, "table: wmic exit code %lu\n", ExitCode);
        ok(strncmp(Text, "Name      ProcessId  \n", 22) == 0, "table: header is '%.40s'\n", Text);
        Line = strchr(Text, '\n');
        if (Line)
        {
            Line++;
            ok(_strnicmp(Line, "ping.exe  ", 10) == 0, "table: name column '%.20s'\n", Line);
            ok(strchr(Line, '\n') - Line == 21, "table: the line is %d wide, expected 21\n", (int)(strchr(Line, '\n') - Line));
        }
        free(Text);
    }
    TerminateProcess(pi.hProcess, 1);
    CloseHandle(pi.hProcess);
}

/* A condition with no value in front of call, as on Windows 11 26100: the WMI error text, and
   WBEM_E_INVALID_QUERY as the exit code */
static void TestInvalidQuery(void)
{
    char *Text;
    DWORD ExitCode;

    if (!RunWmic("process where processid= call terminate", &Text, &ExitCode))
        return;
    StripCr(Text);
    ok(ExitCode == 0x80041017, "invalid query: wmic exit code 0x%lx\n", ExitCode);
    ok(strstr(Text, "ERROR:\nDescription = Invalid query") != NULL, "invalid query: '%.60s'\n", Text);
    free(Text);
}

/* Run wmic with its output written to a file, and read the file's bytes */
static BOOL RunWmicFile(const char *Args, char **Bytes, DWORD *Size)
{
    SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, TRUE };
    STARTUPINFOA si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    char CommandLine[512], Path[MAX_PATH];
    HANDLE File;

    *Bytes = NULL;
    *Size = 0;
    GetTempPathA(sizeof(Path), Path);
    strcat(Path, "wmicout.txt");
    File = CreateFileA(Path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa,
                       CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (File == INVALID_HANDLE_VALUE)
    {
        ok(0, "CreateFileA(%s) failed with %lu\n", Path, GetLastError());
        return FALSE;
    }
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    si.hStdOutput = File;
    si.hStdError = File;
    sprintf(CommandLine, "wmic.exe %s", Args);
    if (!CreateProcessA(NULL, CommandLine, NULL, NULL, TRUE, 0, NULL, NULL, &si, &pi))
    {
        ok(0, "CreateProcessA(%s) failed with %lu\n", CommandLine, GetLastError());
        CloseHandle(File);
        return FALSE;
    }
    ok(WaitForSingleObject(pi.hProcess, 60000) == WAIT_OBJECT_0, "wmic %s did not finish\n", Args);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    *Size = GetFileSize(File, NULL);
    *Bytes = malloc(*Size + 1);
    SetFilePointer(File, 0, NULL, FILE_BEGIN);
    if (!*Bytes || !ReadFile(File, *Bytes, *Size, Size, NULL))
        *Size = 0;
    if (*Bytes) (*Bytes)[*Size] = 0;
    CloseHandle(File);
    DeleteFileA(Path);
    return *Bytes != NULL;
}

static void CheckBytesLength(const char *Name, const char *Bytes, DWORD Size, const char *Expected, DWORD Length)
{
    DWORD i;

    for (i = 0; i < Size && i < Length && Bytes[i] == Expected[i]; i++);
    ok(Size == Length && i == Length, "%s: %lu bytes, expected %lu; they differ at byte %lu (0x%02x, expected 0x%02x)\n",
       Name, Size, Length, i, i < Size ? (BYTE)Bytes[i] : 0, i < Length ? (BYTE)Expected[i] : 0);
}

static void CheckBytes(const char *Name, const char *Bytes, DWORD Size, const char *Expected)
{
    CheckBytesLength(Name, Bytes, Size, Expected, (DWORD)strlen(Expected));
}

/* get /format:csv with no instance, written to a file, as on Windows 11 26100: the notice as
   single-byte text ending with CR CR LF, then CR LF and "Node," as UTF-16 with no byte order mark */
static void TestCsvNoInstanceFile(void)
{
    static const char Expected[] = "No Instance(s) Available.\r\r\n"
                                   "\r\0\n\0N\0o\0d\0e\0,\0";
    char *Bytes;
    DWORD Size;

    if (!RunWmicFile("process where \"name='no-such.exe'\" get name /format:csv", &Bytes, &Size))
        return;
    CheckBytesLength("csv file, no instance", Bytes, Size, Expected, sizeof(Expected) - 1);
    free(Bytes);
}

/* call writes to a file as on Windows 11 26100: single-byte text with no byte order mark, and the
   lines of the call itself end with CR CR LF */
static void TestCallFile(void)
{
    PROCESS_INFORMATION pi;
    char Args[128], Computer[MAX_COMPUTERNAME_LENGTH + 1], Expected[512], *Bytes;
    DWORD Size = sizeof(Computer);

    GetComputerNameA(Computer, &Size);
    if (StartChild(&pi))
    {
        sprintf(Args, "process where processid=%lu call terminate", pi.dwProcessId);
        sprintf(Expected, "Executing (\\\\%s\\ROOT\\CIMV2:Win32_Process.Handle=\"%lu\")->terminate()\r\r\n"
                          "Method execution successful.\r\r\n"
                          "Out Parameters:\r\ninstance of __PARAMETERS\r\n{\r\n\tReturnValue = 0;\r\n};\r\n\r\n",
                Computer, pi.dwProcessId);
        if (RunWmicFile(Args, &Bytes, &Size))
        {
            CheckBytes("call file", Bytes, Size, Expected);
            free(Bytes);
        }
        if (WaitForSingleObject(pi.hProcess, 10000) == WAIT_TIMEOUT)
            TerminateProcess(pi.hProcess, 1);
        CloseHandle(pi.hProcess);
    }
    if (RunWmicFile("process where \"name='no-such-process.exe'\" call terminate", &Bytes, &Size))
    {
        CheckBytes("call file, no instance", Bytes, Size, "No Instance(s) Available.\r\r\n");
        free(Bytes);
    }
}

/* ExecutablePath of a process created with a full path, as on Windows 11 26100: the path as
   it was given, in the caller's spelling, where Name is the file's own spelling */
static void TestExecutablePath(BOOL Lower)
{
    char Path[MAX_PATH], Args[MAX_PATH + 96], Expected[MAX_PATH + 32], *Text, *Line, *End;
    DWORD ExitCode, Size, ProcessId = 0;
    HANDLE Process;

    if (!GetWindowsDirectoryA(Path, MAX_PATH - 32))
        return;
    strcat(Path, "\\System32\\PiNg.ExE");
    if (Lower)
        _strlwr(Path);
    sprintf(Args, "process call create \"%s -n 60 127.0.0.1\"", Path);
    /* The child inherits the output of wmic: a pipe would stay open until it exits */
    if (!RunWmicFile(Args, &Text, &Size))
        return;
    ok(strstr(Text, "ReturnValue = 0;") != NULL, "executable path %s: create failed\n", Path);
    if ((Line = strstr(Text, "ProcessId = ")) != NULL)
        ProcessId = strtoul(Line + 12, NULL, 10);
    free(Text);
    ok(ProcessId != 0, "executable path %s: no ProcessId\n", Path);
    if (!ProcessId)
        return;

    sprintf(Args, "process where processid=%lu get executablepath /value", ProcessId);
    if (RunWmic(Args, &Text, &ExitCode))
    {
        sprintf(Expected, "ExecutablePath=%s", Path);
        Line = strstr(Text, "ExecutablePath=");
        if (Line && (End = strpbrk(Line, "\r\n")) != NULL)
            *End = 0;
        ok(Line && strcmp(Line, Expected) == 0, "executable path: got '%s', expected '%s'\n",
           Line ? Line : "(none)", Expected);
        free(Text);
    }

    Process = OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, ProcessId);
    if (Process)
    {
        TerminateProcess(Process, 1);
        WaitForSingleObject(Process, 10000);
        CloseHandle(Process);
    }
}

START_TEST(wmic)
{
    /* Reason (documented: Win32_Process.Terminate(uint32 Reason)) becomes the exit code */
    TestTerminate("", 0);
    TestTerminate("7", 7);
    TestNoInstance();
    TestTerminateLike();
    TestCsv();
    TestTable();
    TestInvalidQuery();
    TestCallFile();
    TestCsvNoInstanceFile();
    TestCreate();
    TestExecutablePath(FALSE);
    TestExecutablePath(TRUE);
}
