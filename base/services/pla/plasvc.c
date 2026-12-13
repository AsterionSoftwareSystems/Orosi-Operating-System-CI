/*
 * PROJECT:     Orosi
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Performance Logs & Alerts: runs the user-defined data collector sets of Performance Monitor
 *
 * The sets live in %ProgramData%\Orosi\PLA\Sets\<name>.ini (administrators and SYSTEM write, users read):
 *   [Set]       Name, Description, RootPath (environment strings allowed), Duration (seconds, 0 = until
 *               stopped), Run (1 = the console asked to run it)
 *   [Counters]  Name (collector name, DataCollector01), Interval (seconds), Format (CSV or TSV),
 *               Count, 1..Count (counter paths)
 * The service writes the state of each set to %ProgramData%\Orosi\PLA\Status\<name>.ini:
 *   [Status]    State (Running or Stopped), Output (the folder of the current or last run), Error
 * Each run logs into <RootPath>\<COMPUTER>_<yyyyMMdd>-<NNNNNN>\<collector name>.csv.
 * The console asks for a rescan with the user-defined control 128 after it changes Run.
 */

#include <windows.h>
#include <sddl.h>
#include <pdh.h>
#include <pdhmsg.h>
#include <wchar.h>
#include <stdlib.h>

#define PLA_CONTROL_RESCAN  128
#define PLA_MAX_COUNTERS    512

static const WCHAR ServiceName[] = L"pla";
static SERVICE_STATUS_HANDLE StatusHandle;
static SERVICE_STATUS Status;
static HANDLE StopEvent, RescanEvent;
static CRITICAL_SECTION RunLock;
static WCHAR SetsDir[MAX_PATH], StatusDir[MAX_PATH];

struct run
{
    struct run *next;
    WCHAR       name[MAX_PATH];
    HANDLE      thread;
    HANDLE      stop;
};
static struct run *Runs;

static void report(DWORD state, DWORD exitCode, DWORD waitHint)
{
    Status.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
    Status.dwCurrentState = state;
    Status.dwControlsAccepted = state == SERVICE_RUNNING ? SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN : 0;
    Status.dwWin32ExitCode = exitCode;
    Status.dwWaitHint = waitHint;
    if (state == SERVICE_RUNNING || state == SERVICE_STOPPED) Status.dwCheckPoint = 0;
    else Status.dwCheckPoint++;
    SetServiceStatus(StatusHandle, &Status);
}

/* a directory that only SYSTEM and administrators change; users read it */
static BOOL make_private_dir(const WCHAR *path)
{
    SECURITY_ATTRIBUTES sa = {sizeof(sa), NULL, FALSE};
    BOOL ok;

    if (GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES) return TRUE;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;OICI;FR;;;AU)",
                                                              SDDL_REVISION_1, &sa.lpSecurityDescriptor, NULL))
        return FALSE;
    ok = CreateDirectoryW(path, &sa) || GetLastError() == ERROR_ALREADY_EXISTS;
    LocalFree(sa.lpSecurityDescriptor);
    return ok;
}

/* creates every missing folder of a path */
static BOOL make_dirs(const WCHAR *path)
{
    WCHAR buffer[MAX_PATH], *p;

    if (wcslen(path) >= MAX_PATH) return FALSE;
    wcscpy(buffer, path);
    for (p = buffer + 3; *p; p++)
    {
        if (*p != L'\\') continue;
        *p = 0;
        if (!CreateDirectoryW(buffer, NULL) && GetLastError() != ERROR_ALREADY_EXISTS) { *p = L'\\'; return FALSE; }
        *p = L'\\';
    }
    return CreateDirectoryW(buffer, NULL) || GetLastError() == ERROR_ALREADY_EXISTS;
}

static void set_file(const WCHAR *name, WCHAR *path)
{
    _snwprintf(path, MAX_PATH, L"%s\\%s.ini", SetsDir, name);
    path[MAX_PATH - 1] = 0;
}

static void write_status(const WCHAR *name, const WCHAR *state, const WCHAR *output, DWORD error)
{
    WCHAR path[MAX_PATH], number[16];

    _snwprintf(path, MAX_PATH, L"%s\\%s.ini", StatusDir, name);
    path[MAX_PATH - 1] = 0;
    WritePrivateProfileStringW(L"Status", L"State", state, path);
    if (output) WritePrivateProfileStringW(L"Status", L"Output", output, path);
    _snwprintf(number, 16, L"%lu", error);
    number[15] = 0;
    WritePrivateProfileStringW(L"Status", L"Error", number, path);
}

/* <root>\<COMPUTER>_<yyyyMMdd>-<NNNNNN>, the first index not used yet */
static BOOL next_output(const WCHAR *root, WCHAR *out)
{
    WCHAR computer[MAX_COMPUTERNAME_LENGTH + 1];
    DWORD len = ARRAYSIZE(computer), i;
    SYSTEMTIME now;

    if (!GetComputerNameW(computer, &len)) wcscpy(computer, L"LOCAL");
    GetLocalTime(&now);
    for (i = 1; i < 1000000; i++)
    {
        _snwprintf(out, MAX_PATH, L"%s\\%s_%04u%02u%02u-%06lu", root, computer, now.wYear, now.wMonth, now.wDay, i);
        out[MAX_PATH - 1] = 0;
        if (GetFileAttributesW(out) == INVALID_FILE_ATTRIBUTES) return make_dirs(out);
    }
    return FALSE;
}

struct collect_args
{
    WCHAR  name[MAX_PATH];
    HANDLE stop;
};

static DWORD WINAPI collect_thread(LPVOID param)
{
    struct collect_args *args = param;
    WCHAR file[MAX_PATH], raw[MAX_PATH], root[MAX_PATH], output[MAX_PATH], log[MAX_PATH], collector[64], format[8], key[16];
    WCHAR counter[PDH_MAX_COUNTER_NAME];
    DWORD interval, duration, count, i, type, added = 0, error = ERROR_SUCCESS;
    PDH_HQUERY query = NULL;
    PDH_HCOUNTER handle;
    PDH_HLOG hlog = NULL;
    DWORD started;
    BOOL timedOut = FALSE;

    set_file(args->name, file);
    GetPrivateProfileStringW(L"Set", L"RootPath", L"%SystemDrive%\\PerfLogs\\Admin", raw, MAX_PATH, file);
    if (!ExpandEnvironmentStringsW(raw, root, MAX_PATH)) wcscpy(root, raw);
    duration = GetPrivateProfileIntW(L"Set", L"Duration", 0, file);
    interval = GetPrivateProfileIntW(L"Counters", L"Interval", 15, file);
    if (!interval) interval = 1;
    count = GetPrivateProfileIntW(L"Counters", L"Count", 0, file);
    if (count > PLA_MAX_COUNTERS) count = PLA_MAX_COUNTERS;
    GetPrivateProfileStringW(L"Counters", L"Name", L"DataCollector01", collector, ARRAYSIZE(collector), file);
    GetPrivateProfileStringW(L"Counters", L"Format", L"CSV", format, ARRAYSIZE(format), file);
    type = _wcsicmp(format, L"TSV") ? PDH_LOG_TYPE_CSV : PDH_LOG_TYPE_TSV;

    if (!next_output(root, output)) { error = GetLastError(); goto done; }
    _snwprintf(log, MAX_PATH, L"%s\\%s.%s", output, collector, type == PDH_LOG_TYPE_TSV ? L"tsv" : L"csv");
    log[MAX_PATH - 1] = 0;
    if ((error = PdhOpenQueryW(NULL, 0, &query))) goto done;
    for (i = 1; i <= count; i++)
    {
        _snwprintf(key, ARRAYSIZE(key), L"%lu", i);
        key[ARRAYSIZE(key) - 1] = 0;
        if (GetPrivateProfileStringW(L"Counters", key, L"", counter, ARRAYSIZE(counter), file) &&
            PdhAddCounterW(query, counter, 0, &handle) == ERROR_SUCCESS)
            added++;
    }
    if (!added) { error = (DWORD)PDH_CSTATUS_NO_COUNTER; goto done; }
    if ((error = PdhOpenLogW(log, PDH_LOG_WRITE_ACCESS | PDH_LOG_CREATE_ALWAYS, &type, query, 0, NULL, &hlog))) goto done;
    write_status(args->name, L"Running", output, ERROR_SUCCESS);

    started = GetTickCount();
    for (;;)
    {
        PdhUpdateLogW(hlog, NULL);
        if (duration && GetTickCount() - started >= duration * 1000) { timedOut = TRUE; break; }
        if (WaitForSingleObject(args->stop, interval * 1000) != WAIT_TIMEOUT) break;
    }

done:
    if (hlog) PdhCloseLog(hlog, PDH_FLAGS_CLOSE_QUERY);
    else if (query) PdhCloseQuery(query);
    write_status(args->name, L"Stopped", error && !hlog ? NULL : output, error);
    if (timedOut || error) WritePrivateProfileStringW(L"Set", L"Run", L"0", file);   /* the run is over */
    free(args);
    return error;
}

static BOOL running(const WCHAR *name)
{
    struct run *r;
    DWORD code;

    for (r = Runs; r; r = r->next)
        if (!_wcsicmp(r->name, name) && GetExitCodeThread(r->thread, &code) && code == STILL_ACTIVE) return TRUE;
    return FALSE;
}

static void start_run(const WCHAR *name)
{
    struct collect_args *args;
    struct run *r;

    if (running(name) || !(args = calloc(1, sizeof(*args)))) return;
    if (!(r = calloc(1, sizeof(*r)))) { free(args); return; }
    wcsncpy(r->name, name, MAX_PATH - 1);
    wcsncpy(args->name, name, MAX_PATH - 1);
    r->stop = args->stop = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!r->stop || !(r->thread = CreateThread(NULL, 0, collect_thread, args, 0, NULL)))
    {
        if (r->stop) CloseHandle(r->stop);
        free(args);
        free(r);
        return;
    }
    r->next = Runs;
    Runs = r;
}

/* stops the runs that are no longer asked for and drops the finished ones; all when everything is true */
static void prune_runs(BOOL everything)
{
    struct run **link = &Runs, *r;
    WCHAR file[MAX_PATH];
    DWORD code;

    while ((r = *link))
    {
        BOOL alive = GetExitCodeThread(r->thread, &code) && code == STILL_ACTIVE;
        set_file(r->name, file);
        if (alive && (everything || GetFileAttributesW(file) == INVALID_FILE_ATTRIBUTES ||
                      !GetPrivateProfileIntW(L"Set", L"Run", 0, file)))
        {
            SetEvent(r->stop);
            WaitForSingleObject(r->thread, 30000);
            alive = FALSE;
        }
        if (alive) { link = &r->next; continue; }
        *link = r->next;
        CloseHandle(r->thread);
        CloseHandle(r->stop);
        free(r);
    }
}

static void rescan(void)
{
    WCHAR pattern[MAX_PATH], file[MAX_PATH], name[MAX_PATH];
    WIN32_FIND_DATAW find;
    HANDLE search;
    size_t len;

    EnterCriticalSection(&RunLock);
    prune_runs(FALSE);
    _snwprintf(pattern, MAX_PATH, L"%s\\*.ini", SetsDir);
    pattern[MAX_PATH - 1] = 0;
    if ((search = FindFirstFileW(pattern, &find)) != INVALID_HANDLE_VALUE)
    {
        do
        {
            if (find.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
            wcsncpy(name, find.cFileName, MAX_PATH - 1);
            name[MAX_PATH - 1] = 0;
            if ((len = wcslen(name)) < 5) continue;
            name[len - 4] = 0;
            set_file(name, file);
            if (GetPrivateProfileIntW(L"Set", L"Run", 0, file)) start_run(name);
        } while (FindNextFileW(search, &find));
        FindClose(search);
    }
    LeaveCriticalSection(&RunLock);
}

/* at service start nothing runs: only the sets named in the start arguments keep their request */
static void reset_requests(DWORD argc, LPWSTR *argv)
{
    WCHAR pattern[MAX_PATH], file[MAX_PATH], name[MAX_PATH];
    WIN32_FIND_DATAW find;
    HANDLE search;
    DWORD i;
    size_t len;

    _snwprintf(pattern, MAX_PATH, L"%s\\*.ini", SetsDir);
    pattern[MAX_PATH - 1] = 0;
    if ((search = FindFirstFileW(pattern, &find)) == INVALID_HANDLE_VALUE) return;
    do
    {
        BOOL keep = FALSE;
        wcsncpy(name, find.cFileName, MAX_PATH - 1);
        name[MAX_PATH - 1] = 0;
        if ((len = wcslen(name)) < 5) continue;
        name[len - 4] = 0;
        for (i = 1; i < argc; i++) if (!_wcsicmp(argv[i], name)) keep = TRUE;
        set_file(name, file);
        if (!keep) WritePrivateProfileStringW(L"Set", L"Run", L"0", file);
        write_status(name, L"Stopped", NULL, ERROR_SUCCESS);
    } while (FindNextFileW(search, &find));
    FindClose(search);
}

static DWORD WINAPI handler(DWORD control, DWORD type, LPVOID data, LPVOID context)
{
    switch (control)
    {
    case SERVICE_CONTROL_STOP:
    case SERVICE_CONTROL_SHUTDOWN:
        report(SERVICE_STOP_PENDING, NO_ERROR, 30000);
        SetEvent(StopEvent);
        return NO_ERROR;
    case PLA_CONTROL_RESCAN:
        SetEvent(RescanEvent);
        return NO_ERROR;
    case SERVICE_CONTROL_INTERROGATE:
        SetServiceStatus(StatusHandle, &Status);
        return NO_ERROR;
    }
    return ERROR_CALL_NOT_IMPLEMENTED;
}

static void WINAPI service_main(DWORD argc, LPWSTR *argv)
{
    WCHAR base[MAX_PATH];
    HANDLE waits[2];

    if (!(StatusHandle = RegisterServiceCtrlHandlerExW(ServiceName, handler, NULL))) return;
    report(SERVICE_START_PENDING, NO_ERROR, 3000);
    InitializeCriticalSection(&RunLock);
    StopEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    RescanEvent = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (!ExpandEnvironmentStringsW(L"%ProgramData%\\Orosi", base, MAX_PATH) || !StopEvent || !RescanEvent)
    {
        report(SERVICE_STOPPED, GetLastError(), 0);
        return;
    }
    CreateDirectoryW(base, NULL);
    wcscat(base, L"\\PLA");
    _snwprintf(SetsDir, MAX_PATH, L"%s\\Sets", base);
    _snwprintf(StatusDir, MAX_PATH, L"%s\\Status", base);
    if (!make_private_dir(base) || !make_private_dir(SetsDir) || !make_private_dir(StatusDir))
    {
        report(SERVICE_STOPPED, GetLastError(), 0);
        return;
    }
    reset_requests(argc, argv);
    report(SERVICE_RUNNING, NO_ERROR, 0);
    rescan();

    waits[0] = StopEvent;
    waits[1] = RescanEvent;
    while (WaitForMultipleObjects(2, waits, FALSE, INFINITE) == WAIT_OBJECT_0 + 1) rescan();

    EnterCriticalSection(&RunLock);
    prune_runs(TRUE);
    LeaveCriticalSection(&RunLock);
    report(SERVICE_STOPPED, NO_ERROR, 0);
}

int wmain(int argc, WCHAR *argv[])
{
    SERVICE_TABLE_ENTRYW table[] = {{(LPWSTR)ServiceName, service_main}, {NULL, NULL}};

    return StartServiceCtrlDispatcherW(table) ? 0 : (int)GetLastError();
}
