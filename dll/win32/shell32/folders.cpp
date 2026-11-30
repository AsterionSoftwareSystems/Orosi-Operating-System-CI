/*
 *    Copyright 1997    Marcus Meissner
 *    Copyright 1998    Juergen Schmied
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
 */

#include "precomp.h"

WCHAR swShell32Name[MAX_PATH];

DWORD NumIconOverlayHandlers = 0;
IShellIconOverlayIdentifier ** Handlers = NULL;

static void InitIconOverlays(void)
{
    HKEY hKey;
    DWORD dwIndex, dwResult, dwSize;
    WCHAR szName[MAX_PATH];
    WCHAR szValue[100];
    CLSID clsid;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Explorer\\ShellIconOverlayIdentifiers", 0, KEY_READ, &hKey) != ERROR_SUCCESS)
        return;

    if (RegQueryInfoKeyW(hKey, NULL, NULL, NULL, &dwResult, NULL, NULL, NULL, NULL, NULL, NULL, NULL) != ERROR_SUCCESS)
    {
        RegCloseKey(hKey);
        return;
    }

    Handlers = (IShellIconOverlayIdentifier **)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, dwResult * sizeof(IShellIconOverlayIdentifier*));
    if (!Handlers)
    {
        RegCloseKey(hKey);
        return;
    }

    dwIndex = 0;

    CoInitialize(0);

    do
    {
        dwSize = sizeof(szName) / sizeof(WCHAR);
        dwResult = RegEnumKeyExW(hKey, dwIndex, szName, &dwSize, NULL, NULL, NULL, NULL);

        if (dwResult == ERROR_NO_MORE_ITEMS)
            break;

        if (dwResult == ERROR_SUCCESS)
        {
            dwSize = sizeof(szValue) / sizeof(WCHAR);
            if (RegGetValueW(hKey, szName, NULL, RRF_RT_REG_SZ, NULL, szValue, &dwSize) == ERROR_SUCCESS)
            {
                CComPtr<IShellIconOverlayIdentifier> Overlay;

                CLSIDFromString(szValue, &clsid);
                dwResult = CoCreateInstance(clsid, NULL, CLSCTX_INPROC_SERVER, IID_PPV_ARG(IShellIconOverlayIdentifier, &Overlay));
                if (dwResult == S_OK)
                {
                    Handlers[NumIconOverlayHandlers] = Overlay.Detach();
                    NumIconOverlayHandlers++;
                }
            }
        }

        dwIndex++;

    } while(1);

    RegCloseKey(hKey);
}

BOOL GetIconOverlay(LPCITEMIDLIST pidl, WCHAR * wTemp, int* pIndex);

/* An .exe whose manifest asks for requireAdministrator gets the shield overlay, as on Windows.
 * The overlay is asked for every painted item, so the answer is cached per path, size and
 * last-write time, and files that would be recalled from offline storage are not opened. */
#define SHIELD_CACHE_SIZE 256

typedef struct _SHIELD_CACHE_ENTRY
{
    WCHAR Path[MAX_PATH];
    FILETIME LastWrite;
    ULONGLONG Size;
    DWORD Tick;
    BOOL RequiresAdmin;
} SHIELD_CACHE_ENTRY;

static SHIELD_CACHE_ENTRY s_ShieldCache[SHIELD_CACHE_SIZE];
static DWORD s_ShieldTick;
extern CRITICAL_SECTION SHELL32_ShieldCS;
static CRITICAL_SECTION_DEBUG s_ShieldCSDebug =
{
    0, 0, &SHELL32_ShieldCS,
    { &s_ShieldCSDebug.ProcessLocksList, &s_ShieldCSDebug.ProcessLocksList },
      0, 0, { (DWORD_PTR)(__FILE__ ": SHELL32_ShieldCS") }
};
CRITICAL_SECTION SHELL32_ShieldCS = { &s_ShieldCSDebug, -1, 0, 0, 0, 0 };

static BOOL ManifestRequiresAdmin(const char *pData, DWORD cb)
{
    static const char *Values[] = { "level=\"requireAdministrator\"", "level='requireAdministrator'" };

    for (SIZE_T v = 0; v < _countof(Values); v++)
    {
        SIZE_T cch = strlen(Values[v]);
        for (DWORD i = 0; i + cch <= cb; i++)
        {
            if (!memcmp(pData + i, Values[v], cch))
                return TRUE;
        }
    }
    return FALSE;
}

static BOOL SHELL32_ExeRequiresAdmin(IShellFolder *psf, PCUITEMID_CHILD pidl)
{
    STRRET str;
    WCHAR szPath[MAX_PATH];
    WIN32_FILE_ATTRIBUTE_DATA Info;
    ULONGLONG Size;
    HMODULE hMod;
    HRSRC hRes;
    BOOL bAdmin = FALSE;
    UINT i, iSlot = 0;

    if (FAILED(psf->GetDisplayNameOf(pidl, SHGDN_FORPARSING, &str)) ||
        FAILED(StrRetToBufW(&str, pidl, szPath, _countof(szPath))) ||
        _wcsicmp(PathFindExtensionW(szPath), L".exe") != 0 ||
        !GetFileAttributesExW(szPath, GetFileExInfoStandard, &Info) ||
        (Info.dwFileAttributes & (FILE_ATTRIBUTE_OFFLINE | FILE_ATTRIBUTE_RECALL_ON_OPEN |
                                  FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS | FILE_ATTRIBUTE_DIRECTORY)))
    {
        return FALSE;
    }
    Size = ((ULONGLONG)Info.nFileSizeHigh << 32) | Info.nFileSizeLow;

    EnterCriticalSection(&SHELL32_ShieldCS);
    for (i = 0; i < SHIELD_CACHE_SIZE; i++)
    {
        SHIELD_CACHE_ENTRY *e = &s_ShieldCache[i];
        if (e->Path[0] && !_wcsicmp(e->Path, szPath) && e->Size == Size &&
            !CompareFileTime(&e->LastWrite, &Info.ftLastWriteTime))
        {
            e->Tick = ++s_ShieldTick;
            bAdmin = e->RequiresAdmin;
            LeaveCriticalSection(&SHELL32_ShieldCS);
            return bAdmin;
        }
    }
    LeaveCriticalSection(&SHELL32_ShieldCS);

    /* Not cached: read the manifest outside the lock (mapped as data only) */
    /* A file that cannot be mapped (not PE, locked) is cached as "no shield" too */
    hMod = LoadLibraryExW(szPath, NULL, LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_IMAGE_RESOURCE);
    hRes = hMod ? FindResourceW(hMod, MAKEINTRESOURCEW(1), RT_MANIFEST) : NULL;
    if (hRes)
    {
        DWORD cb = SizeofResource(hMod, hRes);
        HGLOBAL hGlob = LoadResource(hMod, hRes);
        const char *pData = hGlob ? (const char *)LockResource(hGlob) : NULL;
        /* UTF-8 manifests only; UTF-16 ones are rare and not recognised yet */
        if (pData && cb)
            bAdmin = ManifestRequiresAdmin(pData, cb);
    }
    if (hMod)
        FreeLibrary(hMod);

    EnterCriticalSection(&SHELL32_ShieldCS);
    for (i = 1; i < SHIELD_CACHE_SIZE; i++)
    {
        if (s_ShieldCache[i].Tick < s_ShieldCache[iSlot].Tick)
            iSlot = i;
    }
    StringCchCopyW(s_ShieldCache[iSlot].Path, MAX_PATH, szPath);
    s_ShieldCache[iSlot].LastWrite = Info.ftLastWriteTime;
    s_ShieldCache[iSlot].Size = Size;
    s_ShieldCache[iSlot].Tick = ++s_ShieldTick;
    s_ShieldCache[iSlot].RequiresAdmin = bAdmin;
    LeaveCriticalSection(&SHELL32_ShieldCS);
    return bAdmin;
}

HRESULT SHELL32_GetItemOverlay(IShellFolder *psf, PCIDLIST_ABSOLUTE pidlFolder, PCUITEMID_CHILD pidl, int *pIndex, BOOL bIconIndex)
{
    WCHAR szOverlay[MAX_PATH];
    int iOverlayIcon = 0;
    INT iImage = -1;

    if (!psf || !pidl || !pIndex)
        return E_INVALIDARG;

    if (!Handlers)
        InitIconOverlays();
    if (*pIndex == (int)0xFFFFEEEE && NumIconOverlayHandlers)
        return E_PENDING;

    if (pidlFolder)
    {
        CComHeapPtr<ITEMIDLIST> pidlFull(ILCombine(pidlFolder, pidl));
        if (pidlFull && GetIconOverlay(pidlFull, szOverlay, &iOverlayIcon))
            iImage = SHGetIconOverlayIndexW(szOverlay, iOverlayIcon);
    }

    if (iImage < 0)
    {
        SFGAOF attrs = SFGAO_LINK | SFGAO_SHARE;
        if (SUCCEEDED(psf->GetAttributesOf(1, &pidl, &attrs)))
        {
            if (attrs & SFGAO_LINK)
                iImage = SHGetIconOverlayIndexW(NULL, 0x0FFFFFFE);
            else if (attrs & SFGAO_SHARE)
                iImage = SHGetIconOverlayIndexW(NULL, 0x0FFFFFFF);
            else if (SHELL32_ExeRequiresAdmin(psf, pidl))
                iImage = SHGetIconOverlayIndexW(NULL, 0x0FFFFFFD);
        }
    }

    if (iImage < 0)
        return S_FALSE;

    *pIndex = bIconIndex ? iImage : SIC_GetOverlaySlot(iImage);
    return S_OK;
}

BOOL
GetIconOverlay(LPCITEMIDLIST pidl, WCHAR * wTemp, int* pIndex)
{
    DWORD Index;
    HRESULT hResult;
    int Priority;
    int HighestPriority;
    ULONG IconIndex;
    ULONG Flags;
    WCHAR szPath[MAX_PATH];

    if(!SHGetPathFromIDListW(pidl, szPath))
        return FALSE;

    if (!Handlers)
        InitIconOverlays();

    HighestPriority = 101;
    IconIndex = NumIconOverlayHandlers;
    for(Index = 0; Index < NumIconOverlayHandlers; Index++)
    {
        hResult = Handlers[Index]->IsMemberOf(szPath, SFGAO_FILESYSTEM);
        if (hResult == S_OK)
        {
            hResult = Handlers[Index]->GetPriority(&Priority);
            if (hResult == S_OK)
            {
                if (Priority < HighestPriority)
                {
                    HighestPriority = Priority;
                    IconIndex = Index;
                }
            }
        }
    }

    if (IconIndex == NumIconOverlayHandlers)
        return FALSE;

    hResult = Handlers[IconIndex]->GetOverlayInfo(wTemp, MAX_PATH, pIndex, &Flags);

    if (hResult == S_OK)
        return TRUE;
    else
        return FALSE;
}
