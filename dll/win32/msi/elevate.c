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
#include "shellapi.h"
#include "wine/debug.h"
#include "msi.h"
#include "msidefs.h"
#include "msipriv.h"
#include "resource.h"

WINE_DEFAULT_DEBUG_CHANNEL(msi);

static BOOL uac_is_on(void)
{
    HKEY key;
    DWORD lua = 1, size = sizeof(lua);

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"Software\\Microsoft\\Windows\\CurrentVersion\\Policies\\System",
                      0, KEY_QUERY_VALUE, &key))
        return TRUE;
    if (RegQueryValueExW(key, L"EnableLUA", NULL, NULL, (BYTE *)&lua, &size))
        lua = 1;
    RegCloseKey(key);
    return lua != 0;
}

static BOOL process_is_administrator(void)
{
    SID_IDENTIFIER_AUTHORITY nt = { SECURITY_NT_AUTHORITY };
    TOKEN_ELEVATION_TYPE type = TokenElevationTypeDefault;
    PSID admins = NULL;
    HANDLE token;
    DWORD size;
    BOOL member = FALSE;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
        return TRUE;
    if (!GetTokenInformation(token, TokenElevationType, &type, sizeof(type), &size))
        type = TokenElevationTypeDefault;
    CloseHandle(token);
    if (type == TokenElevationTypeLimited)
        return FALSE;
    if (AllocateAndInitializeSid(&nt, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS,
                                 0, 0, 0, 0, 0, 0, &admins))
    {
        if (!CheckTokenMembership(NULL, admins, &member))
            member = FALSE;
        FreeSid(admins);
    }
    return member;
}

BOOL msi_execute_needs_elevation(MSIPACKAGE *package)
{
    if ((package->ui_level & INSTALLUILEVEL_MASK) == INSTALLUILEVEL_NONE)
        return FALSE;
    if (!msi_get_property_int(package->db, L"ALLUSERS", 0))
        return FALSE;
    /* without UAC, "run as" keeps the user's token */
    return uac_is_on() && !process_is_administrator();
}

UINT msi_check_machine_rights(MSIPACKAGE *package, int error)
{
    MSIRECORD *record;

    if (package->Context != MSIINSTALLCONTEXT_MACHINE || process_is_administrator())
        return ERROR_SUCCESS;
    if ((record = MSI_CreateRecord(1)))
    {
        MSI_RecordSetInteger(record, 1, error);
        MSI_ProcessMessage(package, INSTALLMESSAGE_ERROR | MB_OK, record);
        msiobj_release(&record->hdr);
    }
    return ERROR_INSTALL_FAILURE;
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

static BOOL property_is_passed(const WCHAR *name, BOOL costed)
{
    static const WCHAR *const skipped[] =
    {
        L"ACTION", L"EXECUTEACTION", L"PATCH", L"SOURCEDIR", L"ORIGINALDATABASE",
    };
    static const WCHAR *const settled[] =
    {
        L"ADDLOCAL", L"ADDSOURCE", L"ADDDEFAULT", L"ADVERTISE", L"REMOVE", L"COMPADDLOCAL",
        L"COMPADDSOURCE", L"COMPADDDEFAULT", L"FILEADDLOCAL", L"FILEADDSOURCE", L"FILEADDDEFAULT",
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
    for (i = 0; costed && i < ARRAY_SIZE(settled); i++)
    {
        if (!wcscmp(name, settled[i]))
            return FALSE;
    }
    return TRUE;
}

struct property_walk
{
    MSIPACKAGE *package;
    struct command *cmd;
    BOOL costed;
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

    if (!name || !value || !property_is_passed(name, walk->costed) || wcschr(value, '"'))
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

        if (feature->ActionRequest != state || (state == INSTALLSTATE_ABSENT && !installed))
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

UINT msi_execute_elevated(MSIPACKAGE *package)
{
    SHELLEXECUTEINFOW info = { sizeof(info) };
    struct command cmd = { NULL, 0, 0, FALSE }, props = { NULL, 0, 0, FALSE };
    struct property_walk walk = { package, &props, FALSE };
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
    walk.costed = msi_get_property_int(package->db, L"CostingComplete", 0) == 1;
    if (!MSI_OpenQuery(package->db, &view, L"SELECT * FROM `_Property`"))
    {
        MSI_IterateRecords(view, NULL, append_property, &walk);
        msiobj_release(&view->hdr);
    }
    if (walk.costed)
    {
        append_feature_list(&props, package, L"ADDLOCAL", INSTALLSTATE_LOCAL);
        append_feature_list(&props, package, L"ADDSOURCE", INSTALLSTATE_SOURCE);
        append_feature_list(&props, package, L"ADVERTISE", INSTALLSTATE_ADVERTISED);
        append_feature_list(&props, package, L"REMOVE", INSTALLSTATE_ABSENT);
    }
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
    if (!ShellExecuteExW(&info))
    {
        DWORD error = GetLastError();
        free(cmd.text);
        DeleteFileW(file);
        WARN("elevation failed: %lu\n", error);
        log_lua(package, L"Elevation failed with error", error);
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
