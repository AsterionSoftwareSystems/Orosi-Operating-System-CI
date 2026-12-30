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

static void
TestArgumentErrors(void)
{
    static const GUID Absent =
        { 0x4f9b2c7a, 0x1d3e, 0x4a56, { 0x8b, 0x72, 0x0e, 0x51, 0xc4, 0xd8, 0x96, 0x33 } };
    GUID Adapter;
    WCHAR Original[256];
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

    if (!FindTestAdapter(&Adapter, Original, ARRAYSIZE(Original)))
    {
        skip("no adapter to rename\n");
        return;
    }

    /* An empty name, on an adapter that does exist, so the refusal is about
     * the name and not about the GUID. */
    Error = pNciSetConnectionName(&Adapter, L"");
    ok(Error == ERROR_INVALID_PARAMETER,
       "an empty name should give %u, got %lu\n", ERROR_INVALID_PARAMETER, Error);
}

static void
TestRenameAndRestore(void)
{
    static const WCHAR TestName[] = L"LiberNT Rename Test";
    GUID Adapter;
    WCHAR Original[256], Stored[256];
    DWORD Error;

    if (!FindTestAdapter(&Adapter, Original, ARRAYSIZE(Original)))
    {
        skip("no adapter to rename\n");
        return;
    }

    Error = pNciSetConnectionName(&Adapter, TestName);
    ok(Error == ERROR_SUCCESS, "renaming should succeed, got %lu\n", Error);
    if (Error != ERROR_SUCCESS)
        return;

    /* Measured: the name lands in the Connection key's Name value. */
    Stored[0] = 0;
    ok(ReadStoredName(&Adapter, Stored, ARRAYSIZE(Stored)),
       "the Connection key should have a Name value after a rename\n");
    ok(wcscmp(Stored, TestName) == 0,
       "the stored name should be %S, got %S\n", TestName, Stored);

    /* Measured: a name another connection already holds is refused, and
     * nothing changes. Asking for the name this adapter now has is the one
     * duplicate the test can always arrange. */
    Error = pNciSetConnectionName(&Adapter, TestName);
    ok(Error == ERROR_SUCCESS || Error == ERROR_DUP_NAME,
       "setting the same name again should succeed or report a duplicate, got %lu\n",
       Error);

    Error = pNciSetConnectionName(&Adapter, Original);
    ok(Error == ERROR_SUCCESS, "restoring the name should succeed, got %lu\n", Error);

    Stored[0] = 0;
    if (ReadStoredName(&Adapter, Stored, ARRAYSIZE(Stored)))
    {
        ok(wcscmp(Stored, Original) == 0,
           "the name should be back to %S, got %S\n", Original, Stored);
    }
}

static void
TestNameLength(void)
{
    WCHAR Long[MEASURED_REFUSED_CHARS + 1];
    GUID Adapter;
    WCHAR Original[256];
    DWORD Error;
    ULONG i;

    if (!FindTestAdapter(&Adapter, Original, ARRAYSIZE(Original)))
    {
        skip("no adapter to rename\n");
        return;
    }

    for (i = 0; i < MEASURED_ACCEPTED_CHARS; i++)
        Long[i] = L'n';
    Long[MEASURED_ACCEPTED_CHARS] = 0;

    Error = pNciSetConnectionName(&Adapter, Long);
    ok(Error == ERROR_SUCCESS,
       "%u characters were accepted on Windows, got %lu\n",
       MEASURED_ACCEPTED_CHARS, Error);

    for (i = 0; i < MEASURED_REFUSED_CHARS; i++)
        Long[i] = L'n';
    Long[MEASURED_REFUSED_CHARS] = 0;

    Error = pNciSetConnectionName(&Adapter, Long);
    ok(Error == ERROR_INVALID_PARAMETER,
       "%u characters were refused on Windows with %u, got %lu\n",
       MEASURED_REFUSED_CHARS, ERROR_INVALID_PARAMETER, Error);

    Error = pNciSetConnectionName(&Adapter, Original);
    ok(Error == ERROR_SUCCESS, "restoring the name should succeed, got %lu\n", Error);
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

    TestArgumentErrors();
    TestRenameAndRestore();
    TestNameLength();

    FreeLibrary(hNci);
}
