/*
 * PROJECT:     ReactOS Task Manager
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Tray Icon.
 * COPYRIGHT:   Copyright 1999-2001 Brian Palmer <brianp@reactos.org>
 *              Copyright 2005 Klemens Friedl <frik85@reactos.at>
 */

#include "precomp.h"

static HICON
TrayIcon_GetProcessorUsageIcon(
    _In_ ULONG CpuUsage)
{
    /* The drawn CPU meter used a bitmap pair that was not Orosi art; the
     * Orosi delivery has no replacement yet (integration manifest,
     * "requiere diseño Orosi"), so the tray shows the application icon. */
    UNREFERENCED_PARAMETER(CpuUsage);
    return (HICON)LoadImageW(hInst, MAKEINTRESOURCEW(IDI_TASKMANAGER),
                             IMAGE_ICON, 16, 16, LR_DEFAULTCOLOR);
}

static BOOL
TrayIcon_Update(
    _In_ DWORD dwMessage)
{
    static WCHAR szMsg[64] = L"";

    NOTIFYICONDATAW nid;
    ULONG CpuUsage;
    HICON hIcon = NULL;
    BOOL  bRetVal;

    if (!*szMsg)
        LoadStringW(hInst, IDS_MSG_TRAYICONCPUUSAGE, szMsg, _countof(szMsg));

    ZeroMemory(&nid, sizeof(nid));

    CpuUsage = PerfDataGetProcessorUsage();
    hIcon = TrayIcon_GetProcessorUsageIcon(CpuUsage);

    nid.cbSize = sizeof(nid);
    nid.hWnd = hMainWnd;
    nid.uID = 0;
    nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    nid.uCallbackMessage = WM_ONTRAYICON;
    nid.hIcon = hIcon;

    StringCchPrintfW(nid.szTip, _countof(nid.szTip), szMsg, CpuUsage);

    bRetVal = Shell_NotifyIconW(dwMessage, &nid);

    if (hIcon)
        DestroyIcon(hIcon);

    return bRetVal;
}

BOOL TrayIcon_AddIcon(VOID)
{
    return TrayIcon_Update(NIM_ADD);
}

BOOL TrayIcon_RemoveIcon(VOID)
{
    NOTIFYICONDATAW nid;

    ZeroMemory(&nid, sizeof(nid));

    nid.cbSize = sizeof(nid);
    nid.hWnd = hMainWnd;
    nid.uID = 0;
    nid.uFlags = 0;
    nid.uCallbackMessage = WM_ONTRAYICON;

    return Shell_NotifyIconW(NIM_DELETE, &nid);
}

BOOL TrayIcon_UpdateIcon(VOID)
{
    return TrayIcon_Update(NIM_MODIFY);
}
