/*
 * Apply the local GPO User Registry.pol into a logged-on user's hive (GPO-2d).
 *
 * gpsvc applies Machine policy as LocalSystem, where HKEY_CURRENT_USER is
 * SYSTEM's own hive - so the User Registry.pol must be applied in the user's
 * context instead. winlogon calls ApplyLocalUserPolicy at logon with the user's
 * just-loaded profile root (PROFILEINFO.hProfile); that handle already IS the
 * user's hive, so no impersonation is needed. The PReg engine is the shared
 * clean-room library sdk/lib/preglib. Clean-room; see NODERIV in that library.
 */
#include "precomp.h"
#include "apply.hpp" /* PregApplyPolicy (sdk/lib/preglib) */

/* Read an entire file (cap 64 MB) into a process-heap buffer. S_OK with
 * *buf/*len on success; a missing or empty file is S_FALSE with *buf == NULL. */
static HRESULT ReadWholeFile(LPCWSTR path, BYTE **buf, SIZE_T *len)
{
    HANDLE h;
    LARGE_INTEGER size;
    BYTE *p;
    SIZE_T n, off;
    HRESULT hr = S_OK;

    *buf = NULL;
    *len = 0;

    h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                    FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE)
    {
        DWORD e = GetLastError();
        if (e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND)
            return S_FALSE;
        return HRESULT_FROM_WIN32(e);
    }

    if (!GetFileSizeEx(h, &size) || size.QuadPart > (64 * 1024 * 1024))
    {
        CloseHandle(h);
        return E_FAIL;
    }
    if (size.QuadPart == 0)
    {
        CloseHandle(h);
        return S_FALSE; /* empty file: nothing to apply */
    }

    n = (SIZE_T)size.QuadPart;
    p = (BYTE *)HeapAlloc(GetProcessHeap(), 0, n);
    if (!p)
    {
        CloseHandle(h);
        return E_OUTOFMEMORY;
    }

    off = 0;
    while (off < n)
    {
        DWORD got = 0;
        DWORD want = (n - off > 0x10000) ? 0x10000 : (DWORD)(n - off);
        if (!ReadFile(h, p + off, want, &got, NULL) || got == 0)
        {
            HeapFree(GetProcessHeap(), 0, p);
            CloseHandle(h);
            return E_FAIL;
        }
        off += got;
    }

    CloseHandle(h);
    *buf = p;
    *len = n;
    return hr;
}

/* Apply %SystemRoot%\System32\GroupPolicy\User\Registry.pol into hUserRoot (the
 * user's HKCU). Returns TRUE when applied or when there is no User policy file;
 * FALSE on a read/apply error. winlogon calls this at logon with the user's
 * loaded hive root (PROFILEINFO.hProfile); no impersonation is required. */
BOOL
WINAPI
ApplyLocalUserPolicy(IN HKEY hUserRoot)
{
    WCHAR path[MAX_PATH];
    UINT n;
    BYTE *buf = NULL;
    SIZE_T len = 0;
    HRESULT hr;

    if (hUserRoot == NULL)
        return FALSE;

    n = GetSystemWindowsDirectoryW(path, MAX_PATH);
    if (n == 0 || n >= MAX_PATH)
        return FALSE;
    if (FAILED(StringCchCatW(path, MAX_PATH,
                             L"\\System32\\GroupPolicy\\User\\Registry.pol")))
        return FALSE;

    hr = ReadWholeFile(path, &buf, &len);
    if (hr == S_FALSE)
        return TRUE; /* no user policy staged: nothing to do */
    if (FAILED(hr) || buf == NULL)
        return FALSE;

    hr = PregApplyPolicy(buf, len, hUserRoot);
    HeapFree(GetProcessHeap(), 0, buf);
    return SUCCEEDED(hr);
}
