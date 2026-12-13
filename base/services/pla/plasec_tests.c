/*
 * PROJECT:     Orosi
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Performance Logs & Alerts: the service must not act on objects other users can control
 *
 * Run as an administrator. Each case recreates what a standard user could prepare before the manual-start
 * service runs (the object owned by BUILTIN\Users with full control for Users, or a junction), starts the
 * real "pla" service and checks what it did. Results go to stdout and to C:\plasec.txt.
 */

#include <windows.h>
#include <sddl.h>
#include <aclapi.h>
#include <shlwapi.h>
#include <wchar.h>
#include <stdio.h>
#include <stdlib.h>

#define PLA_KEY     L"SOFTWARE\\Orosi\\PLA"
#define LOG_SDDL    L"D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)"
#define DIR_WRITE   (DELETE | FILE_DELETE_CHILD | WRITE_DAC | WRITE_OWNER | GENERIC_WRITE | GENERIC_ALL | FILE_WRITE_DATA | \
                     FILE_APPEND_DATA | FILE_WRITE_EA | FILE_WRITE_ATTRIBUTES)
#define KEY_WRITE_RIGHTS (KEY_SET_VALUE | KEY_CREATE_SUB_KEY | KEY_CREATE_LINK | DELETE | WRITE_DAC | WRITE_OWNER | GENERIC_WRITE | GENERIC_ALL)

static FILE *Out;
static int Passed, Failed, Skipped;

static void say(const char *format, ...)
{
    va_list args;
    va_start(args, format);
    vprintf(format, args);
    va_end(args);
    if (Out)
    {
        va_start(args, format);
        vfprintf(Out, format, args);
        va_end(args);
        fflush(Out);
    }
}

static void result(const char *name, BOOL ok, const char *detail)
{
    say("%s %s%s%s\n", ok ? "PASS" : "FAIL", name, detail ? ": " : "", detail ? detail : "");
    if (ok) Passed++; else Failed++;
}

static void skip(const char *name, const char *why)
{
    say("SKIP %s: %s\n", name, why);
    Skipped++;
}

static void enable_privilege(const WCHAR *name)
{
    TOKEN_PRIVILEGES tp = {1};
    HANDLE token;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES, &token)) return;
    if (LookupPrivilegeValueW(NULL, name, &tp.Privileges[0].Luid))
    {
        tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
        AdjustTokenPrivileges(token, FALSE, &tp, 0, NULL, NULL);
    }
    CloseHandle(token);
}

/* ---- the service ---- */
static DWORD service_state(DWORD *exitCode)
{
    SC_HANDLE scm = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT), svc;
    SERVICE_STATUS st = {0};

    if (!scm) return 0;
    if ((svc = OpenServiceW(scm, L"pla", SERVICE_QUERY_STATUS)))
    {
        QueryServiceStatus(svc, &st);
        CloseServiceHandle(svc);
    }
    CloseServiceHandle(scm);
    if (exitCode) *exitCode = st.dwWin32ExitCode;
    return st.dwCurrentState;
}

static void stop_service(void)
{
    SC_HANDLE scm = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT), svc;
    SERVICE_STATUS st;
    int i;

    if (!scm) return;
    if ((svc = OpenServiceW(scm, L"pla", SERVICE_STOP | SERVICE_QUERY_STATUS)))
    {
        ControlService(svc, SERVICE_CONTROL_STOP, &st);
        CloseServiceHandle(svc);
    }
    CloseServiceHandle(scm);
    for (i = 0; i < 100 && service_state(NULL) != SERVICE_STOPPED; i++) Sleep(100);
}

/* starts the service (keeping the named set's request) and waits until it runs or stops */
static DWORD start_service(const WCHAR *set)
{
    SC_HANDLE scm = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT), svc;
    const WCHAR *args[1] = {set};
    DWORD state = 0;
    int i;

    if (!scm) return 0;
    if ((svc = OpenServiceW(scm, L"pla", SERVICE_START)))
    {
        StartServiceW(svc, set ? 1 : 0, set ? args : NULL);
        CloseServiceHandle(svc);
    }
    CloseServiceHandle(scm);
    for (i = 0; i < 100; i++)
    {
        state = service_state(NULL);
        if (state == SERVICE_RUNNING || state == SERVICE_STOPPED) break;
        Sleep(100);
    }
    return state;
}

/* ---- the store ---- */
static void delete_store(void)
{
    SHDeleteKeyW(HKEY_LOCAL_MACHINE, PLA_KEY);
}

static BOOL write_set(const WCHAR *name, const WCHAR *root, const WCHAR *collector, DWORD interval, DWORD duration)
{
    static const WCHAR counters[] = L"\\Processor(_Total)\\% Processor Time\0\\Memory\\Available MBytes\0";
    WCHAR path[256];
    DWORD run = 1;
    HKEY key;

    _snwprintf(path, ARRAYSIZE(path), L"%s\\Sets\\%s", PLA_KEY, name);
    path[ARRAYSIZE(path) - 1] = 0;
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, path, 0, NULL, 0, KEY_SET_VALUE, NULL, &key, NULL)) return FALSE;
    if (root) RegSetValueExW(key, L"RootPath", 0, REG_EXPAND_SZ, (const BYTE *)root, (DWORD)((wcslen(root) + 1) * sizeof(WCHAR)));
    if (collector) RegSetValueExW(key, L"Collector", 0, REG_SZ, (const BYTE *)collector, (DWORD)((wcslen(collector) + 1) * sizeof(WCHAR)));
    RegSetValueExW(key, L"Interval", 0, REG_DWORD, (const BYTE *)&interval, sizeof(interval));
    RegSetValueExW(key, L"Duration", 0, REG_DWORD, (const BYTE *)&duration, sizeof(duration));
    RegSetValueExW(key, L"Run", 0, REG_DWORD, (const BYTE *)&run, sizeof(run));
    RegSetValueExW(key, L"Counters", 0, REG_MULTI_SZ, (const BYTE *)counters, sizeof(counters));
    RegCloseKey(key);
    return TRUE;
}

static WCHAR LastState[32], LastReason[256];

/* the Error the service reported for a set; LastState and LastReason get its State and Reason */
static DWORD set_error(const WCHAR *name)
{
    WCHAR path[256];
    DWORD error = 0, size = sizeof(error), type;
    HKEY key;

    LastState[0] = LastReason[0] = 0;
    _snwprintf(path, ARRAYSIZE(path), L"%s\\Status\\%s", PLA_KEY, name);
    path[ARRAYSIZE(path) - 1] = 0;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, path, 0, KEY_QUERY_VALUE, &key)) return MAXDWORD;
    if (RegQueryValueExW(key, L"Error", NULL, &type, (BYTE *)&error, &size)) error = MAXDWORD;
    size = sizeof(LastState) - sizeof(WCHAR);
    RegQueryValueExW(key, L"State", NULL, &type, (BYTE *)LastState, &size);
    size = sizeof(LastReason) - sizeof(WCHAR);
    RegQueryValueExW(key, L"Reason", NULL, &type, (BYTE *)LastReason, &size);
    RegCloseKey(key);
    return error;
}

/* the object as a standard user would leave it: owned by BUILTIN\Users, Users with full control */
static BOOL squat(const WCHAR *name, SE_OBJECT_TYPE type)
{
    EXPLICIT_ACCESSW ea = {0};
    PSID users = NULL;
    PACL dacl = NULL;
    DWORD r;

    if (!ConvertStringSidToSidW(L"S-1-5-32-545", &users)) return FALSE;
    ea.grfAccessPermissions = GENERIC_ALL;
    ea.grfAccessMode = SET_ACCESS;
    ea.grfInheritance = SUB_CONTAINERS_AND_OBJECTS_INHERIT;
    ea.Trustee.TrusteeForm = TRUSTEE_IS_SID;
    ea.Trustee.TrusteeType = TRUSTEE_IS_GROUP;
    ea.Trustee.ptstrName = (LPWSTR)users;
    r = SetEntriesInAclW(1, &ea, NULL, &dacl);
    if (!r) r = SetNamedSecurityInfoW((LPWSTR)name, type, OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION,
                                      users, NULL, dacl, NULL);
    LocalFree(dacl);
    LocalFree(users);
    return r == ERROR_SUCCESS;
}

/* takes a squatted object back: owner Administrators, Administrators with full control down the tree */
static void unsquat(const WCHAR *name, SE_OBJECT_TYPE type)
{
    EXPLICIT_ACCESSW ea = {0};
    PSID admins = NULL;
    PACL dacl = NULL;

    if (!ConvertStringSidToSidW(L"S-1-5-32-544", &admins)) return;
    ea.grfAccessPermissions = GENERIC_ALL;
    ea.grfAccessMode = SET_ACCESS;
    ea.grfInheritance = SUB_CONTAINERS_AND_OBJECTS_INHERIT;
    ea.Trustee.TrusteeForm = TRUSTEE_IS_SID;
    ea.Trustee.TrusteeType = TRUSTEE_IS_GROUP;
    ea.Trustee.ptstrName = (LPWSTR)admins;
    if (!SetEntriesInAclW(1, &ea, NULL, &dacl))
        SetNamedSecurityInfoW((LPWSTR)name, type, OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION | UNPROTECTED_DACL_SECURITY_INFORMATION,
                              admins, NULL, dacl, NULL);
    LocalFree(dacl);
    LocalFree(admins);
}

/* no one but SYSTEM, Administrators or TrustedInstaller owns the object or may write to it */
static BOOL admin_only(const WCHAR *name, SE_OBJECT_TYPE type, DWORD forbidden)
{
    PSECURITY_DESCRIPTOR sd = NULL;
    PSID owner = NULL;
    PACL dacl = NULL;
    BOOL ok;
    DWORD i;

    if (GetNamedSecurityInfoW((LPWSTR)name, type, OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION, &owner, NULL, &dacl, NULL, &sd))
        return FALSE;
    ok = owner && dacl && (IsWellKnownSid(owner, WinLocalSystemSid) || IsWellKnownSid(owner, WinBuiltinAdministratorsSid));
    for (i = 0; ok && i < dacl->AceCount; i++)
    {
        ACCESS_ALLOWED_ACE *ace;
        PSID sid;
        if (!GetAce(dacl, i, (void **)&ace)) { ok = FALSE; break; }
        if (ace->Header.AceType != ACCESS_ALLOWED_ACE_TYPE || (ace->Header.AceFlags & INHERIT_ONLY_ACE)) continue;
        sid = (PSID)&ace->SidStart;
        if (!IsWellKnownSid(sid, WinLocalSystemSid) && !IsWellKnownSid(sid, WinBuiltinAdministratorsSid) && (ace->Mask & forbidden))
            ok = FALSE;
    }
    LocalFree(sd);
    return ok;
}

/* ---- files ---- */
static BOOL exists(const WCHAR *path)
{
    return GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES;
}

static void remove_tree(const WCHAR *path)
{
    WCHAR pattern[MAX_PATH], child[MAX_PATH];
    WIN32_FIND_DATAW find;
    DWORD attributes = GetFileAttributesW(path);
    HANDLE search;

    if (attributes == INVALID_FILE_ATTRIBUTES) return;
    if (!(attributes & FILE_ATTRIBUTE_DIRECTORY)) { SetFileAttributesW(path, FILE_ATTRIBUTE_NORMAL); DeleteFileW(path); return; }
    if (!(attributes & FILE_ATTRIBUTE_REPARSE_POINT))      /* a junction goes alone, never what it points to */
    {
        _snwprintf(pattern, MAX_PATH, L"%s\\*", path);
        pattern[MAX_PATH - 1] = 0;
        if ((search = FindFirstFileW(pattern, &find)) != INVALID_HANDLE_VALUE)
        {
            do
            {
                if (!wcscmp(find.cFileName, L".") || !wcscmp(find.cFileName, L"..")) continue;
                _snwprintf(child, MAX_PATH, L"%s\\%s", path, find.cFileName);
                child[MAX_PATH - 1] = 0;
                remove_tree(child);
            } while (FindNextFileW(search, &find));
            FindClose(search);
        }
    }
    RemoveDirectoryW(path);
}

static BOOL empty_dir(const WCHAR *path)
{
    WCHAR pattern[MAX_PATH];
    WIN32_FIND_DATAW find;
    HANDLE search;
    BOOL empty = TRUE;

    _snwprintf(pattern, MAX_PATH, L"%s\\*", path);
    pattern[MAX_PATH - 1] = 0;
    if ((search = FindFirstFileW(pattern, &find)) == INVALID_HANDLE_VALUE) return TRUE;
    do if (wcscmp(find.cFileName, L".") && wcscmp(find.cFileName, L"..")) empty = FALSE; while (FindNextFileW(search, &find));
    FindClose(search);
    return empty;
}

static BOOL make_admin_dir(const WCHAR *path)
{
    SECURITY_ATTRIBUTES sa = {sizeof(sa), NULL, FALSE};
    BOOL ok;

    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(LOG_SDDL, SDDL_REVISION_1, &sa.lpSecurityDescriptor, NULL)) return FALSE;
    ok = CreateDirectoryW(path, &sa);
    LocalFree(sa.lpSecurityDescriptor);
    return ok;
}

/* the mount point (junction) reparse data, as winnt.h does not declare it */
typedef struct
{
    DWORD ReparseTag;
    WORD  ReparseDataLength;
    WORD  Reserved;
    WORD  SubstituteNameOffset;
    WORD  SubstituteNameLength;
    WORD  PrintNameOffset;
    WORD  PrintNameLength;
    WCHAR PathBuffer[MAX_PATH * 2];
} MOUNT_POINT_BUFFER;

static BOOL make_junction(const WCHAR *link, const WCHAR *target)
{
    MOUNT_POINT_BUFFER buffer = {0};
    WCHAR substitute[MAX_PATH];
    WORD subLen, printLen;
    DWORD returned;
    HANDLE dir;
    BOOL ok;

    if (!CreateDirectoryW(link, NULL)) return FALSE;
    _snwprintf(substitute, MAX_PATH, L"\\??\\%s", target);
    substitute[MAX_PATH - 1] = 0;
    subLen = (WORD)(wcslen(substitute) * sizeof(WCHAR));
    printLen = (WORD)(wcslen(target) * sizeof(WCHAR));
    buffer.ReparseTag = IO_REPARSE_TAG_MOUNT_POINT;
    buffer.SubstituteNameOffset = 0;
    buffer.SubstituteNameLength = subLen;
    buffer.PrintNameOffset = subLen + sizeof(WCHAR);
    buffer.PrintNameLength = printLen;
    memcpy(buffer.PathBuffer, substitute, subLen);
    memcpy((BYTE *)buffer.PathBuffer + buffer.PrintNameOffset, target, printLen);
    buffer.ReparseDataLength = (WORD)(4 * sizeof(WORD) + subLen + sizeof(WCHAR) + printLen + sizeof(WCHAR));
    dir = CreateFileW(link, GENERIC_WRITE, 0, NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (dir == INVALID_HANDLE_VALUE) return FALSE;
    ok = DeviceIoControl(dir, FSCTL_SET_REPARSE_POINT, &buffer, buffer.ReparseDataLength + 8, NULL, 0, &returned, NULL);
    CloseHandle(dir);
    return ok;
}

static void clean(void)
{
    stop_service();
    unsquat(L"MACHINE\\" PLA_KEY, SE_REGISTRY_KEY);
    if (exists(L"C:\\PerfLogs") && !(GetFileAttributesW(L"C:\\PerfLogs") & FILE_ATTRIBUTE_REPARSE_POINT))
        unsquat(L"C:\\PerfLogs", SE_FILE_OBJECT);
    delete_store();
    remove_tree(L"C:\\PerfLogs");
    remove_tree(L"C:\\plasec-evil");
    remove_tree(L"C:\\plasec-target");
    DeleteFileW(L"C:\\plasec-name.csv");
}

int wmain(void)
{
    WCHAR fs[32] = L"";
    DWORD flags = 0, state, code, error;
    BOOL acls;
    char detail[600];

    Out = _wfopen(L"C:\\plasec.txt", L"w");
    enable_privilege(SE_RESTORE_NAME);
    enable_privilege(SE_TAKE_OWNERSHIP_NAME);
    enable_privilege(SE_BACKUP_NAME);
    GetVolumeInformationW(L"C:\\", NULL, 0, NULL, NULL, &flags, fs, ARRAYSIZE(fs));
    acls = (flags & FILE_PERSISTENT_ACLS) != 0;
    say("plasec: C: is %ls, %s\n", fs, acls ? "with ACLs" : "without ACLs");

    /* 1. a set store a standard user created first */
    clean();
    write_set(L"squat", L"C:\\plasec-evil", NULL, 1, 3);
    if (!squat(L"MACHINE\\" PLA_KEY, SE_REGISTRY_KEY)) skip("store-squat", "could not give the store key to Users");
    else
    {
        state = start_service(NULL);
        Sleep(4000);
        service_state(&code);
        sprintf(detail, "service %s (exit %lu), C:\\plasec-evil %s", state == SERVICE_RUNNING ? "ran" : "refused to start", code,
                exists(L"C:\\plasec-evil") ? "created" : "not created");
        result("store-squat", state != SERVICE_RUNNING && !exists(L"C:\\plasec-evil"), detail);
    }

    /* 2. the store the service creates itself */
    clean();
    state = start_service(NULL);
    result("store-created", state == SERVICE_RUNNING && admin_only(L"MACHINE\\" PLA_KEY, SE_REGISTRY_KEY, KEY_WRITE_RIGHTS),
           state == SERVICE_RUNNING ? "HKLM\\SOFTWARE\\Orosi\\PLA administrators-only" : "service did not start");
    stop_service();

    /* 3. a PerfLogs folder a standard user created first */
    if (!acls) skip("perflogs-squat", "the volume has no owners or ACLs");
    else
    {
        clean();
        CreateDirectoryW(L"C:\\PerfLogs", NULL);
        CreateDirectoryW(L"C:\\PerfLogs\\Admin", NULL);
        if (!squat(L"C:\\PerfLogs", SE_FILE_OBJECT)) skip("perflogs-squat", "could not give C:\\PerfLogs to Users");
        else
        {
            start_service(NULL);
            write_set(L"plasec", NULL, NULL, 1, 3);
            stop_service();
            start_service(L"plasec");
            Sleep(5000);
            error = set_error(L"plasec");
            sprintf(detail, "%ls, error %lu (%ls), C:\\PerfLogs\\Admin\\plasec %s", LastState, error, LastReason, exists(L"C:\\PerfLogs\\Admin\\plasec") ? "created" : "not created");
            result("perflogs-squat", error && error != MAXDWORD && !exists(L"C:\\PerfLogs\\Admin\\plasec"), detail);
        }
    }

    /* 4. a junction in the output path */
    if (!acls) skip("junction", "the volume has no reparse points");
    else
    {
        clean();
        make_admin_dir(L"C:\\PerfLogs");
        CreateDirectoryW(L"C:\\plasec-target", NULL);
        if (!make_junction(L"C:\\PerfLogs\\Admin", L"C:\\plasec-target")) skip("junction", "could not create the junction");
        else
        {
            start_service(NULL);
            write_set(L"plasec", NULL, NULL, 1, 3);
            stop_service();
            start_service(L"plasec");
            Sleep(5000);
            error = set_error(L"plasec");
            sprintf(detail, "%ls, error %lu (%ls), C:\\plasec-target %s", LastState, error, LastReason, empty_dir(L"C:\\plasec-target") ? "empty" : "written");
            result("junction", error && error != MAXDWORD && empty_dir(L"C:\\plasec-target"), detail);
        }
    }

    /* 5. a collector name that climbs out of the run folder */
    clean();
    start_service(NULL);
    write_set(L"plasec", NULL, L"..\\..\\..\\..\\plasec-name", 1, 3);
    stop_service();
    start_service(L"plasec");
    Sleep(4000);
    error = set_error(L"plasec");
    sprintf(detail, "%ls, error %lu (%ls), C:\\plasec-name.csv %s", LastState, error, LastReason, exists(L"C:\\plasec-name.csv") ? "created" : "not created");
    result("collector-name", error == ERROR_INVALID_NAME && !exists(L"C:\\plasec-name.csv"), detail);

    /* 6. the normal run: an administrator's set logs into an administrators-only PerfLogs */
    {
        WCHAR pattern[MAX_PATH], log[MAX_PATH];
        WIN32_FIND_DATAW find;
        HANDLE search;
        DWORD lines = 0;
        FILE *f;
        char line[4096];

        clean();
        start_service(NULL);
        write_set(L"plasec", NULL, NULL, 1, 4);
        stop_service();
        start_service(L"plasec");
        Sleep(8000);
        stop_service();
        log[0] = 0;
        wcscpy(pattern, L"C:\\PerfLogs\\Admin\\plasec\\*");
        if ((search = FindFirstFileW(pattern, &find)) != INVALID_HANDLE_VALUE)
        {
            do if ((find.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && find.cFileName[0] != L'.')
                _snwprintf(log, MAX_PATH, L"C:\\PerfLogs\\Admin\\plasec\\%s\\DataCollector01.csv", find.cFileName);
            while (FindNextFileW(search, &find));
            FindClose(search);
        }
        log[MAX_PATH - 1] = 0;
        if (log[0] && (f = _wfopen(log, L"r")))
        {
            while (fgets(line, sizeof(line), f)) lines++;
            fclose(f);
        }
        error = set_error(L"plasec");
        sprintf(detail, "%ls, error %lu (%ls), %lu log lines in %ls, C:\\PerfLogs %s", LastState, error, LastReason, lines, log[0] ? log : L"(no run folder)",
                !acls ? "(no ACLs on this volume)" : admin_only(L"C:\\PerfLogs", SE_FILE_OBJECT, DIR_WRITE) ? "administrators-only" : "writable by others");
        result("normal-run", lines >= 3 && (!acls || admin_only(L"C:\\PerfLogs", SE_FILE_OBJECT, DIR_WRITE)), detail);
    }

    if (!Failed) clean();                  /* a failure keeps its objects for inspection */
    say("plasec: %d passed, %d failed, %d skipped\n", Passed, Failed, Skipped);
    if (Out) fclose(Out);
    return Failed;
}
