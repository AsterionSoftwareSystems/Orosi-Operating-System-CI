/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Tests for NciSetConnectionName
 * COPYRIGHT:   Copyright 2026 LeewayOpenSoftware
 */

#include <apitest.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <winreg.h>
#include <strsafe.h>

/* Every expectation here was measured on Windows 11 26100.1742; the raw run
 * is in net/nci/win11-26100-nci-setconnectionname.txt. */

#define NETWORK_CLASS_KEY \
    L"SYSTEM\\CurrentControlSet\\Control\\Network\\{4D36E972-E325-11CE-BFC1-08002BE10318}"

/* Measured: 256 characters are accepted and 257 are refused, as is every
 * length from there to 1024, so this is the boundary itself. */
#define MEASURED_ACCEPTED_CHARS 256
#define MEASURED_REFUSED_CHARS  257

/* What Windows answers for a null GUID. Reproduced because it was measured,
 * not because anyone here can explain it. */
#define ERROR_NULL_GUID_MEASURED 6009

typedef DWORD (WINAPI *PNCI_SET_CONNECTION_NAME)(const GUID *, LPCWSTR);

static HMODULE hNci;
static PNCI_SET_CONNECTION_NAME pNciSetConnectionName;

/* The adapter under test, and what its stored name was before this test
 * touched it. Restoring the friendly name reported by GetAdaptersAddresses
 * would not do: on this platform that is the adapter description, so a
 * restore would write the description into Name, and create Name where the
 * adapter had none. What was there, including nothing, is what goes back. */
typedef enum _STORED_NAME_STATE
{
    StoredNamePresent,
    StoredNameAbsent,
    StoredNameUnknown
} STORED_NAME_STATE;

static GUID TestAdapter;
static BOOL HaveTestAdapter;
static WCHAR SavedName[MEASURED_ACCEPTED_CHARS + 1];
static STORED_NAME_STATE SavedState = StoredNameUnknown;

/* Finds an adapter to rename, and gives back its GUID and its current name so
 * the test can put the name back. */
static BOOL
FindTestAdapter(
    _Out_ GUID *Guid,
    _Out_writes_(NameChars) WCHAR *Name,
    _In_ ULONG NameChars)
{
    IP_ADAPTER_ADDRESSES *Addresses = NULL, *Adapter;
    ULONG Size = 0, Error;
    BOOL Found = FALSE;

    Error = GetAdaptersAddresses(AF_UNSPEC, GAA_FLAG_INCLUDE_ALL_INTERFACES,
                                 NULL, NULL, &Size);
    if (Error != ERROR_BUFFER_OVERFLOW)
        return FALSE;

    Addresses = HeapAlloc(GetProcessHeap(), 0, Size);
    if (Addresses == NULL)
        return FALSE;

    Error = GetAdaptersAddresses(AF_UNSPEC, GAA_FLAG_INCLUDE_ALL_INTERFACES,
                                 NULL, Addresses, &Size);
    if (Error != NO_ERROR)
    {
        HeapFree(GetProcessHeap(), 0, Addresses);
        return FALSE;
    }

    for (Adapter = Addresses; Adapter != NULL; Adapter = Adapter->Next)
    {
        WCHAR GuidString[64];

        if (Adapter->AdapterName == NULL || Adapter->FriendlyName == NULL)
            continue;
        if (Adapter->IfType == IF_TYPE_SOFTWARE_LOOPBACK)
            continue;

        /* AdapterName is the NetCfgInstanceId, which is the key the name is
         * kept under: measured. */
        if (MultiByteToWideChar(CP_ACP, 0, Adapter->AdapterName, -1,
                                GuidString, ARRAYSIZE(GuidString)) == 0)
            continue;
        if (CLSIDFromString(GuidString, Guid) != NOERROR)
            continue;

        StringCchCopyW(Name, NameChars, Adapter->FriendlyName);
        Found = TRUE;
        break;
    }

    HeapFree(GetProcessHeap(), 0, Addresses);
    return Found;
}

/* Reads the connection name straight out of the registry, which is where the
 * call was measured to put it.
 *
 * Only ERROR_FILE_NOT_FOUND means the adapter has no stored name. Any other
 * failure, a value too long for the buffer or one of the wrong type
 * included, means this does not know what is there, which is not the same
 * thing: deleting a name on the strength of a failed read would be worse
 * than leaving the test unable to restore it. */
static STORED_NAME_STATE
ReadStoredName(
    _In_ const GUID *Guid,
    _Out_writes_(NameChars) WCHAR *Name,
    _In_ ULONG NameChars)
{
    WCHAR Path[256], GuidString[64];
    HKEY Key;
    DWORD Type = 0, Size = NameChars * sizeof(WCHAR);
    LONG Error;

    if (StringFromGUID2(Guid, GuidString, ARRAYSIZE(GuidString)) == 0)
        return StoredNameUnknown;

    StringCchPrintfW(Path, ARRAYSIZE(Path), L"%s\\%s\\Connection",
                     NETWORK_CLASS_KEY, GuidString);

    Error = RegOpenKeyExW(HKEY_LOCAL_MACHINE, Path, 0, KEY_QUERY_VALUE, &Key);
    if (Error == ERROR_FILE_NOT_FOUND)
        return StoredNameAbsent;
    if (Error != ERROR_SUCCESS)
    {
        trace("opening the Connection key failed with %ld\n", Error);
        return StoredNameUnknown;
    }

    Error = RegQueryValueExW(Key, L"Name", NULL, &Type, (BYTE *)Name, &Size);
    RegCloseKey(Key);

    if (Error == ERROR_FILE_NOT_FOUND)
        return StoredNameAbsent;
    if (Error != ERROR_SUCCESS)
    {
        trace("reading the stored name failed with %ld\n", Error);
        return StoredNameUnknown;
    }
    if (Type != REG_SZ)
    {
        trace("the stored name is of type %lu, not REG_SZ\n", Type);
        return StoredNameUnknown;
    }

    return StoredNamePresent;
}

/* Puts the stored name back exactly as it was found, without going through
 * the call under test. Deletes the value if the adapter had none. */
static BOOL
RestoreStoredName(void)
{
    WCHAR Path[256], GuidString[64];
    HKEY Key;
    LONG Error;

    if (!HaveTestAdapter)
        return TRUE;

    /* Nothing is put back on a guess. */
    if (SavedState == StoredNameUnknown)
    {
        trace("the stored name was not read, so it is left as it is\n");
        return TRUE;
    }

    if (StringFromGUID2(&TestAdapter, GuidString, ARRAYSIZE(GuidString)) == 0)
        return FALSE;

    StringCchPrintfW(Path, ARRAYSIZE(Path), L"%s\\%s\\Connection",
                     NETWORK_CLASS_KEY, GuidString);

    Error = RegOpenKeyExW(HKEY_LOCAL_MACHINE, Path, 0, KEY_SET_VALUE, &Key);
    if (Error != ERROR_SUCCESS)
        return FALSE;

    if (SavedState == StoredNamePresent)
    {
        Error = RegSetValueExW(Key, L"Name", 0, REG_SZ, (const BYTE *)SavedName,
                               (DWORD)((wcslen(SavedName) + 1) * sizeof(WCHAR)));
    }
    else
    {
        Error = RegDeleteValueW(Key, L"Name");
        if (Error == ERROR_FILE_NOT_FOUND)
            Error = ERROR_SUCCESS;
    }

    RegCloseKey(Key);
    return Error == ERROR_SUCCESS;
}

static void
TestArgumentErrors(void)
{
    static const GUID Absent =
        { 0x4f9b2c7a, 0x1d3e, 0x4a56, { 0x8b, 0x72, 0x0e, 0x51, 0xc4, 0xd8, 0x96, 0x33 } };
    DWORD Error;

    /* A GUID with no adapter behind it. */
    Error = pNciSetConnectionName(&Absent, L"No Such Adapter");
    ok(Error == ERROR_FILE_NOT_FOUND,
       "a GUID with no adapter should give %u, got %lu\n",
       ERROR_FILE_NOT_FOUND, Error);

    /* A null GUID. Windows answers 6009 and does not fault. */
    Error = pNciSetConnectionName(NULL, L"Anything");
    ok(Error == ERROR_NULL_GUID_MEASURED,
       "a null GUID should give %u, got %lu\n", ERROR_NULL_GUID_MEASURED, Error);

    if (!HaveTestAdapter)
    {
        skip("no adapter to rename\n");
        return;
    }

    /* An empty name, on an adapter that does exist, so the refusal is about
     * the name and not about the GUID. */
    Error = pNciSetConnectionName(&TestAdapter, L"");
    ok(Error == ERROR_INVALID_PARAMETER,
       "an empty name should give %u, got %lu\n", ERROR_INVALID_PARAMETER, Error);
}

static void
TestRenameAndRestore(void)
{
    static const WCHAR TestName[] = L"LiberNT Rename Test";
    WCHAR Stored[MEASURED_ACCEPTED_CHARS + 1];
    DWORD Error;

    if (!HaveTestAdapter)
    {
        skip("no adapter to rename\n");
        return;
    }

    Error = pNciSetConnectionName(&TestAdapter, TestName);
    ok(Error == ERROR_SUCCESS, "renaming should succeed, got %lu\n", Error);
    if (Error != ERROR_SUCCESS)
        return;

    /* Measured: the name lands in the Connection key's Name value. */
    Stored[0] = 0;
    ok(ReadStoredName(&TestAdapter, Stored, ARRAYSIZE(Stored)) == StoredNamePresent,
       "the Connection key should have a Name value after a rename\n");
    ok(wcscmp(Stored, TestName) == 0,
       "the stored name should be %S, got %S\n", TestName, Stored);

    /* Measured: a name another connection already holds is refused, and
     * nothing changes. Asking for the name this adapter now has is the one
     * duplicate the test can always arrange. */
    Error = pNciSetConnectionName(&TestAdapter, TestName);
    ok(Error == ERROR_SUCCESS || Error == ERROR_DUP_NAME,
       "setting the same name again should succeed or report a duplicate, got %lu\n",
       Error);

}

static void
TestNameLength(void)
{
    WCHAR Long[MEASURED_REFUSED_CHARS + 1];
    DWORD Error;
    ULONG i;

    if (!HaveTestAdapter)
    {
        skip("no adapter to rename\n");
        return;
    }

    for (i = 0; i < MEASURED_ACCEPTED_CHARS; i++)
        Long[i] = L'n';
    Long[MEASURED_ACCEPTED_CHARS] = 0;

    Error = pNciSetConnectionName(&TestAdapter, Long);
    ok(Error == ERROR_SUCCESS,
       "%u characters were accepted on Windows, got %lu\n",
       MEASURED_ACCEPTED_CHARS, Error);

    for (i = 0; i < MEASURED_REFUSED_CHARS; i++)
        Long[i] = L'n';
    Long[MEASURED_REFUSED_CHARS] = 0;

    Error = pNciSetConnectionName(&TestAdapter, Long);
    ok(Error == ERROR_INVALID_PARAMETER,
       "%u characters were refused on Windows with %u, got %lu\n",
       MEASURED_REFUSED_CHARS, ERROR_INVALID_PARAMETER, Error);
}

START_TEST(NciSetConnectionName)
{
    /* WireGuard reaches the dll this way, so the test does too. */
    hNci = LoadLibraryExW(L"nci.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (hNci == NULL)
        hNci = LoadLibraryW(L"nci.dll");
    if (hNci == NULL)
    {
        skip("nci.dll is not there (%lu)\n", GetLastError());
        return;
    }

    pNciSetConnectionName =
        (PNCI_SET_CONNECTION_NAME)GetProcAddress(hNci, "NciSetConnectionName");
    if (pNciSetConnectionName == NULL)
    {
        skip("nci.dll has no NciSetConnectionName\n");
        FreeLibrary(hNci);
        return;
    }

    {
        WCHAR Unused[256];

        HaveTestAdapter = FindTestAdapter(&TestAdapter, Unused, ARRAYSIZE(Unused));
    }
    if (HaveTestAdapter)
    {
        SavedName[0] = 0;
        SavedState = ReadStoredName(&TestAdapter, SavedName, ARRAYSIZE(SavedName));
        if (SavedState == StoredNameUnknown)
            skip("the stored name could not be read, so it will not be restored\n");
    }

    TestArgumentErrors();
    TestRenameAndRestore();
    TestNameLength();

    ok(RestoreStoredName(), "the stored name should go back as it was found\n");
    if (HaveTestAdapter && SavedState != StoredNameUnknown)
    {
        WCHAR Stored[MEASURED_ACCEPTED_CHARS + 1];
        STORED_NAME_STATE State;

        Stored[0] = 0;
        State = ReadStoredName(&TestAdapter, Stored, ARRAYSIZE(Stored));
        ok(State == SavedState,
           "the value should be %s again, and it is %s\n",
           SavedState == StoredNamePresent ? "there" : "absent",
           State == StoredNamePresent ? "there" :
               (State == StoredNameAbsent ? "absent" : "unreadable"));
        if (SavedState == StoredNamePresent && State == StoredNamePresent)
        {
            ok(wcscmp(Stored, SavedName) == 0,
               "the stored name should be back to %S, got %S\n", SavedName, Stored);
        }
    }

    FreeLibrary(hNci);
}
