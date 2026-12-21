/*
 * PROJECT:     Orosi Windows Installer
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Elevates the execute sequence of a per-machine install, as Windows does
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

/*
 * On Windows the wizard (the UI sequence) runs with the user's own token. When the user clicks
 * Install, the Windows Installer service asks for elevation and runs the execute sequence with
 * the machine's rights, while the wizard waits and then shows how it ended. Orosi has no
 * installer service doing the execute sequence for a client, so the client hands it to an
 * elevated msiexec instead: the same package, the properties and feature states the wizard
 * settled on, and a basic progress UI. The /LuaExecute marker makes AppInfo name the package
 * and its signer in the prompt, as Windows does here; a user's own "run as administrator" on
 * msiexec keeps msiexec as the prompt's subject.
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
#include "msipriv.h"

WINE_DEFAULT_DEBUG_CHANNEL(msi);

/* The calling process cannot write the machine's installer state: a split administrator's
 * filtered token, or a standard user (who is asked for an administrator's credentials) */
static BOOL process_needs_elevation(void)
{
    SID_IDENTIFIER_AUTHORITY nt = { SECURITY_NT_AUTHORITY };
    TOKEN_ELEVATION_TYPE type = TokenElevationTypeDefault;
    PSID admins = NULL;
    HANDLE token;
    DWORD size;
    BOOL member = FALSE;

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
    /* A silent install cannot ask: as on Windows it runs with the user's rights */
    if ((package->ui_level & INSTALLUILEVEL_MASK) == INSTALLUILEVEL_NONE)
        return FALSE;
    /* A per-user install needs no administrator */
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

/* The properties the elevated run computes or receives from the feature states */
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
    /* public properties only: upper-case letters, digits and underscores */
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

static UINT append_property(MSIRECORD *record, void *param)
{
    struct command *cmd = param;
    const WCHAR *name = MSI_RecordGetString(record, 1);
    const WCHAR *value = MSI_RecordGetString(record, 2);

    /* msiexec cannot carry a quote inside a quoted value */
    if (!name || !value || !property_is_passed(name) || wcschr(value, '"'))
        return ERROR_SUCCESS;
    command_append(cmd, L" ");
    command_append(cmd, name);
    command_append(cmd, L"=\"");
    command_append(cmd, value);
    command_append(cmd, L"\"");
    return ERROR_SUCCESS;
}

static void append_feature_list(struct command *cmd, MSIPACKAGE *package, const WCHAR *property,
                                INSTALLSTATE state, BOOL only_installed)
{
    MSIFEATURE *feature;
    BOOL first = TRUE;

    LIST_FOR_EACH_ENTRY(feature, &package->features, MSIFEATURE, entry)
    {
        if (feature->Action != state)
            continue;
        if (only_installed && feature->Installed != INSTALLSTATE_LOCAL &&
            feature->Installed != INSTALLSTATE_SOURCE && feature->Installed != INSTALLSTATE_ADVERTISED)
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

/* Keep the waiting wizard painted, without running its handlers */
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
    struct command cmd = { NULL, 0, 0, FALSE };
    WCHAR exe[MAX_PATH], *database;
    MSIQUERY *view;
    DWORD code = ERROR_INSTALL_FAILURE;
    UINT len;

    database = msi_dup_property(package->db, L"OriginalDatabase");
    if (!database || wcschr(database, '"'))
    {
        free(database);
        return ERROR_INSTALL_FAILURE;
    }
    len = GetSystemDirectoryW(exe, ARRAY_SIZE(exe));
    if (!len || len >= ARRAY_SIZE(exe) - 13)
    {
        free(database);
        return ERROR_INSTALL_FAILURE;
    }
    lstrcatW(exe, L"\\msiexec.exe");

    /* the marker and the package lead the command line in this fixed form, which is the only
     * form AppInfo reads a package from */
    command_append(&cmd, L"/LuaExecute /i \"");
    command_append(&cmd, database);
    command_append(&cmd, L"\" /qb-");
    free(database);
    if (!MSI_OpenQuery(package->db, &view, L"SELECT * FROM `_Property`"))
    {
        MSI_IterateRecords(view, NULL, append_property, &cmd);
        msiobj_release(&view->hdr);
    }
    append_feature_list(&cmd, package, L"ADDLOCAL", INSTALLSTATE_LOCAL, FALSE);
    append_feature_list(&cmd, package, L"ADDSOURCE", INSTALLSTATE_SOURCE, FALSE);
    append_feature_list(&cmd, package, L"ADVERTISE", INSTALLSTATE_ADVERTISED, FALSE);
    append_feature_list(&cmd, package, L"REMOVE", INSTALLSTATE_ABSENT, TRUE);
    if (cmd.failed || cmd.len >= 32000)
    {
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
        WARN("elevation failed: %lu\n", error);
        return error == ERROR_CANCELLED ? ERROR_INSTALL_USEREXIT : ERROR_INSTALL_FAILURE;
    }
    free(cmd.text);
    if (!info.hProcess)
        return ERROR_INSTALL_FAILURE;
    wait_painting(info.hProcess);
    if (!GetExitCodeProcess(info.hProcess, &code))
        code = ERROR_INSTALL_FAILURE;
    CloseHandle(info.hProcess);
    TRACE("the elevated execute sequence ended with %lu\n", code);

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
