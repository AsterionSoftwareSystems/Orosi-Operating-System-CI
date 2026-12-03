/*
 * PROJECT:     Orosi reg
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     REG FLAGS: the UAC registry virtualization flags of a key under HKLM\Software
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "reg.h"
#include <winternl.h>

/* What winternl.h leaves out of the key flags interface */
#ifndef NT_SUCCESS
#define NT_SUCCESS(Status) ((NTSTATUS)(Status) >= 0)
#endif
#define REG_KEY_DONT_VIRTUALIZE     0x0002
#define REG_KEY_DONT_SILENT_FAIL    0x0004
#define REG_KEY_RECURSE_FLAG        0x0008
#define REG_FLAG_LINK               0x0002
/* KEY_INFORMATION_CLASS and KEY_SET_INFORMATION_CLASS values (Vista and later) */
#define KEY_FLAGS_CLASS             5
#define KEY_CONTROL_FLAGS_CLASS     2

typedef struct _KEY_FLAGS_INFORMATION
{
    ULONG Wow64Flags;
    ULONG KeyFlags;
    ULONG ControlFlags;
} KEY_FLAGS_INFORMATION;

typedef struct _KEY_CONTROL_FLAGS_INFORMATION
{
    ULONG ControlFlags;
} KEY_CONTROL_FLAGS_INFORMATION;

static const struct
{
    const WCHAR *name;
    ULONG flag;
} flag_names[] =
{
    { L"DONT_VIRTUALIZE",  REG_KEY_DONT_VIRTUALIZE },
    { L"DONT_SILENT_FAIL", REG_KEY_DONT_SILENT_FAIL },
    { L"RECURSE_FLAG",     REG_KEY_RECURSE_FLAG },
};

/* REG FLAGS answers with the Win32 error of a failure as its exit code (measured on Win11) */
static int flags_error(LONG rc)
{
    if (rc == ERROR_FILE_NOT_FOUND)
        output_message(STRING_KEY_NONEXIST);
    else if (rc == ERROR_ACCESS_DENIED)
        output_message(STRING_ACCESS_DENIED);
    else
        output_message(STRING_INVALID_KEY);
    return rc;
}

static LONG set_flags(HKEY key, ULONG flags, BOOL recurse)
{
    KEY_CONTROL_FLAGS_INFORMATION info;
    KEY_FLAGS_INFORMATION key_info;
    WCHAR name[MAX_PATH];
    DWORD index, len;
    ULONG length;
    NTSTATUS status;
    HKEY subkey;
    LONG rc;

    info.ControlFlags = flags;
    status = NtSetInformationKey(key, KEY_CONTROL_FLAGS_CLASS, &info, sizeof(info));
    if (!NT_SUCCESS(status))
        return RtlNtStatusToDosError(status);
    if (!recurse)
        return ERROR_SUCCESS;

    for (index = 0;; index++)
    {
        len = ARRAY_SIZE(name);
        rc = RegEnumKeyExW(key, index, name, &len, NULL, NULL, NULL, NULL);
        if (rc == ERROR_NO_MORE_ITEMS)
            return ERROR_SUCCESS;
        if (rc)
            return rc;
        /* A symbolic link is not followed: it may lead out of HKLM\Software or back up the tree */
        rc = RegOpenKeyExW(key, name, REG_OPTION_OPEN_LINK, KEY_QUERY_VALUE | KEY_SET_VALUE | KEY_ENUMERATE_SUB_KEYS,
                           &subkey);
        if (rc)
            return rc;
        status = NtQueryKey(subkey, (KEY_INFORMATION_CLASS)KEY_FLAGS_CLASS, &key_info, sizeof(key_info), &length);
        if (!NT_SUCCESS(status))
        {
            RegCloseKey(subkey);
            return RtlNtStatusToDosError(status);
        }
        if (key_info.KeyFlags & REG_FLAG_LINK)
        {
            RegCloseKey(subkey);
            continue;
        }
        rc = set_flags(subkey, flags, TRUE);
        RegCloseKey(subkey);
        if (rc)
            return rc;
    }
}

int reg_flags(int argc, WCHAR *argvW[])
{
    KEY_FLAGS_INFORMATION info;
    BOOL set, recurse = FALSE;
    WCHAR *path, *long_key;
    ULONG flags = 0, length, i;
    REGSAM sam = 0;
    NTSTATUS status;
    HKEY root, key;
    int arg;
    LONG rc;

    if (argc < 4)
        goto invalid;
    if (!parse_registry_key(argvW[2], &root, &path))
        return 1;
    /* Only keys of HKLM\Software carry these flags */
    if (root != HKEY_LOCAL_MACHINE || !path || _wcsnicmp(path, L"Software", 8) || (path[8] && path[8] != '\\'))
    {
        output_message(STRING_FLAGS_NOT_SOFTWARE);
        return 1;
    }

    if (!lstrcmpiW(argvW[3], L"QUERY"))
        set = FALSE;
    else if (!lstrcmpiW(argvW[3], L"SET"))
        set = TRUE;
    else
        goto invalid;

    for (arg = 4; arg < argc; arg++)
    {
        const WCHAR *str = argvW[arg];

        if (str[0] == '/' || str[0] == '-')
        {
            str++;
            if (!lstrcmpiW(str, L"reg:32") && !(sam & KEY_WOW64_32KEY))
                sam |= KEY_WOW64_32KEY;
            else if (!lstrcmpiW(str, L"reg:64") && !(sam & KEY_WOW64_64KEY))
                sam |= KEY_WOW64_64KEY;
            else if (set && !lstrcmpiW(str, L"s") && !recurse)
                recurse = TRUE;
            else
                goto invalid;
            continue;
        }
        if (!set)
            goto invalid;
        for (i = 0; i < ARRAY_SIZE(flag_names); i++)
        {
            if (!lstrcmpiW(str, flag_names[i].name))
                break;
        }
        if (i == ARRAY_SIZE(flag_names) || (flags & flag_names[i].flag))
            goto invalid;
        flags |= flag_names[i].flag;
    }
    if (sam == (KEY_WOW64_32KEY | KEY_WOW64_64KEY))
        goto invalid;

    rc = RegOpenKeyExW(root, path, 0, (set ? KEY_SET_VALUE | KEY_ENUMERATE_SUB_KEYS : KEY_QUERY_VALUE) | sam, &key);
    if (rc)
        return flags_error(rc);

    if (set)
    {
        /* The flags named are set, the others cleared */
        rc = set_flags(key, flags, recurse);
        RegCloseKey(key);
        if (rc)
            return flags_error(rc);
        output_message(STRING_SUCCESS);
        return 0;
    }

    status = NtQueryKey(key, (KEY_INFORMATION_CLASS)KEY_FLAGS_CLASS, &info, sizeof(info), &length);
    RegCloseKey(key);
    if (!NT_SUCCESS(status))
        return flags_error(RtlNtStatusToDosError(status));

    long_key = get_long_key(root, path);
    output_string(L"\n%1\n", long_key);
    free(long_key);
    for (i = 0; i < ARRAY_SIZE(flag_names); i++)
    {
        output_string(L"\tREG_KEY_%1: %2\n", flag_names[i].name,
                      (info.ControlFlags & flag_names[i].flag) ? L"SET" : L"CLEAR");
    }
    output_string(L"\n");
    output_message(STRING_SUCCESS);
    return 0;

invalid:
    output_message(STRING_INVALID_SYNTAX);
    output_message(STRING_FUNC_HELP, wcsupr(argvW[1]));
    return 1;
}
