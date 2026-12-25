/*
 * PROJECT:     Orosi API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Test how often one shell change reaches one registration
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

// Needs a running shell at the same integrity level. Counts from Windows 11 26100.

#include "shelltest.h"

#define WM_NOTIFY_A (WM_APP + 1)
#define WM_NOTIFY_B (WM_APP + 2)

static INT s_cTotal, s_cShort, s_cOther;

static INT CountIds(LPCITEMIDLIST pidl)
{
    INT cIds = 0;
    for (; pidl && pidl->mkid.cb; pidl = ILGetNext(pidl))
        ++cIds;
    return cIds;
}

static LRESULT CALLBACK CountWndProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    if (uMsg != WM_NOTIFY_A && uMsg != WM_NOTIFY_B)
        return DefWindowProcW(hwnd, uMsg, wParam, lParam);

    PIDLIST_ABSOLUTE *ppidl;
    LONG lEvent;
    HANDLE hLock = SHChangeNotification_Lock((HANDLE)wParam, (DWORD)lParam, &ppidl, &lEvent);
    if (hLock)
    {
        INT cIds = CountIds(ppidl[0]);
        ++s_cTotal;
        if (cIds == 1)
            ++s_cShort; // the form directly below the desktop
        else if (cIds == 0)
            ++s_cOther;
        SHChangeNotification_Unlock(hLock);
    }
    return 0;
}

static void Send(LONG lEvent, PCWSTR pszPath, INT cExpected)
{
    s_cTotal = s_cShort = s_cOther = 0;
    SHChangeNotify(lEvent, SHCNF_PATHW | SHCNF_FLUSH, pszPath, NULL);

    // Up to 5 seconds for the expected messages, then a moment for surplus ones
    MSG msg;
    DWORD dwStart = GetTickCount(), dwWait = cExpected ? 5000 : 700;
    BOOL bDone = !cExpected;
    while (GetTickCount() - dwStart < dwWait)
    {
        if (!bDone && s_cTotal >= cExpected)
        {
            bDone = TRUE;
            dwStart = GetTickCount();
            dwWait = 700;
        }
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
            DispatchMessageW(&msg);
        MsgWaitForMultipleObjects(0, NULL, FALSE, 50, QS_ALLINPUT);
    }
}

START_TEST(SHChangeNotifyCount)
{
    if (!GetShellWindow())
    {
        skip("No shell is running\n");
        return;
    }
    CoInitialize(NULL);

    WNDCLASSW wc = { 0, CountWndProc };
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"SHChangeNotifyCount";
    RegisterClassW(&wc);
    HWND hwnd = CreateWindowW(wc.lpszClassName, L"", 0, 0, 0, 0, 0, NULL, NULL, wc.hInstance, NULL);

    WCHAR szDesktop[MAX_PATH], szItem[MAX_PATH], szTemp[MAX_PATH], szTempItem[MAX_PATH];
    SHGetFolderPathW(NULL, CSIDL_DESKTOPDIRECTORY, NULL, 0, szDesktop);
    PathCombineW(szItem, szDesktop, L"SHChangeNotifyCount.txt");
    GetTempPathW(_countof(szTemp), szTemp);
    PathAppendW(szTemp, L"SHChangeNotifyCount");
    CreateDirectoryW(szTemp, NULL);
    GetLongPathNameW(szTemp, szTemp, _countof(szTemp)); // a short name gives another PIDL
    PathCombineW(szTempItem, szTemp, L"item.txt");

    LPITEMIDLIST pidlDesktop = NULL;
    SHGetSpecialFolderLocation(NULL, CSIDL_DESKTOP, &pidlDesktop);
    LPITEMIDLIST pidlTemp = ILCreateFromPathW(szTemp);

    // A plain folder first: without it a missing delivery would look like a pass
    SHChangeNotifyEntry entries[2] = { { pidlTemp, FALSE }, { pidlTemp, FALSE } };
    const INT fSources = SHCNRF_ShellLevel | SHCNRF_NewDelivery;
    ULONG nID = SHChangeNotifyRegister(hwnd, fSources, SHCNE_ALLEVENTS, WM_NOTIFY_A, 1, entries);
    ok(nID != 0, "SHChangeNotifyRegister failed\n");
    Send(SHCNE_UPDATEITEM, szTempItem, 1);
    ok_int(s_cTotal, 1);
    SHChangeNotifyDeregister(nID);
    if (!s_cTotal)
    {
        skip("The shell does not deliver to this process\n");
        goto Cleanup;
    }

    // The same folder twice in one registration counts twice
    nID = SHChangeNotifyRegister(hwnd, fSources, SHCNE_ALLEVENTS, WM_NOTIFY_A, 2, entries);
    Send(SHCNE_UPDATEITEM, szTempItem, 2);
    ok_int(s_cTotal, 2);
    SHChangeNotifyDeregister(nID);

    // The desktop without subfolders: only the form directly below the desktop
    entries[0].pidl = pidlDesktop;
    nID = SHChangeNotifyRegister(hwnd, fSources, SHCNE_ALLEVENTS, WM_NOTIFY_A, 1, entries);
    Send(SHCNE_UPDATEITEM, szItem, 1);
    ok_int(s_cTotal, 1);
    ok_int(s_cShort, 1);
    Send(SHCNE_MKDIR, szDesktop, 0);
    ok_int(s_cTotal, 0);

    // A second registration gets its own message
    {
        ULONG nID2 = SHChangeNotifyRegister(hwnd, fSources, SHCNE_ALLEVENTS, WM_NOTIFY_B, 1, entries);
        Send(SHCNE_UPDATEITEM, szItem, 2);
        ok_int(s_cTotal, 2);
        SHChangeNotifyDeregister(nID2);
    }
    SHChangeNotifyDeregister(nID);

    // With subfolders: a new Desktop folder is reported once and not as the desktop itself
    entries[0].fRecursive = TRUE;
    nID = SHChangeNotifyRegister(hwnd, fSources, SHCNE_ALLEVENTS, WM_NOTIFY_A, 1, entries);
    Send(SHCNE_MKDIR, szDesktop, 1);
    ok_int(s_cTotal, 1);
    ok_int(s_cOther, 0);
    Send(SHCNE_UPDATEITEM, szItem, 2);
    ok_int(s_cShort, 1);
    ok(s_cTotal == 2 || s_cTotal == 3, "s_cTotal is %d\n", s_cTotal); // Win11 adds the user folder form
    SHChangeNotifyDeregister(nID);

Cleanup:
    ILFree(pidlTemp);
    ILFree(pidlDesktop);
    RemoveDirectoryW(szTemp);
    DestroyWindow(hwnd);
    CoUninitialize();
}
