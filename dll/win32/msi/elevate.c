/*
 * PROJECT:     Orosi Windows Installer
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Elevates the execute sequence of a per-machine install, as Windows does
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */


#include <stdarg.h>

#define COBJMACROS

#include "windef.h"
#include "winbase.h"
#include "winerror.h"
#include "winreg.h"
#include "winuser.h"
#include "objbase.h"
#include "shellapi.h"
#include "wine/debug.h"
#include "msi.h"
#include "msidefs.h"
#include "msipriv.h"
#include "resource.h"

WINE_DEFAULT_DEBUG_CHANNEL(msi);

static BOOL process_needs_elevation(void)
{
    SID_IDENTIFIER_AUTHORITY nt = { SECURITY_NT_AUTHORITY };
    TOKEN_ELEVATION_TYPE type = TokenElevationTypeDefault;
    PSID admins = NULL;
    HANDLE token;
    DWORD size;
    BOOL member = FALSE;

    HKEY key;
    DWORD lua = 1, lua_size = sizeof(lua);

    /* without UAC, "run as" keeps the user's token */
    if (!RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"Software\\Microsoft\\Windows\\CurrentVersion\\Policies\\System",
                       0, KEY_QUERY_VALUE, &key))
    {
        if (RegQueryValueExW(key, L"EnableLUA", NULL, NULL, (BYTE *)&lua, &lua_size))
            lua = 1;
        RegCloseKey(key);
        if (!lua)
            return FALSE;
    }
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
        return FALSE;
    if (!GetTokenInformation(token, TokenElevationType, &type, sizeof(type), &size))
        type = TokenElevationTypeDefault;
    CloseHandle(token);
    if (type == TokenElevationTypeLimited)
        return TRUE;
    if (type == TokenElevationTypeFull)
        return FALSE;
    if (AllocateAndInitializeSid(&nt, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS,
                                 0, 0, 0, 0, 0, 0, &admins))
    {
        if (!CheckTokenMembership(NULL, admins, &member))
            member = FALSE;
        FreeSid(admins);
    }
    return !member;
}

BOOL msi_execute_needs_elevation(MSIPACKAGE *package)
{
    if ((package->ui_level & INSTALLUILEVEL_MASK) == INSTALLUILEVEL_NONE)
        return FALSE;
    if (!msi_get_property_int(package->db, L"ALLUSERS", 0))
        return FALSE;
    return process_needs_elevation();
}

struct command
{
    WCHAR *text;
    SIZE_T len;
    SIZE_T size;
    BOOL failed;
};

static void command_append(struct command *cmd, const WCHAR *str)
{
    SIZE_T add = lstrlenW(str);
    WCHAR *grown;

    if (cmd->failed)
        return;
    if (cmd->len + add + 1 > cmd->size)
    {
        SIZE_T size = max(cmd->size * 2, cmd->len + add + 256);
        if (!(grown = realloc(cmd->text, size * sizeof(WCHAR))))
        {
            cmd->failed = TRUE;
            return;
        }
        cmd->text = grown;
        cmd->size = size;
    }
    memcpy(cmd->text + cmd->len, str, (add + 1) * sizeof(WCHAR));
    cmd->len += add;
}

static BOOL property_is_passed(const WCHAR *name)
{
    static const WCHAR *const skipped[] =
    {
        L"ACTION", L"EXECUTEACTION", L"ADDLOCAL", L"ADDSOURCE", L"ADDDEFAULT", L"ADVERTISE",
        L"REMOVE", L"REINSTALL", L"REINSTALLMODE", L"COMPADDLOCAL", L"COMPADDSOURCE",
        L"COMPADDDEFAULT", L"FILEADDLOCAL", L"FILEADDSOURCE", L"FILEADDDEFAULT", L"PATCH",
        L"SOURCEDIR", L"ORIGINALDATABASE",
    };
    const WCHAR *p;
    UINT i;

    if (!name[0])
        return FALSE;
    for (p = name; *p; p++)
    {
        if (!((*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || *p == '_'))
            return FALSE;
    }
    for (i = 0; i < ARRAY_SIZE(skipped); i++)
    {
        if (!wcscmp(name, skipped[i]))
            return FALSE;
    }
    return TRUE;
}

struct property_walk
{
    MSIPACKAGE *package;
    struct command *cmd;
};

/* the elevated run reads the package's own defaults itself */
static UINT append_property(MSIRECORD *record, void *param)
{
    struct property_walk *walk = param;
    struct command *cmd = walk->cmd;
    const WCHAR *name = MSI_RecordGetString(record, 1);
    const WCHAR *value = MSI_RecordGetString(record, 2);
    MSIRECORD *row;
    BOOL same = FALSE;

    if (!name || !value || !property_is_passed(name) || wcschr(value, '"'))
        return ERROR_SUCCESS;
    row = MSI_QueryGetRecord(walk->package->db, L"SELECT `Value` FROM `Property` WHERE `Property` = '%s'", name);
    if (row)
    {
        const WCHAR *stored = MSI_RecordGetString(row, 1);
        same = stored && !wcscmp(stored, value);
        msiobj_release(&row->hdr);
    }
    if (same)
        return ERROR_SUCCESS;
    command_append(cmd, L" ");
    command_append(cmd, name);
    command_append(cmd, L"=\"");
    command_append(cmd, value);
    command_append(cmd, L"\"");
    return ERROR_SUCCESS;
}

static void append_feature_list(struct command *cmd, MSIPACKAGE *package, const WCHAR *property,
                                INSTALLSTATE state)
{
    MSIFEATURE *feature;
    BOOL first = TRUE;

    LIST_FOR_EACH_ENTRY(feature, &package->features, MSIFEATURE, entry)
    {
        BOOL installed = feature->Installed == INSTALLSTATE_LOCAL || feature->Installed == INSTALLSTATE_SOURCE ||
                         feature->Installed == INSTALLSTATE_ADVERTISED;

        if (feature->Action != state || (state == INSTALLSTATE_ABSENT && !installed))
            continue;
        if (wcschr(feature->Feature, '"') || wcschr(feature->Feature, ','))
            continue;
        command_append(cmd, first ? L" " : L",");
        if (first)
        {
            command_append(cmd, property);
            command_append(cmd, L"=\"");
        }
        command_append(cmd, feature->Feature);
        first = FALSE;
    }
    if (!first)
        command_append(cmd, L"\"");
}

static void log_lua(MSIPACKAGE *package, const WCHAR *text, DWORD value)
{
    WCHAR line[128];
    MSIRECORD *record;

    swprintf(line, ARRAY_SIZE(line), L"MSI_LUA: %s %lu", text, value);
    if (!(record = MSI_CreateRecord(0)))
        return;
    MSI_RecordSetStringW(record, 0, line);
    MSI_ProcessMessage(package, INSTALLMESSAGE_INFO, record);
    msiobj_release(&record->hdr);
}

static DWORD wait_painting(HANDLE process)
{
    MSG msg;

    for (;;)
    {
        DWORD r = MsgWaitForMultipleObjects(1, &process, FALSE, INFINITE, QS_PAINT);
        if (r != WAIT_OBJECT_0 + 1)
            return r;
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE | PM_QS_PAINT))
            DispatchMessageW(&msg);
    }
}

struct elevate_call
{
    SHELLEXECUTEINFOW *info;
    DWORD error;
};

static DWORD WINAPI elevate_thread(void *param)
{
    struct elevate_call *call = param;
    HRESULT hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);

    call->error = ShellExecuteExW(call->info) ? ERROR_SUCCESS : GetLastError();
    if (SUCCEEDED(hr))
        CoUninitialize();
    return 0;
}

static DWORD elevate_painting(SHELLEXECUTEINFOW *info)
{
    struct elevate_call call = { info, ERROR_INSTALL_FAILURE };
    HANDLE thread = CreateThread(NULL, 0, elevate_thread, &call, 0, NULL);

    if (!thread)
        return ShellExecuteExW(info) ? ERROR_SUCCESS : GetLastError();
    if (wait_painting(thread) != WAIT_OBJECT_0)
        WaitForSingleObject(thread, INFINITE);
    CloseHandle(thread);
    return call.error;
}

static void report_no_space(MSIPACKAGE *package)
{
    WCHAR text[512];
    MSIRECORD *record;

    if (!LoadStringW(msi_hInstance, IDS_LUA_NO_SPACE, text, ARRAY_SIZE(text)) || !(record = MSI_CreateRecord(0)))
        return;
    MSI_RecordSetStringW(record, 0, text);
    MSI_ProcessMessage(package, INSTALLMESSAGE_ERROR | MB_OK | MB_ICONERROR, record);
    msiobj_release(&record->hdr);
}

BOOL msi_lua_origin(const WCHAR *package, WCHAR *origin)
{
    WCHAR root[MAX_PATH], full[MAX_PATH], file[MAX_PATH], *slash;
    UINT len = GetSystemWindowsDirectoryW(root, ARRAY_SIZE(root));
    DWORD read = 0, flen;
    HANDLE handle;

    if (!len || len + 16 >= ARRAY_SIZE(root))
        return FALSE;
    lstrcatW(root, L"\\Installer\\$Lua\\");
    flen = GetFullPathNameW(package, ARRAY_SIZE(full), full, NULL);
    if (!flen || flen >= ARRAY_SIZE(full) || wcsnicmp(full, root, lstrlenW(root)) ||
        full[lstrlenW(root)] != '{' || !(slash = wcsrchr(full, '\\')) || wcschr(full + lstrlenW(root), '\\') != slash)
        return FALSE;
    *slash = 0;
    if (swprintf(file, ARRAY_SIZE(file), L"%s\\origin.txt", full) < 0)
        return FALSE;
    handle = CreateFileW(file, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (handle == INVALID_HANDLE_VALUE)
        return FALSE;
    if (!ReadFile(handle, origin, (MAX_PATH - 1) * sizeof(WCHAR), &read, NULL))
        read = 0;
    CloseHandle(handle);
    origin[read / sizeof(WCHAR)] = 0;
    if (read < 4 * sizeof(WCHAR) || origin[1] != ':' || origin[2] != '\\' || wcschr(origin, '"'))
        return FALSE;
    TRACE("staged package %s comes from %s\n", debugstr_w(package), debugstr_w(origin));
    return TRUE;
}

UINT msi_execute_elevated(MSIPACKAGE *package)
{
    SHELLEXECUTEINFOW info = { sizeof(info) };
    struct command cmd = { NULL, 0, 0, FALSE }, props = { NULL, 0, 0, FALSE };
    struct property_walk walk = { package, &props };
    WCHAR exe[MAX_PATH], tmpdir[MAX_PATH], file[MAX_PATH], *database;
    HANDLE handle;
    DWORD written;
    MSIQUERY *view;
    DWORD code = ERROR_INSTALL_FAILURE;
    UINT len;

    database = msi_dup_property(package->db, L"OriginalDatabase");
    if (!database || wcschr(database, '"'))
    {
        free(database);
        log_lua(package, L"No package path to elevate", 0);
        return ERROR_INSTALL_FAILURE;
    }
    len = GetSystemDirectoryW(exe, ARRAY_SIZE(exe));
    if (!len || len >= ARRAY_SIZE(exe) - 13)
    {
        free(database);
        return ERROR_INSTALL_FAILURE;
    }
    lstrcatW(exe, L"\\msiexec.exe");

    /* AppInfo reads a package only from this fixed prefix */
    command_append(&cmd, L"/LuaExecute /i \"");
    command_append(&cmd, database);
    command_append(&cmd, L"\" /qn");
    free(database);
    if (!MSI_OpenQuery(package->db, &view, L"SELECT * FROM `_Property`"))
    {
        MSI_IterateRecords(view, NULL, append_property, &walk);
        msiobj_release(&view->hdr);
    }
    append_feature_list(&props, package, L"ADDLOCAL", INSTALLSTATE_LOCAL);
    append_feature_list(&props, package, L"ADDSOURCE", INSTALLSTATE_SOURCE);
    append_feature_list(&props, package, L"ADVERTISE", INSTALLSTATE_ADVERTISED);
    append_feature_list(&props, package, L"REMOVE", INSTALLSTATE_ABSENT);
    command_append(&props, L"");

    file[0] = 0;
    if (!props.failed && GetTempPathW(ARRAY_SIZE(tmpdir), tmpdir) && GetTempFileNameW(tmpdir, L"msl", 0, file))
    {
        handle = CreateFileW(file, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_TEMPORARY, NULL);
        if (handle == INVALID_HANDLE_VALUE ||
            !WriteFile(handle, props.text, (DWORD)(props.len * sizeof(WCHAR)), &written, NULL))
            file[0] = 0;
        if (handle != INVALID_HANDLE_VALUE)
            CloseHandle(handle);
    }
    free(props.text);
    if (!file[0] || wcschr(file, '"'))
    {
        if (file[0])
            DeleteFileW(file);
        free(cmd.text);
        log_lua(package, L"The settled state could not be written", GetLastError());
        return ERROR_INSTALL_FAILURE;
    }
    command_append(&cmd, L" MSILUAFILE=\"");
    command_append(&cmd, file);
    command_append(&cmd, L"\"");
    log_lua(package, L"Elevating the execute sequence, state length", (DWORD)props.len);
    if (cmd.failed)
    {
        DeleteFileW(file);
        free(cmd.text);
        return ERROR_INSTALL_FAILURE;
    }

    TRACE("elevating the execute sequence: %s %s\n", debugstr_w(exe), debugstr_w(cmd.text));
    info.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
    info.lpVerb = L"runas";
    info.lpFile = exe;
    info.lpParameters = cmd.text;
    info.nShow = SW_SHOWNORMAL;
    if ((code = elevate_painting(&info)) != ERROR_SUCCESS)
    {
        DWORD error = code;
        free(cmd.text);
        DeleteFileW(file);
        WARN("elevation failed: %lu\n", error);
        log_lua(package, L"Elevation failed with error", error);
        if (error == ERROR_DISK_FULL)
            report_no_space(package);
        return error == ERROR_CANCELLED ? ERROR_INSTALL_USEREXIT : ERROR_INSTALL_FAILURE;
    }
    free(cmd.text);
    if (!info.hProcess)
    {
        DeleteFileW(file);
        return ERROR_INSTALL_FAILURE;
    }
    wait_painting(info.hProcess);
    DeleteFileW(file);
    if (!GetExitCodeProcess(info.hProcess, &code))
        code = ERROR_INSTALL_FAILURE;
    CloseHandle(info.hProcess);
    TRACE("the elevated execute sequence ended with %lu\n", code);
    log_lua(package, L"The elevated execute sequence ended with", code);

    switch (code)
    {
        case ERROR_SUCCESS:
        case ERROR_SUCCESS_REBOOT_REQUIRED:
        case ERROR_SUCCESS_REBOOT_INITIATED:
            return ERROR_SUCCESS;
        case ERROR_INSTALL_USEREXIT:
            return ERROR_INSTALL_USEREXIT;
        default:
            return ERROR_INSTALL_FAILURE;
    }
}
