/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     UAC registry virtualization
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "precomp.h"
#include <ndk/cmfuncs.h>
#include <ndk/obfuncs.h>
#include <sddl.h>

#define VIRT_NEW_KEY    L"SOFTWARE\\LntVirtualizationTest"
#define VIRT_STORE_KEY  L"Software\\Classes\\VirtualStore\\MACHINE\\SOFTWARE\\LntVirtualizationTest"
#define VIRT_OLD_KEY    L"SOFTWARE\\Microsoft"
#define VIRT_OLD_STORE  L"Software\\Classes\\VirtualStore\\MACHINE\\SOFTWARE\\Microsoft"
#define VIRT_VALUE      L"LntVirtualized"
#define VIRT_LINK_STORE L"Software\\Classes\\VirtualStore\\MACHINE\\SOFTWARE\\LntVirtualizationLink"
#define VIRT_LINK_KEY   L"SOFTWARE\\LntVirtualizationLink\\Sub"

/*
 * HKCU\Software\Classes replaced by a link out of the store (here to HKCU\Software\LntOther): the
 * store key reached is not the caller's own, so the virtualized write is refused and lands nowhere.
 * Destructive for the profile's Software\Classes, so it runs only with LNT_VIRT_LINK_ROW=1.
 */
static
void
TestClassesLink(HANDLE Token)
{
    BYTE UserBuffer[256];
    PTOKEN_USER User = (PTOKEN_USER)UserBuffer;
    WCHAR Target[256];
    PWSTR SidString = NULL;
    HKEY Link, Key;
    DWORD Length;
    LONG Error;

    if (!GetEnvironmentVariableW(L"LNT_VIRT_LINK_ROW", Target, _countof(Target)))
    {
        skip("Set LNT_VIRT_LINK_ROW=1 to run the Software\\Classes link row (throwaway profiles only)\n");
        return;
    }
    /* A real profile keeps its file associations: anything beyond VirtualStore in Software\Classes stops the row */
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Classes", 0, KEY_READ, &Key) == ERROR_SUCCESS)
    {
        WCHAR SubKey[64];
        DWORD Index, Chars;
        BOOL Foreign = FALSE;

        for (Index = 0; !Foreign; Index++)
        {
            LONG Enum;

            Chars = _countof(SubKey);
            Enum = RegEnumKeyExW(Key, Index, SubKey, &Chars, NULL, NULL, NULL, NULL);
            if (Enum == ERROR_NO_MORE_ITEMS)
                break;
            Foreign = (Enum != ERROR_SUCCESS || _wcsicmp(SubKey, L"VirtualStore") != 0);
        }
        RegCloseKey(Key);
        if (Foreign)
        {
            skip("Software\\Classes holds class registrations: not a throwaway profile, link row not run\n");
            return;
        }
    }
    if (!GetTokenInformation(Token, TokenUser, UserBuffer, sizeof(UserBuffer), &Length) ||
        !ConvertSidToStringSidW(User->User.Sid, &SidString))
    {
        skip("Cannot read the user SID\n");
        return;
    }
    StringCchPrintfW(Target, _countof(Target), L"\\REGISTRY\\USER\\%ls\\Software\\LntOther", SidString);
    LocalFree(SidString);

    RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\Classes");
    RegDeleteKeyW(HKEY_CURRENT_USER, L"Software\\Classes");
    if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\LntOther", 0, NULL, 0, KEY_ALL_ACCESS, NULL, &Key, NULL) == ERROR_SUCCESS)
        RegCloseKey(Key);
    Error = RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\Classes", 0, NULL, REG_OPTION_VOLATILE | REG_OPTION_CREATE_LINK,
                            KEY_ALL_ACCESS | KEY_CREATE_LINK, NULL, &Link, NULL);
    if (Error != ERROR_SUCCESS)
    {
        skip("Cannot replace Software\\Classes with a link: %ld\n", Error);
        goto Restore;
    }
    RegSetValueExW(Link, L"SymbolicLinkValue", 0, REG_LINK, (const BYTE *)Target, (DWORD)(wcslen(Target) * sizeof(WCHAR)));

    Error = RegCreateKeyExW(HKEY_LOCAL_MACHINE, VIRT_NEW_KEY, 0, NULL, 0, KEY_ALL_ACCESS, NULL, &Key, NULL);
    ok(Error == ERROR_ACCESS_DENIED, "Virtualized create with Software\\Classes linked out of the profile store: %ld\n", Error);
    if (Error == ERROR_SUCCESS)
        RegCloseKey(Key);
    Error = RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\LntOther\\VirtualStore", 0, KEY_READ, &Key);
    ok(Error == ERROR_FILE_NOT_FOUND, "The redirected write landed under the link target: %ld\n", Error);
    if (Error == ERROR_SUCCESS)
        RegCloseKey(Key);

    NtDeleteKey(Link);
    RegCloseKey(Link);
Restore:
    RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\LntOther");
    RegDeleteKeyW(HKEY_CURRENT_USER, L"Software\\LntOther");
    if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\Classes", 0, NULL, 0, KEY_ALL_ACCESS, NULL, &Key, NULL) == ERROR_SUCCESS)
        RegCloseKey(Key);
}

/* A link its user plants in the store must not be followed by a virtualized write */
static
void
TestStoreLink(void)
{
    static const WCHAR Target[] = L"\\REGISTRY\\MACHINE\\SOFTWARE\\LntVirtualizationLinkTarget";
    HKEY Link, Key;
    LONG Error;

    Error = RegCreateKeyExW(HKEY_CURRENT_USER, VIRT_LINK_STORE, 0, NULL, REG_OPTION_VOLATILE | REG_OPTION_CREATE_LINK,
                            KEY_ALL_ACCESS | KEY_CREATE_LINK, NULL, &Link, NULL);
    if (Error != ERROR_SUCCESS)
    {
        skip("Cannot plant a link in the store: %ld\n", Error);
        return;
    }
    RegSetValueExW(Link, L"SymbolicLinkValue", 0, REG_LINK, (const BYTE *)Target, sizeof(Target) - sizeof(WCHAR));

    Error = RegCreateKeyExW(HKEY_LOCAL_MACHINE, VIRT_LINK_KEY, 0, NULL, 0, KEY_ALL_ACCESS, NULL, &Key, NULL);
    ok(Error == ERROR_ACCESS_DENIED, "Virtualized create through a planted store link: %ld\n", Error);
    if (Error == ERROR_SUCCESS)
        RegCloseKey(Key);

    NtDeleteKey(Link);
    RegCloseKey(Link);
}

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

/* Removes a store key only when nothing else is left in it */
static
void
DeleteIfEmpty(PCWSTR Path)
{
    DWORD SubKeys, Values;
    HKEY Key;
    LONG Error;

    if (RegOpenKeyExW(HKEY_CURRENT_USER, Path, 0, KEY_QUERY_VALUE, &Key) != ERROR_SUCCESS)
        return;
    Error = RegQueryInfoKeyW(Key, NULL, NULL, NULL, &SubKeys, NULL, NULL, &Values, NULL, NULL, NULL, NULL);
    RegCloseKey(Key);
    if (Error == ERROR_SUCCESS && !SubKeys && !Values)
        RegDeleteKeyW(HKEY_CURRENT_USER, Path);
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
    DeleteIfEmpty(VIRT_OLD_STORE);
    DeleteIfEmpty(L"Software\\Classes\\VirtualStore\\MACHINE\\SOFTWARE");
    DeleteIfEmpty(L"Software\\Classes\\VirtualStore\\MACHINE");
    DeleteIfEmpty(L"Software\\Classes\\VirtualStore");
}

/* The store key of an existing machine key is itself a link the user planted (to a key the user
   may write): opening the machine key for write and setting a value must not follow it */
static
void
TestStoreFinalLink(HANDLE Token)
{
    BYTE UserBuffer[SECURITY_MAX_SID_SIZE + sizeof(TOKEN_USER)];
    PTOKEN_USER User = (PTOKEN_USER)UserBuffer;
    WCHAR Target[160];
    PWSTR SidString;
    DWORD Length, Data = 1, Value;
    HKEY Link, Key;
    LONG Error;

    if (!GetTokenInformation(Token, TokenUser, UserBuffer, sizeof(UserBuffer), &Length) ||
        !ConvertSidToStringSidW(User->User.Sid, &SidString))
    {
        skip("No user SID\n");
        return;
    }
    StringCchPrintfW(Target, _countof(Target), L"\\REGISTRY\\USER\\%ls\\Software\\LntOther", SidString);
    LocalFree(SidString);
    if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\LntOther", 0, NULL, 0, KEY_ALL_ACCESS, NULL, &Key, NULL) != ERROR_SUCCESS)
    {
        skip("Cannot create the link target\n");
        return;
    }
    RegCloseKey(Key);

    /* The store twin must be gone for the link to take its place: only the test's own value is
       removed, and a profile whose twin holds anything else keeps it and skips the case */
    if (RegOpenKeyExW(HKEY_CURRENT_USER, VIRT_OLD_STORE, 0, KEY_SET_VALUE, &Key) == ERROR_SUCCESS)
    {
        RegDeleteValueW(Key, VIRT_VALUE);
        RegCloseKey(Key);
    }
    DeleteIfEmpty(VIRT_OLD_STORE);
    if (RegOpenKeyExW(HKEY_CURRENT_USER, VIRT_OLD_STORE, 0, KEY_QUERY_VALUE, &Key) == ERROR_SUCCESS)
    {
        RegCloseKey(Key);
        skip("The store key of HKLM\\SOFTWARE\\Microsoft holds data: link case not run\n");
        goto Done;
    }
    Error = RegCreateKeyExW(HKEY_CURRENT_USER, VIRT_OLD_STORE, 0, NULL, REG_OPTION_VOLATILE | REG_OPTION_CREATE_LINK,
                            KEY_ALL_ACCESS | KEY_CREATE_LINK, NULL, &Link, NULL);
    if (Error != ERROR_SUCCESS)
    {
        skip("Cannot plant a link as the store key: %ld\n", Error);
        goto Done;
    }
    RegSetValueExW(Link, L"SymbolicLinkValue", 0, REG_LINK, (const BYTE *)Target, (DWORD)(wcslen(Target) * sizeof(WCHAR)));

    Error = RegCreateKeyExW(HKEY_LOCAL_MACHINE, VIRT_OLD_KEY, 0, NULL, 0, KEY_READ | KEY_WRITE, NULL, &Key, NULL);
    if (Error == ERROR_SUCCESS)
    {
        Error = RegSetValueExW(Key, VIRT_VALUE, 0, REG_DWORD, (PBYTE)&Data, sizeof(Data));
        ok(Error == ERROR_ACCESS_DENIED, "Value write with the store key linked out: %ld\n", Error);
        RegCloseKey(Key);
    }
    else
    {
        ok(Error == ERROR_ACCESS_DENIED, "Open with the store key linked out: %ld\n", Error);
    }
    ok(QueryDword(HKEY_CURRENT_USER, L"Software\\LntOther", VIRT_VALUE, &Value) == ERROR_FILE_NOT_FOUND,
       "The write followed the planted link\n");
    if (RegOpenKeyExW(HKEY_CURRENT_USER, VIRT_OLD_STORE, REG_OPTION_OPEN_LINK, KEY_QUERY_VALUE, &Key) == ERROR_SUCCESS)
    {
        Length = sizeof(Value);
        ok(RegQueryValueExW(Key, VIRT_VALUE, NULL, NULL, (PBYTE)&Value, &Length) == ERROR_FILE_NOT_FOUND,
           "The write landed on the planted link key\n");
        RegCloseKey(Key);
    }

    NtDeleteKey(Link);
    RegCloseKey(Link);
Done:
    RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\LntOther");
    RegDeleteKeyW(HKEY_CURRENT_USER, L"Software\\LntOther");
}

/* Whether a handle to a machine key really holds write access, so writing through it would change the machine key */
static
BOOL
HoldsRealWrite(HKEY Key)
{
    OBJECT_BASIC_INFORMATION Info;
    NTSTATUS Status;

    Status = NtQueryObject(Key, ObjectBasicInformation, &Info, sizeof(Info), NULL);
    ok(NT_SUCCESS(Status), "NtQueryObject: 0x%lx\n", Status);
    if (!NT_SUCCESS(Status) || (Info.GrantedAccess & (KEY_SET_VALUE | KEY_CREATE_SUB_KEY)))
    {
        ok(0, "Virtualized open granted real write (0x%lx): nothing is written through it\n",
           NT_SUCCESS(Status) ? Info.GrantedAccess : 0);
        return TRUE;
    }
    return FALSE;
}

/*
 * A machine key with a store twin, as Win11 shows it to a virtualized caller (measured): merged
 * counts, the machine entries first and then the store's; delete and rename act on the twin only,
 * a twin with subkeys is not deleted, and without a twin the machine key cannot be deleted.
 */
static
void
TestShadowedKey(void)
{
    static const WCHAR Renamed[] = L"Software\\Classes\\VirtualStore\\MACHINE\\SOFTWARE\\LntVirtualizationRenamed";
    UNICODE_STRING NewName = RTL_CONSTANT_STRING(L"LntVirtualizationRenamed");
    DWORD SubKeys0, Values0, SubKeys, Values, Data = 1, Chars;
    WCHAR Name[MAX_PATH];
    NTSTATUS Status;
    HKEY Key, Sub;
    LONG Error;

    if (RegOpenKeyExW(HKEY_CURRENT_USER, VIRT_OLD_STORE, 0, KEY_QUERY_VALUE, &Key) == ERROR_SUCCESS)
    {
        RegCloseKey(Key);
        skip("The store key of HKLM\\SOFTWARE\\Microsoft holds data: shadowed-key cases not run\n");
        return;
    }

    ok(RegDeleteKeyW(HKEY_LOCAL_MACHINE, VIRT_OLD_KEY) == ERROR_ACCESS_DENIED, "Machine key deleted without a twin\n");

    Error = RegOpenKeyExW(HKEY_LOCAL_MACHINE, VIRT_OLD_KEY, 0, KEY_READ | KEY_WRITE, &Key);
    ok(Error == ERROR_SUCCESS, "Virtualized open: %ld\n", Error);
    if (Error != ERROR_SUCCESS)
        return;
    if (HoldsRealWrite(Key))
    {
        RegCloseKey(Key);
        return;
    }
    Error = RegQueryInfoKeyW(Key, NULL, NULL, NULL, &SubKeys0, NULL, NULL, &Values0, NULL, NULL, NULL, NULL);
    ok(Error == ERROR_SUCCESS, "RegQueryInfoKey: %ld\n", Error);
    ok(RegSetValueExW(Key, VIRT_VALUE, 0, REG_DWORD, (PBYTE)&Data, sizeof(Data)) == ERROR_SUCCESS, "Store value\n");
    Error = RegCreateKeyExW(Key, L"LntVirtualizationSub", 0, NULL, 0, KEY_ALL_ACCESS, NULL, &Sub, NULL);
    ok(Error == ERROR_SUCCESS, "Store subkey: %ld\n", Error);
    if (Error == ERROR_SUCCESS)
        RegCloseKey(Sub);

    Error = RegQueryInfoKeyW(Key, NULL, NULL, NULL, &SubKeys, NULL, NULL, &Values, NULL, NULL, NULL, NULL);
    ok(Error == ERROR_SUCCESS && SubKeys == SubKeys0 + 1 && Values == Values0 + 1,
       "Merged counts: %ld, %lu subkeys (was %lu), %lu values (was %lu)\n", Error, SubKeys, SubKeys0, Values, Values0);
    Chars = _countof(Name);
    Error = RegEnumKeyExW(Key, SubKeys0, Name, &Chars, NULL, NULL, NULL, NULL);
    ok(Error == ERROR_SUCCESS && !_wcsicmp(Name, L"LntVirtualizationSub"), "Store subkey not after the machine ones: %ld\n", Error);
    Chars = _countof(Name);
    Error = RegEnumValueW(Key, Values0, Name, &Chars, NULL, NULL, NULL, NULL);
    ok(Error == ERROR_SUCCESS && !_wcsicmp(Name, VIRT_VALUE), "Store value not after the machine ones: %ld\n", Error);
    /* A twin with a subkey of its own is not deleted, and the answer is denied */
    ok(RegDeleteKeyW(HKEY_LOCAL_MACHINE, VIRT_OLD_KEY) == ERROR_ACCESS_DENIED, "Twin with a subkey: delete not denied\n");
    ok(RegDeleteKeyW(Key, L"LntVirtualizationSub") == ERROR_SUCCESS, "Store-only subkey not deleted\n");

    Status = NtRenameKey(Key, &NewName);
    ok(Status == STATUS_SUCCESS, "Rename of the shadowed key: 0x%lx\n", Status);
    RegCloseKey(Key);
    Error = RegOpenKeyExW(HKEY_CURRENT_USER, Renamed, 0, KEY_READ, &Key);
    ok(Error == ERROR_SUCCESS, "The twin was not renamed inside the store: %ld\n", Error);
    if (Error == ERROR_SUCCESS)
        RegCloseKey(Key);
    RegDeleteKeyW(HKEY_CURRENT_USER, Renamed);
    ok(RegOpenKeyExW(HKEY_LOCAL_MACHINE, VIRT_OLD_KEY, 0, KEY_READ, &Key) == ERROR_SUCCESS, "Machine key gone after rename\n");
    RegCloseKey(Key);

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, VIRT_OLD_KEY, 0, KEY_READ | KEY_WRITE, &Key) == ERROR_SUCCESS)
    {
        BOOL Real = HoldsRealWrite(Key);

        if (!Real)
            RegSetValueExW(Key, VIRT_VALUE, 0, REG_DWORD, (PBYTE)&Data, sizeof(Data));
        RegCloseKey(Key);
        if (Real)
            return;
    }
    ok(RegDeleteKeyW(HKEY_LOCAL_MACHINE, VIRT_OLD_KEY) == ERROR_SUCCESS, "Shadowed key: twin not deleted\n");
    ok(RegOpenKeyExW(HKEY_CURRENT_USER, VIRT_OLD_STORE, 0, KEY_READ, &Key) == ERROR_FILE_NOT_FOUND, "Twin left\n");
    Error = RegOpenKeyExW(HKEY_LOCAL_MACHINE, VIRT_OLD_KEY, 0, KEY_READ, &Key);
    ok(Error == ERROR_SUCCESS, "Machine key gone after the delete: %ld\n", Error);
    if (Error == ERROR_SUCCESS)
        RegCloseKey(Key);
}

START_TEST(RegVirtualization)
{
    KEY_FLAGS_INFORMATION Flags;
    KEY_CONTROL_FLAGS_INFORMATION Control;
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
        /* An elevated runner keeps its real result: whatever its create did, nothing went to a store */
        Error = RegOpenKeyExW(HKEY_CURRENT_USER, VIRT_STORE_KEY, 0, KEY_READ, &Key);
        ok(Error == ERROR_FILE_NOT_FOUND, "A token not allowed virtualization wrote to a store: %ld\n", Error);
        if (Error == ERROR_SUCCESS)
            RegCloseKey(Key);
        CloseHandle(Token);
        return;
    }
    /* The main case: a split administrator's limited half (Administrators deny-only) is virtualized */
    trace("Elevation type %lu\n", GetTokenDword(Token, TokenElevationType));
    ok(GetTokenDword(Token, TokenElevationType) != TokenElevationTypeFull, "A full token is allowed virtualization\n");
    CleanUp(Token);

    /* With the switch off the real refusal stands */
    Error = RegCreateKeyExW(HKEY_LOCAL_MACHINE, VIRT_NEW_KEY, 0, NULL, 0, KEY_ALL_ACCESS, NULL, &Key, NULL);
    ok(Error == ERROR_ACCESS_DENIED, "Virtualization off, create under HKLM\\SOFTWARE: %ld\n", Error);
    if (Error == ERROR_SUCCESS)
        RegCloseKey(Key);

    ok(SetVirtualization(Token, 1), "Enabling virtualization failed: %lu\n", GetLastError());
    ok(GetTokenDword(Token, TokenVirtualizationEnabled) == 1, "Virtualization not enabled\n");

    /* A new machine key and its value land in the caller's store */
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

    /* An existing machine key; the store value wins, the machine key is untouched */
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
        /* A value delete works on the store only: a machine-only value is not found there */
        Error = RegDeleteValueW(Key, L"LntVirtualizationNeverSet");
        ok(Error == ERROR_FILE_NOT_FOUND, "Virtualized delete of a value the store lacks: %ld\n", Error);

        /* The recorded access never sets the control flags of a machine key */
        Control.ControlFlags = REG_KEY_DONT_VIRTUALIZE;
        Status = NtSetInformationKey(Key, KeyControlFlagsInformation, &Control, sizeof(Control));
        ok(Status == STATUS_ACCESS_DENIED, "Control flags set through a virtualized handle: 0x%lx\n", Status);

        /* The same handle used by a caller that is not virtualized now: the real refusal */
        ok(SetVirtualization(Token, 0), "Disabling virtualization failed: %lu\n", GetLastError());
        Error = RegSetValueExW(Key, VIRT_VALUE, 0, REG_DWORD, (PBYTE)&Data, sizeof(Data));
        ok(Error == ERROR_ACCESS_DENIED, "Write through the handle with virtualization off: %ld\n", Error);
        ok(SetVirtualization(Token, 1), "Enabling virtualization failed: %lu\n", GetLastError());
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

    /* A key flagged don't-virtualize keeps the real refusal */
    ok(SetVirtualization(Token, 1), "Enabling virtualization failed: %lu\n", GetLastError());
    /* Setup flags Microsoft\Windows NT; CurrentVersion below it is covered through the recurse flag */
    Error = RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT", 0, KEY_QUERY_VALUE, &Key);
    if (Error == ERROR_SUCCESS)
    {
        Status = NtQueryKey(Key, KeyFlagsInformation, &Flags, sizeof(Flags), &Length);
        RegCloseKey(Key);
        if (!NT_SUCCESS(Status) ||
            (Flags.ControlFlags & (REG_KEY_DONT_VIRTUALIZE | REG_KEY_RECURSE_FLAG)) !=
            (REG_KEY_DONT_VIRTUALIZE | REG_KEY_RECURSE_FLAG))
        {
            skip("Microsoft\\Windows NT is not flagged don't-virtualize|recurse (0x%lx): installed before the exclusions\n",
                 NT_SUCCESS(Status) ? Flags.ControlFlags : Status);
        }
        else
        {
            DWORD One = 1;

            /* DONT_SILENT_FAIL clear (Win11): the write open succeeds with the read access only, and the
               write itself is refused with nothing stored anywhere */
            Error = RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", 0,
                                  KEY_QUERY_VALUE | KEY_SET_VALUE, &Key);
            ok(Error == ERROR_SUCCESS, "Excluded key, write open (silent fail): %ld\n", Error);
            if (Error == ERROR_SUCCESS)
            {
                Error = RegSetValueExW(Key, VIRT_VALUE, 0, REG_DWORD, (PBYTE)&One, sizeof(One));
                ok(Error == ERROR_ACCESS_DENIED, "Write to an excluded key: %ld\n", Error);
                RegCloseKey(Key);
            }
            Error = RegOpenKeyExW(HKEY_CURRENT_USER,
                                  L"Software\\Classes\\VirtualStore\\MACHINE\\SOFTWARE\\Microsoft\\Windows NT", 0,
                                  KEY_READ, &Key);
            ok(Error == ERROR_FILE_NOT_FOUND, "An excluded key got a store twin: %ld\n", Error);
            if (Error == ERROR_SUCCESS)
                RegCloseKey(Key);
        }
    }

    TestStoreLink();
    TestStoreFinalLink(Token);
    TestShadowedKey();
    TestClassesLink(Token);

    CleanUp(Token);
    CloseHandle(Token);
}
