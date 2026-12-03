/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     UAC registry virtualization (T14 registry rows)
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "precomp.h"
#include <ndk/cmfuncs.h>
#include <ndk/obfuncs.h>

#define VIRT_NEW_KEY    L"SOFTWARE\\LntVirtualizationTest"
#define VIRT_STORE_KEY  L"Software\\Classes\\VirtualStore\\MACHINE\\SOFTWARE\\LntVirtualizationTest"
#define VIRT_OLD_KEY    L"SOFTWARE\\Microsoft"
#define VIRT_OLD_STORE  L"Software\\Classes\\VirtualStore\\MACHINE\\SOFTWARE\\Microsoft"
#define VIRT_VALUE      L"LntVirtualized"

static
DWORD
GetTokenDword(HANDLE Token, TOKEN_INFORMATION_CLASS Class)
{
    DWORD Value = 0xdeadbeef, Length;

    if (!GetTokenInformation(Token, Class, &Value, sizeof(Value), &Length))
        return 0xdeadbeef;
    return Value;
}

static
BOOL
SetVirtualization(HANDLE Token, DWORD Enabled)
{
    return SetTokenInformation(Token, TokenVirtualizationEnabled, &Enabled, sizeof(Enabled));
}

static
LONG
QueryDword(HKEY Root, PCWSTR Path, PCWSTR Name, DWORD *Value)
{
    DWORD Size = sizeof(*Value);

    return RegGetValueW(Root, Path, Name, RRF_RT_REG_DWORD, NULL, Value, &Size);
}

static
void
CleanUp(HANDLE Token)
{
    HKEY Key;

    SetVirtualization(Token, 0);
    RegDeleteKeyW(HKEY_CURRENT_USER, VIRT_STORE_KEY);
    if (RegOpenKeyExW(HKEY_CURRENT_USER, VIRT_OLD_STORE, 0, KEY_SET_VALUE, &Key) == ERROR_SUCCESS)
    {
        RegDeleteValueW(Key, VIRT_VALUE);
        RegCloseKey(Key);
    }
}

START_TEST(RegVirtualization)
{
    KEY_FLAGS_INFORMATION Flags;
    HANDLE Token;
    HKEY Key;
    DWORD Disposition, Value, Data = 0x1234;
    ULONG Length;
    LONG Error;
    NTSTATUS Status;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY | TOKEN_ADJUST_DEFAULT, &Token))
    {
        skip("OpenProcessToken failed: %lu\n", GetLastError());
        return;
    }

    /* Only a limited interactive logon with EnableLUA and EnableVirtualization on is offered it */
    if (GetTokenDword(Token, TokenVirtualizationAllowed) != 1)
    {
        trace("Virtualization not allowed for this token (elevation type %lu)\n",
              GetTokenDword(Token, TokenElevationType));
        ok(!SetVirtualization(Token, 1) && GetLastError() == ERROR_ACCESS_DENIED,
           "Enabling virtualization on a token not allowed it: error %lu\n", GetLastError());
        Error = RegCreateKeyExW(HKEY_LOCAL_MACHINE, VIRT_NEW_KEY, 0, NULL, 0, KEY_ALL_ACCESS, NULL, &Key, NULL);
        if (Error == ERROR_SUCCESS)
        {
            /* An administrator writes the real key: nothing to virtualize, clean it up */
            RegCloseKey(Key);
            RegDeleteKeyW(HKEY_LOCAL_MACHINE, VIRT_NEW_KEY);
        }
        ok(GetTokenDword(Token, TokenVirtualizationEnabled) == 0, "Virtualization enabled without being allowed\n");
        CloseHandle(Token);
        return;
    }
    CleanUp(Token);

    /* With the switch off the real refusal stands */
    Error = RegCreateKeyExW(HKEY_LOCAL_MACHINE, VIRT_NEW_KEY, 0, NULL, 0, KEY_ALL_ACCESS, NULL, &Key, NULL);
    ok(Error == ERROR_ACCESS_DENIED, "Virtualization off, create under HKLM\\SOFTWARE: %ld\n", Error);
    if (Error == ERROR_SUCCESS)
        RegCloseKey(Key);

    ok(SetVirtualization(Token, 1), "Enabling virtualization failed: %lu\n", GetLastError());
    ok(GetTokenDword(Token, TokenVirtualizationEnabled) == 1, "Virtualization not enabled\n");

    /* T14 row 1: a new machine key and its value land in the caller's store */
    Error = RegCreateKeyExW(HKEY_LOCAL_MACHINE, VIRT_NEW_KEY, 0, NULL, 0, KEY_ALL_ACCESS, NULL, &Key, &Disposition);
    ok(Error == ERROR_SUCCESS, "Virtualized create under HKLM\\SOFTWARE: %ld\n", Error);
    if (Error == ERROR_SUCCESS)
    {
        ok(Disposition == REG_CREATED_NEW_KEY, "Disposition %lu\n", Disposition);
        Error = RegSetValueExW(Key, VIRT_VALUE, 0, REG_DWORD, (PBYTE)&Data, sizeof(Data));
        ok(Error == ERROR_SUCCESS, "Virtualized set value: %ld\n", Error);
        RegCloseKey(Key);
    }
    Value = 0;
    Error = QueryDword(HKEY_LOCAL_MACHINE, VIRT_NEW_KEY, VIRT_VALUE, &Value);
    ok(Error == ERROR_SUCCESS && Value == Data, "Virtualized read back: %ld, 0x%lx\n", Error, Value);
    Value = 0;
    Error = QueryDword(HKEY_CURRENT_USER, VIRT_STORE_KEY, VIRT_VALUE, &Value);
    ok(Error == ERROR_SUCCESS && Value == Data, "Store value: %ld, 0x%lx\n", Error, Value);

    /* T14 row 2: an existing machine key; the store value wins, the machine key is untouched */
    Error = RegOpenKeyExW(HKEY_LOCAL_MACHINE, VIRT_OLD_KEY, 0, KEY_QUERY_VALUE | KEY_SET_VALUE, &Key);
    ok(Error == ERROR_SUCCESS, "Virtualized open of HKLM\\%ls for write: %ld\n", VIRT_OLD_KEY, Error);
    if (Error == ERROR_SUCCESS)
    {
        Error = RegSetValueExW(Key, VIRT_VALUE, 0, REG_DWORD, (PBYTE)&Data, sizeof(Data));
        ok(Error == ERROR_SUCCESS, "Virtualized set value on an existing key: %ld\n", Error);
        Value = 0;
        Length = sizeof(Value);
        Error = RegQueryValueExW(Key, VIRT_VALUE, NULL, NULL, (PBYTE)&Value, &Length);
        ok(Error == ERROR_SUCCESS && Value == Data, "Overlay read: %ld, 0x%lx\n", Error, Value);
        /* A delete the handle was refused is not virtualized in this cycle */
        ok(RegDeleteKeyW(Key, L"") != ERROR_SUCCESS, "The machine key could be deleted\n");
        RegCloseKey(Key);
    }

    /* The machine side, seen with the switch off: no new key, no new value */
    ok(SetVirtualization(Token, 0), "Disabling virtualization failed: %lu\n", GetLastError());
    Error = RegOpenKeyExW(HKEY_LOCAL_MACHINE, VIRT_NEW_KEY, 0, KEY_READ, &Key);
    ok(Error == ERROR_FILE_NOT_FOUND, "The machine key was created: %ld\n", Error);
    if (Error == ERROR_SUCCESS)
        RegCloseKey(Key);
    Error = QueryDword(HKEY_LOCAL_MACHINE, VIRT_OLD_KEY, VIRT_VALUE, &Value);
    ok(Error == ERROR_FILE_NOT_FOUND, "The machine value was written: %ld\n", Error);

    /* T14 row 6: a key flagged don't-virtualize keeps the real refusal */
    ok(SetVirtualization(Token, 1), "Enabling virtualization failed: %lu\n", GetLastError());
    Error = RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", 0, KEY_QUERY_VALUE, &Key);
    if (Error == ERROR_SUCCESS)
    {
        Status = NtQueryKey(Key, KeyFlagsInformation, &Flags, sizeof(Flags), &Length);
        RegCloseKey(Key);
        if (!NT_SUCCESS(Status) || !(Flags.ControlFlags & REG_KEY_DONT_VIRTUALIZE))
        {
            skip("Windows NT\\CurrentVersion carries no don't-virtualize flag (0x%lx): installed before the exclusions\n",
                 NT_SUCCESS(Status) ? Flags.ControlFlags : Status);
        }
        else
        {
            Error = RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", 0,
                                  KEY_SET_VALUE, &Key);
            ok(Error == ERROR_ACCESS_DENIED, "Excluded key opened for write: %ld\n", Error);
            if (Error == ERROR_SUCCESS)
                RegCloseKey(Key);
        }
    }

    CleanUp(Token);
    CloseHandle(Token);
}
