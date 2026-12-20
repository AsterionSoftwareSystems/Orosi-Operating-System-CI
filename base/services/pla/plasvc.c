/*
 * PROJECT:     Orosi
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Performance Logs & Alerts: runs the user-defined data collector sets of Performance Monitor
 *
 * The service runs as LocalSystem, so it only acts on what administrators wrote:
 *   HKLM\SOFTWARE\Orosi\PLA\Sets\<name>    Description, Template, RootPath (REG_EXPAND_SZ), Duration (seconds,
 *                                         0 = until stopped), Run (1 = run it), Collector, Interval, Format (CSV
 *                                         or TSV), Counters (REG_MULTI_SZ)
 *   HKLM\SOFTWARE\Orosi\PLA\Status\<name>  State (Running or Stopped), Output (the run folder), Error, Reason
 * The PLA key is created with an administrators-only descriptor; an existing one must be owned by SYSTEM,
 * Administrators or TrustedInstaller, must not be a link and must give nobody else write access, or the
 * service does not start. Each run logs into <RootPath>\<COMPUTER>_<yyyyMMdd>-<NNNNNN>\<collector>.csv: every
 * existing folder of that path must not be a reparse point nor owned by or tamperable by other users (the
 * root itself: not writable by them); missing folders and the run folder are created administrators-only.
 * The console asks for a rescan with the user-defined control 128 after it changes Run.
 */

#include <windows.h>
#include <sddl.h>
#include <aclapi.h>
#include <winioctl.h>
#include <pdh.h>
#include <pdhmsg.h>
#include <wchar.h>
#include <wctype.h>
#include <stdlib.h>

#define PLA_CONTROL_RESCAN  128
#define PLA_MAX_COUNTERS    512
#define PLA_KEY             L"SOFTWARE\\Orosi\\PLA"

/* registry: SYSTEM and Administrators full, authenticated users read */
static const WCHAR StoreSddl[] = L"D:P(A;CI;KA;;;SY)(A;CI;KA;;;BA)(A;CI;KR;;;AU)";
/* log folders: SYSTEM and Administrators only, as Windows creates PerfLogs */
static const WCHAR LogSddl[] = L"D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)";

/* rights that let another user change a key or a folder, or what it holds */
#define KEY_TAMPER   (KEY_SET_VALUE | KEY_CREATE_SUB_KEY | KEY_CREATE_LINK | DELETE | WRITE_DAC | WRITE_OWNER | \
                      GENERIC_WRITE | GENERIC_ALL | MAXIMUM_ALLOWED)
#define DIR_TAMPER   (DELETE | FILE_DELETE_CHILD | WRITE_DAC | WRITE_OWNER | GENERIC_WRITE | GENERIC_ALL | MAXIMUM_ALLOWED)
#define DIR_WRITE    (DIR_TAMPER | FILE_WRITE_DATA | FILE_APPEND_DATA | FILE_WRITE_EA | FILE_WRITE_ATTRIBUTES)

static const WCHAR ServiceName[] = L"pla";
static SERVICE_STATUS_HANDLE StatusHandle;
static SERVICE_STATUS Status;
static HANDLE StopEvent, RescanEvent;
static CRITICAL_SECTION RunLock;
static HKEY SetsKey, StatusKey;
static PSID TrustedInstallerSid;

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

static BOOL trusted_sid(PSID sid)
{
    return IsWellKnownSid(sid, WinLocalSystemSid) || IsWellKnownSid(sid, WinBuiltinAdministratorsSid) ||
           (TrustedInstallerSid && EqualSid(sid, TrustedInstallerSid));
}

/* the owner is SYSTEM, Administrators or TrustedInstaller and no one else is granted any of the forbidden rights */
static BOOL trusted_descriptor(PSID owner, PACL dacl, DWORD forbidden)
{
    DWORD i;

    if (!owner || !trusted_sid(owner) || !dacl) return FALSE;      /* a NULL DACL grants everything to everyone */
    for (i = 0; i < dacl->AceCount; i++)
    {
        ACE_HEADER *ace;
        if (!GetAce(dacl, i, (void **)&ace)) return FALSE;
        if (ace->AceFlags & INHERIT_ONLY_ACE) continue;              /* applies to children only */
        if (ace->AceType == ACCESS_DENIED_ACE_TYPE) continue;
        if (ace->AceType != ACCESS_ALLOWED_ACE_TYPE) return FALSE;   /* object or callback grants: not trusted */
        if (!trusted_sid((PSID)&((ACCESS_ALLOWED_ACE *)ace)->SidStart) && (((ACCESS_ALLOWED_ACE *)ace)->Mask & forbidden))
            return FALSE;
    }
    return TRUE;
}

static BOOL trusted_handle(HANDLE handle, SE_OBJECT_TYPE type, DWORD forbidden)
{
    PSECURITY_DESCRIPTOR sd = NULL;
    PSID owner = NULL;
    PACL dacl = NULL;
    BOOL ok;

    if (GetSecurityInfo(handle, type, OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION, &owner, NULL, &dacl, NULL, &sd))
        return FALSE;
    ok = trusted_descriptor(owner, dacl, forbidden);
    LocalFree(sd);
    return ok;
}

/* opens (creating it administrators-only when missing) one key of the store, after checking an existing one */
static BOOL store_key(HKEY parent, const WCHAR *name, DWORD forbidden, HKEY *out)
{
    SECURITY_ATTRIBUTES sa = {sizeof(sa), NULL, FALSE};
    DWORD disposition, type, size;
    HKEY key;
    LONG r;
    BOOL ok;

    *out = NULL;
    r = RegOpenKeyExW(parent, name, REG_OPTION_OPEN_LINK, READ_CONTROL | KEY_QUERY_VALUE, &key);
    if (r == ERROR_INVALID_PARAMETER)   /* no link opening: the owner check still covers a link someone else made */
        r = RegOpenKeyExW(parent, name, 0, READ_CONTROL | KEY_QUERY_VALUE, &key);
    if (r == ERROR_FILE_NOT_FOUND)
    {
        if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(StoreSddl, SDDL_REVISION_1, &sa.lpSecurityDescriptor, NULL))
            return FALSE;
        r = RegCreateKeyExW(parent, name, 0, NULL, 0, KEY_ALL_ACCESS, &sa, out, &disposition);
        LocalFree(sa.lpSecurityDescriptor);
        if (r) return FALSE;
        if (disposition == REG_CREATED_NEW_KEY) return TRUE;
        RegCloseKey(*out);                                          /* someone was faster: check theirs */
        *out = NULL;
        r = RegOpenKeyExW(parent, name, REG_OPTION_OPEN_LINK, READ_CONTROL | KEY_QUERY_VALUE, &key);
    }
    if (r) return FALSE;
    size = 0;
    ok = trusted_handle(key, SE_REGISTRY_KEY, forbidden) &&
         RegQueryValueExW(key, L"SymbolicLinkValue", NULL, &type, NULL, &size) == ERROR_FILE_NOT_FOUND;
    RegCloseKey(key);
    return ok && !RegOpenKeyExW(parent, name, 0, KEY_ALL_ACCESS, out);
}

/* the store: HKLM\SOFTWARE\Orosi (others may add keys) \PLA (administrators only) \Sets \Status */
static BOOL open_store(void)
{
    HKEY software, orosi = NULL, pla = NULL;
    DWORD disposition;
    BOOL ok = FALSE;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE", 0, KEY_CREATE_SUB_KEY, &software)) return FALSE;
    if (!RegCreateKeyExW(software, L"Orosi", 0, NULL, 0, KEY_CREATE_SUB_KEY, NULL, &orosi, &disposition))
    {
        RegCloseKey(orosi);
        if (store_key(software, L"Orosi", DELETE | WRITE_DAC | WRITE_OWNER | GENERIC_ALL, &orosi) &&
            store_key(orosi, L"PLA", KEY_TAMPER, &pla) &&
            store_key(pla, L"Sets", KEY_TAMPER, &SetsKey) &&
            store_key(pla, L"Status", KEY_TAMPER, &StatusKey))
            ok = TRUE;
    }
    if (pla) RegCloseKey(pla);
    if (orosi) RegCloseKey(orosi);
    RegCloseKey(software);
    return ok;
}

static DWORD get_dword(HKEY key, const WCHAR *value, DWORD fallback)
{
    DWORD data, size = sizeof(data), type;
    return RegQueryValueExW(key, value, NULL, &type, (BYTE *)&data, &size) || type != REG_DWORD ? fallback : data;
}

static void get_string(HKEY key, const WCHAR *value, const WCHAR *fallback, WCHAR *out, DWORD chars)
{
    DWORD size = (chars - 1) * sizeof(WCHAR), type;
    if (RegQueryValueExW(key, value, NULL, &type, (BYTE *)out, &size) || (type != REG_SZ && type != REG_EXPAND_SZ))
    {
        wcsncpy(out, fallback, chars - 1);
        out[chars - 1] = 0;
        return;
    }
    out[min(size / sizeof(WCHAR), chars - 1)] = 0;
}

static void set_dword(HKEY key, const WCHAR *value, DWORD data)
{
    RegSetValueExW(key, value, 0, REG_DWORD, (const BYTE *)&data, sizeof(data));
}

static void set_string(HKEY key, const WCHAR *value, const WCHAR *data)
{
    RegSetValueExW(key, value, 0, REG_SZ, (const BYTE *)data, (DWORD)((wcslen(data) + 1) * sizeof(WCHAR)));
}

static void write_status(const WCHAR *name, const WCHAR *state, const WCHAR *output, DWORD error, const WCHAR *reason)
{
    HKEY key;

    if (RegCreateKeyExW(StatusKey, name, 0, NULL, 0, KEY_SET_VALUE, NULL, &key, NULL)) return;
    set_string(key, L"State", state);
    if (output) set_string(key, L"Output", output);
    set_dword(key, L"Error", error);
    set_string(key, L"Reason", reason ? reason : L"");
    RegCloseKey(key);
}

static void set_run(const WCHAR *name, DWORD run)
{
    HKEY key;

    if (RegOpenKeyExW(SetsKey, name, 0, KEY_SET_VALUE, &key)) return;
    set_dword(key, L"Run", run);
    RegCloseKey(key);
}

/* a file or folder name of one part: no separators, no wildcard or reserved characters, no ".." */
static BOOL valid_leaf(const WCHAR *name)
{
    size_t len = wcslen(name);
    return len && len < 64 && !wcspbrk(name, L"\\/:*?\"<>|") && !wcsstr(name, L"..") && name[len - 1] != L' ';
}

/* one folder of the output path: a real folder (no reparse point) that other users cannot tamper with */
static BOOL trusted_dir(const WCHAR *path, DWORD forbidden)
{
    BY_HANDLE_FILE_INFORMATION info;
    HANDLE dir;
    BOOL ok;

    dir = CreateFileW(path, READ_CONTROL | FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                      NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (dir == INVALID_HANDLE_VALUE) return FALSE;
    ok = GetFileInformationByHandle(dir, &info) && (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) &&
         !(info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) && (!forbidden || trusted_handle(dir, SE_FILE_OBJECT, forbidden));
    if (ok)
    {
        /* ask the file system too: a reparse point it keeps without the attribute is still not followed blindly */
        BYTE data[MAXIMUM_REPARSE_DATA_BUFFER_SIZE];
        DWORD returned;
        if (DeviceIoControl(dir, FSCTL_GET_REPARSE_POINT, NULL, 0, data, sizeof(data), &returned, NULL)) ok = FALSE;
        else if (GetLastError() != ERROR_NOT_A_REPARSE_POINT && GetLastError() != ERROR_INVALID_FUNCTION &&
                 GetLastError() != ERROR_NOT_SUPPORTED && GetLastError() != ERROR_INVALID_PARAMETER)
            ok = FALSE;
    }
    CloseHandle(dir);
    return ok;
}

static BOOL create_private_dir(const WCHAR *path, BOOL acls)
{
    SECURITY_ATTRIBUTES sa = {sizeof(sa), NULL, FALSE};
    BOOL ok;

    if (acls && !ConvertStringSecurityDescriptorToSecurityDescriptorW(LogSddl, SDDL_REVISION_1, &sa.lpSecurityDescriptor, NULL))
        return FALSE;
    ok = CreateDirectoryW(path, acls ? &sa : NULL);
    if (sa.lpSecurityDescriptor) LocalFree(sa.lpSecurityDescriptor);
    return ok;
}

/* checks and completes <root>: an absolute drive path whose existing folders are trusted (the root itself not
 * writable by other users) and whose missing folders are created administrators-only. Volumes without
 * persistent ACLs (FAT) have neither owners nor reparse points to check. */
static BOOL prepare_root(const WCHAR *raw, WCHAR *root, BOOL *acls, const WCHAR **reason)
{
    WCHAR expanded[MAX_PATH], drive[4], *p;
    DWORD flags = 0, len;

    if (!ExpandEnvironmentStringsW(raw, expanded, MAX_PATH)) { *reason = L"The root directory is too long."; return FALSE; }
    len = GetFullPathNameW(expanded, MAX_PATH, root, NULL);
    if (!len || len >= MAX_PATH || !iswalpha(root[0]) || root[1] != L':' || root[2] != L'\\')
    {
        *reason = L"The root directory must be a full path on a local drive.";
        return FALSE;
    }
    while ((len = (DWORD)wcslen(root)) > 3 && root[len - 1] == L'\\') root[len - 1] = 0;
    if (wcslen(root) <= 3) { *reason = L"The root directory cannot be the root of a drive."; return FALSE; }
    drive[0] = root[0]; drive[1] = L':'; drive[2] = L'\\'; drive[3] = 0;
    if (!GetVolumeInformationW(drive, NULL, 0, NULL, NULL, &flags, NULL, 0)) { *reason = L"The drive of the root directory is not available."; return FALSE; }
    *acls = (flags & FILE_PERSISTENT_ACLS) != 0;

    for (p = root + 3; ; p++)
    {
        WCHAR saved = *p;
        BOOL last = saved == 0;
        DWORD attributes;

        if (saved != L'\\' && saved != 0) continue;
        *p = 0;
        attributes = GetFileAttributesW(root);
        if (attributes == INVALID_FILE_ATTRIBUTES)
        {
            if (!create_private_dir(root, *acls) && GetLastError() != ERROR_ALREADY_EXISTS)
            {
                *p = saved;
                *reason = L"A folder of the root directory could not be created.";
                return FALSE;
            }
            if (GetLastError() == ERROR_ALREADY_EXISTS) attributes = GetFileAttributesW(root);   /* someone was faster */
        }
        if (attributes != INVALID_FILE_ATTRIBUTES &&
            !trusted_dir(root, *acls ? (last ? DIR_WRITE : DIR_TAMPER) : 0))
        {
            *p = saved;
            *reason = L"A folder of the root directory is a link or can be changed by other users.";
            return FALSE;
        }
        *p = saved;
        if (last) return TRUE;
    }
}

/* <root>\<COMPUTER>_<yyyyMMdd>-<NNNNNN>, the first index not used yet, created administrators-only */
static BOOL next_output(const WCHAR *root, BOOL acls, WCHAR *out)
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
        if (create_private_dir(out, acls)) return TRUE;
        if (GetLastError() != ERROR_ALREADY_EXISTS) return FALSE;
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
    WCHAR raw[MAX_PATH], root[MAX_PATH], output[MAX_PATH], log[MAX_PATH], collector[64], format[8];
    WCHAR *counters = NULL, *counter;
    const WCHAR *reason = NULL;
    DWORD interval, duration, type, added = 0, error = ERROR_SUCCESS, size = 0, kind, count = 0;
    PDH_HQUERY query = NULL;
    PDH_HCOUNTER handle;
    PDH_HLOG hlog = NULL;
    DWORD started;
    BOOL timedOut = FALSE, acls = TRUE, haveOutput = FALSE;
    HKEY set;

    if (RegOpenKeyExW(SetsKey, args->name, 0, KEY_QUERY_VALUE, &set)) { error = ERROR_FILE_NOT_FOUND; goto done; }
    get_string(set, L"RootPath", L"", raw, MAX_PATH);
    if (!raw[0]) _snwprintf(raw, MAX_PATH, L"%%SystemDrive%%\\PerfLogs\\Admin\\%s", args->name);   /* the Windows default */
    raw[MAX_PATH - 1] = 0;
    duration = get_dword(set, L"Duration", 0);
    interval = get_dword(set, L"Interval", 15);
    if (!interval) interval = 1;
    get_string(set, L"Collector", L"DataCollector01", collector, ARRAYSIZE(collector));
    get_string(set, L"Format", L"CSV", format, ARRAYSIZE(format));
    if (!RegQueryValueExW(set, L"Counters", NULL, &kind, NULL, &size) && kind == REG_MULTI_SZ && size &&
        (counters = calloc(1, size + 2 * sizeof(WCHAR))))
        RegQueryValueExW(set, L"Counters", NULL, &kind, (BYTE *)counters, &size);
    RegCloseKey(set);
    type = _wcsicmp(format, L"TSV") ? PDH_LOG_TYPE_CSV : PDH_LOG_TYPE_TSV;

    if (!valid_leaf(collector)) { error = ERROR_INVALID_NAME; reason = L"The collector name is not a valid file name."; goto done; }
    if (!prepare_root(raw, root, &acls, &reason)) { error = ERROR_ACCESS_DENIED; goto done; }
    if (!next_output(root, acls, output)) { error = GetLastError(); reason = L"The run folder could not be created."; goto done; }
    haveOutput = TRUE;
    _snwprintf(log, MAX_PATH, L"%s\\%s.%s", output, collector, type == PDH_LOG_TYPE_TSV ? L"tsv" : L"csv");
    log[MAX_PATH - 1] = 0;
    if ((error = PdhOpenQueryW(NULL, 0, &query))) goto done;
    for (counter = counters; counter && *counter && count < PLA_MAX_COUNTERS; counter += wcslen(counter) + 1, count++)
        if (PdhAddCounterW(query, counter, 0, &handle) == ERROR_SUCCESS) added++;
    if (!added) { error = (DWORD)PDH_CSTATUS_NO_COUNTER; reason = L"None of the counters is available."; goto done; }
    if ((error = PdhOpenLogW(log, PDH_LOG_WRITE_ACCESS | PDH_LOG_CREATE_NEW, &type, query, 0, NULL, &hlog))) goto done;
    write_status(args->name, L"Running", output, ERROR_SUCCESS, NULL);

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
    free(counters);
    if (reason) OutputDebugStringW(reason);
    write_status(args->name, L"Stopped", haveOutput ? output : NULL, error, reason);
    if (timedOut || error) set_run(args->name, 0);              /* the run is over */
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

static BOOL wants_run(const WCHAR *name)
{
    HKEY key;
    DWORD run;

    if (RegOpenKeyExW(SetsKey, name, 0, KEY_QUERY_VALUE, &key)) return FALSE;
    run = get_dword(key, L"Run", 0);
    RegCloseKey(key);
    return run != 0;
}

/* stops the runs that are no longer asked for and drops the finished ones; all when everything is true */
static void prune_runs(BOOL everything)
{
    struct run **link = &Runs, *r;
    DWORD code;

    while ((r = *link))
    {
        BOOL alive = GetExitCodeThread(r->thread, &code) && code == STILL_ACTIVE;
        if (alive && (everything || !wants_run(r->name)))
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
    WCHAR name[256];
    DWORD i, len;

    EnterCriticalSection(&RunLock);
    prune_runs(FALSE);
    for (i = 0; len = ARRAYSIZE(name), !RegEnumKeyExW(SetsKey, i, name, &len, NULL, NULL, NULL, NULL); i++)
        if (wants_run(name)) start_run(name);
    LeaveCriticalSection(&RunLock);
}

/* at service start nothing runs: only the sets named in the start arguments keep their request */
static void reset_requests(DWORD argc, LPWSTR *argv)
{
    WCHAR name[256];
    DWORD i, j, len;

    for (i = 0; len = ARRAYSIZE(name), !RegEnumKeyExW(SetsKey, i, name, &len, NULL, NULL, NULL, NULL); i++)
    {
        BOOL keep = FALSE;
        for (j = 1; j < argc; j++) if (!_wcsicmp(argv[j], name)) keep = TRUE;
        if (!keep) set_run(name, 0);
        write_status(name, L"Stopped", NULL, ERROR_SUCCESS, NULL);
    }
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
    HANDLE waits[2];

    if (!(StatusHandle = RegisterServiceCtrlHandlerExW(ServiceName, handler, NULL))) return;
    report(SERVICE_START_PENDING, NO_ERROR, 3000);
    InitializeCriticalSection(&RunLock);
    ConvertStringSidToSidW(L"S-1-5-80-956008885-3418522649-1831038044-1853292631-2271478464", &TrustedInstallerSid);
    StopEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    RescanEvent = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (!StopEvent || !RescanEvent)
    {
        report(SERVICE_STOPPED, GetLastError(), 0);
        return;
    }
    if (!open_store())
    {
        OutputDebugStringW(L"pla: HKLM\\" PLA_KEY L" is not owned by SYSTEM or Administrators, is a link or can be changed by other users; the service does not start");
        report(SERVICE_STOPPED, ERROR_ACCESS_DENIED, 0);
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
