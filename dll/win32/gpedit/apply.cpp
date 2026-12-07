/*
 * Apply a local GPO's Registry.pol to the registry. Clean-room from
 * [MS-GPREG] section 3.2.5.1 only; no Microsoft, ReactOS or Wine source.
 */

#include "precomp.h" /* windows.h (winreg/winnls: Reg*, CompareStringW, NORM_IGNORECASE, CSTR_EQUAL) */
#include "apply.hpp"
#include "pol.hpp"
#include <wchar.h>

/* Case-insensitive compare of a NUL-terminated UTF-16 string to an ASCII literal. */
static bool EqualsI(LPCWSTR s, const WCHAR *lit)
{
    return CompareStringW(LOCALE_INVARIANT, NORM_IGNORECASE, s, -1, lit, -1) == CSTR_EQUAL;
}

/* True when `s` begins with the ASCII prefix `pfx` (case-insensitive); on true,
 * `*rest` points at the remainder of `s`. */
static bool StartsWithI(LPCWSTR s, const WCHAR *pfx, LPCWSTR *rest)
{
    SIZE_T n = wcslen(pfx);
    if (CompareStringW(LOCALE_INVARIANT, NORM_IGNORECASE, s, (int)n, pfx, (int)n) != CSTR_EQUAL)
        return false;
    *rest = s + n;
    return true;
}

/* Delete every value directly under `key`. */
static void DeleteAllValues(HKEY key)
{
    for (;;)
    {
        WCHAR name[260];
        DWORD len = 260;
        /* Always enumerate index 0: deleting shifts the rest down. */
        LONG rc = RegEnumValueW(key, 0, name, &len, NULL, NULL, NULL, NULL);
        if (rc != ERROR_SUCCESS)
            break;
        if (RegDeleteValueW(key, name) != ERROR_SUCCESS)
            break;
    }
}

/* Delete each ';'-separated token from a REG_SZ DataValue, calling `del(token)`. */
static void ForEachSemicolonToken(const BYTE *data, DWORD size, void (*del)(HKEY, LPCWSTR),
                                  HKEY key)
{
    /* `data` is UTF-16; copy to a mutable, NUL-terminated buffer. */
    SIZE_T chars = size / sizeof(WCHAR);
    WCHAR *buf = (WCHAR *)HeapAlloc(GetProcessHeap(), 0, (chars + 1) * sizeof(WCHAR));
    if (!buf)
        return;
    for (SIZE_T i = 0; i < chars; ++i)
        buf[i] = ((const WCHAR *)data)[i];
    buf[chars] = L'\0';
    WCHAR *start = buf;
    for (WCHAR *p = buf;; ++p)
    {
        if (*p == L';' || *p == L'\0')
        {
            WCHAR save = *p;
            *p = L'\0';
            if (*start)
                del(key, start);
            start = p + 1;
            if (save == L'\0')
                break;
        }
    }
    HeapFree(GetProcessHeap(), 0, buf);
}

static void DelOneValue(HKEY key, LPCWSTR name) { RegDeleteValueW(key, name); }
static void DelOneSubkey(HKEY key, LPCWSTR name) { RegDeleteTreeW(key, name); }

struct ApplyCtx
{
    HKEY root;
};

static HRESULT CALLBACK ApplyVisit(const POL_ENTRY *e, PVOID ctx)
{
    HKEY root = ((ApplyCtx *)ctx)->root;
    HKEY key = NULL;
    /* Create the key (additive); a failure to open means we skip this
     * instruction, as the spec ignores individual write errors. */
    if (RegCreateKeyExW(root, e->KeyPath, 0, NULL, REG_OPTION_NON_VOLATILE, KEY_ALL_ACCESS,
                        NULL, &key, NULL) != ERROR_SUCCESS)
        return S_OK;

    LPCWSTR rest = NULL;
    if (EqualsI(e->ValueName, L"**DeleteValues"))
    {
        ForEachSemicolonToken(e->Data, e->Size, DelOneValue, key);
    }
    else if (EqualsI(e->ValueName, L"**DeleteKeys"))
    {
        ForEachSemicolonToken(e->Data, e->Size, DelOneSubkey, key);
    }
    else if (EqualsI(e->ValueName, L"**DelVals.") || EqualsI(e->ValueName, L"**DelVals"))
    {
        DeleteAllValues(key);
    }
    else if (StartsWithI(e->ValueName, L"**Del.", &rest))
    {
        RegDeleteValueW(key, rest);
    }
    else if (StartsWithI(e->ValueName, L"**soft.", &rest))
    {
        DWORD exists = 0;
        if (RegQueryValueExW(key, rest, NULL, NULL, NULL, &exists) != ERROR_SUCCESS)
            RegSetValueExW(key, rest, 0, e->Type, e->Data, e->Size);
    }
    else if (EqualsI(e->ValueName, L"**SecureKey"))
    {
        /* [MS-GPREG] 3.2.5.1: 1 secures the key (admins/system full, users RO),
         * other values reset it. The security-descriptor build is deferred; the
         * directive is recognized so it is never written as a literal value. */
    }
    else
    {
        RegSetValueExW(key, e->ValueName, 0, e->Type, e->Data, e->Size);
    }

    RegCloseKey(key);
    return S_OK;
}

HRESULT WINAPI ApplyLocalPolicy(const BYTE *pol, SIZE_T len, HKEY root)
{
    if (!root)
        return E_INVALIDARG;
    ApplyCtx ctx = {root};
    return PolParse(pol, len, ApplyVisit, &ctx);
}
