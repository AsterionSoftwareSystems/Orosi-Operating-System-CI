/*
 * PROJECT:     Orosi WinSock 2 API
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Categories of layered service providers and of the applications that may load them
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include <ws2_32.h>

#define NDEBUG
#include <debug.h>

#define APPID_CATALOG_KEY   L"System\\CurrentControlSet\\Services\\WinSock2\\Parameters\\AppId_Catalog"
#define APPID_NAME_LENGTH   (8 + 1 + 8 + 1)

typedef struct _PROVIDER_LOOKUP
{
    GUID ProviderId;
    BOOL Found;
} PROVIDER_LOOKUP, *PPROVIDER_LOOKUP;

static
BOOL
WSAAPI
ProviderLookupProc(
    _In_ PVOID EnumContext,
    _In_ PTCATALOG_ENTRY Entry)
{
    PPROVIDER_LOOKUP Lookup = EnumContext;

    Lookup->Found = IsEqualGUID(&Entry->ProtocolInfo.ProviderId, &Lookup->ProviderId);
    return !Lookup->Found;
}

/* No provider can carry a category yet (WSCSetProviderInfo), so a known one reports WSAEINVALIDPROVIDER */
static
INT
WspGetProviderInfo(
    _In_ LPGUID ProviderId,
    _In_ WSC_PROVIDER_INFO_TYPE InfoType,
    _In_opt_ PBYTE Info,
    _Inout_ size_t *InfoSize)
{
    PROVIDER_LOOKUP Lookup;
    PTCATALOG Catalog;
    BOOL BadSize;

    Lookup.ProviderId = *ProviderId;
    Lookup.Found = FALSE;
    Catalog = OpenInitializedCatalog();
    if (!Catalog)
        return WSAENOBUFS;
    WsTcEnumerateCatalogItems(Catalog, ProviderLookupProc, &Lookup);
    WsTcDelete(Catalog);

    if (!Lookup.Found)
        return WSANO_RECOVERY;
    if (InfoType == ProviderInfoAudit)
        return ERROR_CALL_NOT_IMPLEMENTED;
    if (InfoType != ProviderInfoLspCategories)
        return WSANO_RECOVERY;

    BadSize = !Info || *InfoSize != sizeof(DWORD);
    *InfoSize = sizeof(DWORD);
    return BadSize ? WSAEINVAL : WSAEINVALIDPROVIDER;
}

INT
WSPAPI
WSCGetProviderInfo(
    _In_ LPGUID lpProviderId,
    _In_ WSC_PROVIDER_INFO_TYPE InfoType,
    _Out_writes_bytes_to_opt_(*InfoSize, *InfoSize) PBYTE Info,
    _Inout_ size_t *InfoSize,
    _In_ DWORD Flags,
    _Out_opt_ LPINT lpErrno)
{
    INT ErrorCode = WSAEFAULT;

    UNREFERENCED_PARAMETER(Flags);

    if (lpProviderId && InfoSize)
        ErrorCode = WspGetProviderInfo(lpProviderId, InfoType, Info, InfoSize);
    if (lpErrno)
        *lpErrno = ErrorCode;
    return SOCKET_ERROR;
}

#ifdef _WIN64
/* There is one protocol catalog for 32-bit and 64-bit programs */
INT
WSPAPI
WSCGetProviderInfo32(
    _In_ LPGUID lpProviderId,
    _In_ WSC_PROVIDER_INFO_TYPE InfoType,
    _Out_writes_bytes_to_opt_(*InfoSize, *InfoSize) PBYTE Info,
    _Inout_ size_t *InfoSize,
    _In_ DWORD Flags,
    _Out_opt_ LPINT lpErrno)
{
    return WSCGetProviderInfo(lpProviderId, InfoType, Info, InfoSize, Flags, lpErrno);
}
#endif

static
BOOL
WspValueMatches(
    _In_ HKEY Key,
    _In_ PCWSTR ValueName,
    _In_opt_ PCWSTR Expected,
    _In_ BOOL IgnoreCase)
{
    PWSTR Value;
    DWORD Size = 0, Type;
    BOOL Match = FALSE;

    if (RegQueryValueExW(Key, ValueName, NULL, NULL, NULL, &Size) != ERROR_SUCCESS)
        return !Expected;
    if (!Expected)
        return FALSE;

    Value = HeapAlloc(WsSockHeap, HEAP_ZERO_MEMORY, Size + sizeof(WCHAR));
    if (!Value)
        return FALSE;
    if (RegQueryValueExW(Key, ValueName, NULL, &Type, (LPBYTE)Value, &Size) == ERROR_SUCCESS && Type == REG_SZ)
        Match = IgnoreCase ? !_wcsicmp(Value, Expected) : !wcscmp(Value, Expected);
    HeapFree(WsSockHeap, 0, Value);
    return Match;
}

/* The key name is only a hash, so an entry is found by its path and arguments */
static
LSTATUS
WspFindApplication(
    _In_ HKEY CatalogKey,
    _In_ PCWSTR Path,
    _In_opt_ PCWSTR Extra,
    _In_ REGSAM Access,
    _Out_writes_(MAX_PATH) PWSTR Name,
    _Out_ PHKEY AppKey)
{
    DWORD Index, Length;
    LSTATUS Error;

    for (Index = 0;; Index++)
    {
        Length = MAX_PATH;
        Error = RegEnumKeyExW(CatalogKey, Index, Name, &Length, NULL, NULL, NULL, NULL);
        if (Error != ERROR_SUCCESS)
            return Error == ERROR_NO_MORE_ITEMS ? ERROR_FILE_NOT_FOUND : Error;

        if (RegOpenKeyExW(CatalogKey, Name, 0, KEY_READ, AppKey) != ERROR_SUCCESS)
            continue;
        if (WspValueMatches(*AppKey, L"AppFullPath", Path, TRUE) && WspValueMatches(*AppKey, L"AppArgs", Extra, FALSE))
        {
            RegCloseKey(*AppKey);
            return RegOpenKeyExW(CatalogKey, Name, 0, Access, AppKey);
        }
        RegCloseKey(*AppKey);
    }
}

static
ULONG
WspHashString(
    _In_ PCWSTR String)
{
    ULONG Hash = 0;

    while (*String)
        Hash = Hash * 65599 + towupper(*String++);
    return Hash;
}

static
LSTATUS
WspCreateApplication(
    _In_ HKEY CatalogKey,
    _In_ PCWSTR Path,
    _In_opt_ PCWSTR Extra,
    _In_ DWORD Categories)
{
    WCHAR Name[APPID_NAME_LENGTH];
    ULONG Hash = WspHashString(Path);
    DWORD Disposition;
    LSTATUS Error;
    HKEY AppKey;

    /* Another application may own this name already */
    for (;; Hash++)
    {
        if (Extra)
            _snwprintf(Name, ARRAYSIZE(Name), L"%08lX-%08lX", Hash, WspHashString(Extra));
        else
            _snwprintf(Name, ARRAYSIZE(Name), L"%08lX", Hash);
        Error = RegCreateKeyExW(CatalogKey, Name, 0, NULL, 0, KEY_WRITE, NULL, &AppKey, &Disposition);
        if (Error != ERROR_SUCCESS)
            return Error;
        if (Disposition == REG_CREATED_NEW_KEY)
            break;
        RegCloseKey(AppKey);
    }

    Error = RegSetValueExW(AppKey, L"AppFullPath", 0, REG_SZ, (const BYTE *)Path, (wcslen(Path) + 1) * sizeof(WCHAR));
    if (Error == ERROR_SUCCESS && Extra)
        Error = RegSetValueExW(AppKey, L"AppArgs", 0, REG_SZ, (const BYTE *)Extra, (wcslen(Extra) + 1) * sizeof(WCHAR));
    if (Error == ERROR_SUCCESS)
        Error = RegSetValueExW(AppKey, L"PermittedLspCategories", 0, REG_DWORD, (const BYTE *)&Categories, sizeof(Categories));
    RegCloseKey(AppKey);
    if (Error != ERROR_SUCCESS)
        RegDeleteKeyW(CatalogKey, Name);
    return Error;
}

/* Windows expands variables in the path, and reads it up to its end whatever length is given */
static
PWSTR
WspExpandPath(
    _In_ PCWSTR Path)
{
    DWORD Length = ExpandEnvironmentStringsW(Path, NULL, 0);
    PWSTR Expanded;

    Expanded = HeapAlloc(WsSockHeap, 0, (SIZE_T)Length * sizeof(WCHAR));
    if (Expanded && !ExpandEnvironmentStringsW(Path, Expanded, Length))
    {
        HeapFree(WsSockHeap, 0, Expanded);
        Expanded = NULL;
    }
    return Expanded;
}

static
LSTATUS
WspQueryCategories(
    _In_ HKEY AppKey,
    _Out_ PDWORD Categories)
{
    DWORD Size = sizeof(*Categories), Type;
    LSTATUS Error;

    Error = RegQueryValueExW(AppKey, L"PermittedLspCategories", NULL, &Type, (LPBYTE)Categories, &Size);
    if (Error == ERROR_SUCCESS && (Type != REG_DWORD || Size != sizeof(*Categories)))
        Error = ERROR_INVALID_DATA;
    return Error;
}

INT
WSPAPI
WSCGetApplicationCategory(
    _In_reads_(PathLength) LPCWSTR Path,
    _In_ DWORD PathLength,
    _In_reads_opt_(ExtraLength) LPCWSTR Extra,
    _In_ DWORD ExtraLength,
    _Out_ DWORD *pPermittedLspCategories,
    _Out_opt_ LPINT lpErrno)
{
    PWSTR AppPath = NULL;
    WCHAR Name[MAX_PATH];
    HKEY CatalogKey, AppKey;
    LSTATUS Error = WSAEINVAL;

    if (!Path || !PathLength || !pPermittedLspCategories)
        goto Quit;

    if (!ExtraLength)
    {
        Extra = NULL;
    }
    else if (!Extra)
    {
        Error = ERROR_INVALID_PARAMETER;
        goto Quit;
    }

    AppPath = WspExpandPath(Path);
    if (!AppPath)
    {
        Error = WSAENOBUFS;
        goto Quit;
    }

    Error = RegOpenKeyExW(HKEY_LOCAL_MACHINE, APPID_CATALOG_KEY, 0, KEY_READ, &CatalogKey);
    if (Error == ERROR_SUCCESS)
    {
        Error = WspFindApplication(CatalogKey, AppPath, Extra, KEY_READ, Name, &AppKey);
        RegCloseKey(CatalogKey);
    }
    if (Error == ERROR_SUCCESS)
    {
        Error = WspQueryCategories(AppKey, pPermittedLspCategories);
        RegCloseKey(AppKey);
    }
    if (Error == ERROR_FILE_NOT_FOUND)
        Error = WSASERVICE_NOT_FOUND;

Quit:
    if (AppPath)
        HeapFree(WsSockHeap, 0, AppPath);
    if (Error == ERROR_SUCCESS)
        return ERROR_SUCCESS;
    if (lpErrno)
        *lpErrno = Error;
    return SOCKET_ERROR;
}

INT
WSPAPI
WSCSetApplicationCategory(
    _In_reads_(PathLength) LPCWSTR Path,
    _In_ DWORD PathLength,
    _In_reads_opt_(ExtraLength) LPCWSTR Extra,
    _In_ DWORD ExtraLength,
    _In_ DWORD PermittedLspCategories,
    _Out_opt_ DWORD *pPrevPermLspCat,
    _Out_opt_ LPINT lpErrno)
{
    PWSTR AppPath = NULL;
    WCHAR Name[MAX_PATH];
    HKEY CatalogKey, AppKey;
    DWORD Previous = 0;
    LSTATUS Error = WSAEINVAL;

    if (!Path || !PathLength)
        goto Quit;

    if (!ExtraLength)
    {
        Extra = NULL;
    }
    else if (!Extra)
    {
        Error = ERROR_INVALID_PARAMETER;
        goto Quit;
    }

    AppPath = WspExpandPath(Path);
    if (!AppPath)
    {
        Error = WSAENOBUFS;
        goto Quit;
    }

    Error = RegCreateKeyExW(HKEY_LOCAL_MACHINE, APPID_CATALOG_KEY, 0, NULL, 0, KEY_READ | KEY_WRITE, NULL, &CatalogKey, NULL);
    if (Error != ERROR_SUCCESS)
        goto Quit;

    Error = WspFindApplication(CatalogKey, AppPath, Extra, KEY_READ | KEY_WRITE, Name, &AppKey);
    if (Error == ERROR_SUCCESS)
    {
        if (WspQueryCategories(AppKey, &Previous) != ERROR_SUCCESS)
            Previous = 0;
        if (PermittedLspCategories)
        {
            /* New categories are added to the old ones */
            PermittedLspCategories |= Previous;
            Error = RegSetValueExW(AppKey, L"PermittedLspCategories", 0, REG_DWORD,
                                   (const BYTE *)&PermittedLspCategories, sizeof(PermittedLspCategories));
        }
        RegCloseKey(AppKey);
        if (!PermittedLspCategories)
            Error = RegDeleteKeyW(CatalogKey, Name);
    }
    else if (Error == ERROR_FILE_NOT_FOUND)
    {
        Error = PermittedLspCategories ? WspCreateApplication(CatalogKey, AppPath, Extra, PermittedLspCategories)
                                       : ERROR_SUCCESS;
    }
    RegCloseKey(CatalogKey);

    if (Error == ERROR_SUCCESS && pPrevPermLspCat)
        *pPrevPermLspCat = Previous;

Quit:
    if (AppPath)
        HeapFree(WsSockHeap, 0, AppPath);
    if (Error == ERROR_SUCCESS)
        return ERROR_SUCCESS;
    if (lpErrno)
        *lpErrno = Error;
    return SOCKET_ERROR;
}
