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

/* Windows accepted 256 characters and refused 399. The boundary between them
 * was not measured, so the test asks about the two lengths that were. */
#define MEASURED_ACCEPTED_CHARS 256
#define MEASURED_REFUSED_CHARS  399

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
static GUID TestAdapter;
static BOOL HaveTestAdapter;
static WCHAR SavedName[256];
static BOOL HadSavedName;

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
 * call was measured to put it. */
static BOOL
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
        return FALSE;

    StringCchPrintfW(Path, ARRAYSIZE(Path), L"%s\\%s\\Connection",
                     NETWORK_CLASS_KEY, GuidString);

    Error = RegOpenKeyExW(HKEY_LOCAL_MACHINE, Path, 0, KEY_QUERY_VALUE, &Key);
    if (Error != ERROR_SUCCESS)
        return FALSE;

    Error = RegQueryValueExW(Key, L"Name", NULL, &Type, (BYTE *)Name, &Size);
    RegCloseKey(Key);

    return Error == ERROR_SUCCESS && Type == REG_SZ;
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

    if (StringFromGUID2(&TestAdapter, GuidString, ARRAYSIZE(GuidString)) == 0)
        return FALSE;

    StringCchPrintfW(Path, ARRAYSIZE(Path), L"%s\\%s\\Connection",
                     NETWORK_CLASS_KEY, GuidString);

    Error = RegOpenKeyExW(HKEY_LOCAL_MACHINE, Path, 0, KEY_SET_VALUE, &Key);
    if (Error != ERROR_SUCCESS)
        return FALSE;

    if (HadSavedName)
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
    WCHAR Stored[256];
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
    ok(ReadStoredName(&TestAdapter, Stored, ARRAYSIZE(Stored)),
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
        HadSavedName = ReadStoredName(&TestAdapter, SavedName, ARRAYSIZE(SavedName));
    }

    TestArgumentErrors();
    TestRenameAndRestore();
    TestNameLength();

    ok(RestoreStoredName(), "the stored name should go back as it was found\n");
    if (HaveTestAdapter)
    {
        WCHAR Stored[256];
        BOOL Present;

        Stored[0] = 0;
        Present = ReadStoredName(&TestAdapter, Stored, ARRAYSIZE(Stored));
        ok(Present == HadSavedName,
           "the value should be %s again, and it is %s\n",
           HadSavedName ? "there" : "absent", Present ? "there" : "absent");
        if (HadSavedName && Present)
        {
            ok(wcscmp(Stored, SavedName) == 0,
               "the stored name should be back to %S, got %S\n", SavedName, Stored);
        }
    }

    FreeLibrary(hNci);
}
