/*
 * PROJECT:     Orosi Explorer
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Pieces every Start menu host shares
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#pragma once

#include <reactos/startplaces.h>

/* Registry home of the Start menu state; the recent-apps lists hang below it */
#define SM2_KEY             L"Software\\ReactOS\\StartMenu2"
#define SM2_RECENT_LINK_KEY L"Software\\ReactOS\\StartMenu2\\RecentApps\\Links"
#define SM2_RECENT_EXE_KEY  L"Software\\ReactOS\\StartMenu2\\RecentApps\\Executables"
#define SM2_COUNT_KEY       L"Software\\ReactOS\\StartMenu2\\RecentApps\\Counts"

/* Settings > Personalization > Start, in the values Windows 11 uses */
struct SMSTARTOPTIONS
{
    BOOL bRecentApps;       /* Start\ShowRecentList */
    BOOL bRecentFiles;      /* Explorer\Advanced\Start_TrackDocs */
    BOOL bTips;             /* Explorer\Advanced\Start_IrisRecommendations */
    BOOL bMostUsed;         /* Start\ShowFrequentList */
    DWORD dwPlaces;         /* bit per SMPLACE, from Start\VisiblePlaces */
};

VOID StartMenu_ReadOptions(SMSTARTOPTIONS *pOptions);
DWORD StartMenuUsage_GetCount(LPCWSTR pszPath);
VOID StartMenuUsage_AddCount(LPCWSTR pszPath);

enum SM2SHUTCMD
{
    SM2F_SHUTDOWN = 1,
    SM2F_RESTART,
    SM2F_LOGOFF,
    SM2F_LOCK,
    SM2F_SLEEP,
    SM2F_HIBERNATE
};

/* A string resource of explorer, for the power confirmation texts and the hosts */
struct SM2Str
{
    WCHAR sz[128];

    explicit SM2Str(UINT nId)
    {
        if (!LoadStringW(hExplorerInstance, nId, sz, _countof(sz)))
            sz[0] = UNICODE_NULL;
    }

    operator LPCWSTR() const { return sz; }
};

/* Usage recorder: when a program was last used, keyed by its normalized path */
BOOL StartMenuUsage_NormalizePath(LPCWSTR pszPath, CStringW &Path);
ULONGLONG StartMenuUsage_GetLastUsed(LPCWSTR pszKey, LPCWSTR pszPath);
VOID StartMenuUsage_SetLastUsed(LPCWSTR pszKey, LPCWSTR pszPath);
VOID StartMenuUsage_RecordWindow(IN HWND hWnd, IN BOOL bLaunch = FALSE);

/* Power commands (SM2SHUTCMD) with their policy and capability checks */
BOOL StartMenuPower_IsCommandAllowed(IN INT nCmd);
VOID StartMenuPower_DoCommand(IN HWND hwndOwner, IN INT nCmd);

/* Menu messages of a tracked shell context menu, for its owner-drawn and dynamic submenus */
LRESULT StartMenuShellMenu_HandleMessage(IN IContextMenu2 *pMenu2, IN IContextMenu3 *pMenu3,
                                         IN UINT uMsg, IN WPARAM wParam, IN LPARAM lParam, OUT BOOL &bHandled);
