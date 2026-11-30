/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     UAC policy values under Policies\System (DESIGN.md lane L7, matrix table G)
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 *
 * Checks that the Policies\System values of matrix table G exist with the defaults
 * Windows 11 10.0.26100.1742 ships (measured with reg query on the reference VM).
 * EnableLUA's value is pinned by lane L9; only its presence is checked here.
 * FilterAdministratorToken is absent on Windows 11 by default; absent or 0 passes.
 */

#include "precomp.h"

#define UAC_POLICY_KEY L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Policies\\System"

static void CheckDefault(PCWSTR Name, DWORD Expected)
{
    DWORD Value = 0xFFFFFFFF;
    DWORD Size = sizeof(Value);
    LONG Error;

    Error = RegGetValueW(HKEY_LOCAL_MACHINE, UAC_POLICY_KEY, Name, RRF_RT_REG_DWORD, NULL, &Value, &Size);
    ok(Error == ERROR_SUCCESS, "%S: RegGetValueW failed %ld\n", Name, Error);
    if (Error == ERROR_SUCCESS)
        ok(Value == Expected, "%S: expected %lu, got %lu\n", Name, Expected, Value);
}

START_TEST(UacPolicy)
{
    static const struct
    {
        PCWSTR Name;
        DWORD Default;
    } Values[] =
    {
        { L"ConsentPromptBehaviorAdmin", 5 },
        { L"ConsentPromptBehaviorUser", 3 },
        { L"PromptOnSecureDesktop", 1 },
        { L"EnableInstallerDetection", 1 },
        { L"EnableVirtualization", 1 },
        { L"ValidateAdminCodeSignatures", 0 },
        { L"EnableSecureUIAPaths", 1 },
        { L"EnableUIADesktopToggle", 0 },
    };
    DWORD Value;
    DWORD Size;
    LONG Error;
    ULONG i;

    for (i = 0; i < _countof(Values); i++)
        CheckDefault(Values[i].Name, Values[i].Default);

    Value = 0xFFFFFFFF;
    Size = sizeof(Value);
    Error = RegGetValueW(HKEY_LOCAL_MACHINE, UAC_POLICY_KEY, L"EnableLUA", RRF_RT_REG_DWORD, NULL, &Value, &Size);
    ok(Error == ERROR_SUCCESS, "EnableLUA: RegGetValueW failed %ld\n", Error);

    Value = 0xFFFFFFFF;
    Size = sizeof(Value);
    Error = RegGetValueW(HKEY_LOCAL_MACHINE, UAC_POLICY_KEY, L"FilterAdministratorToken", RRF_RT_REG_DWORD, NULL,
                         &Value, &Size);
    ok(Error == ERROR_SUCCESS || Error == ERROR_FILE_NOT_FOUND,
       "FilterAdministratorToken: RegGetValueW failed %ld\n", Error);
    if (Error == ERROR_SUCCESS)
        ok(Value == 0, "FilterAdministratorToken: expected 0, got %lu\n", Value);
}
