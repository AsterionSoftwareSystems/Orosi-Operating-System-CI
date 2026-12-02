/*
 * PROJECT:     Trusted image list
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Images and COM classes the list never authorizes, whatever their signature
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 *
 * Header-only so the manifest parser and the list writer refuse the same set.
 */

#pragma once

#include <windef.h>
#include <wchar.h>

/* Never autoElevate or uiAccess: these act on caller-supplied INF, script, MSC, response file or command line */
static const WCHAR * const TilDeniedAutoElevateImages[] =
{
    L"cmstp.exe", L"cmd.exe", L"powershell.exe", L"powershell_ise.exe", L"pwsh.exe",
    L"wscript.exe", L"cscript.exe", L"mshta.exe", L"rundll32.exe", L"regsvr32.exe",
    L"mmc.exe", L"msiexec.exe", L"regedit.exe", L"reg.exe", L"regini.exe", L"wmic.exe",
    L"msbuild.exe", L"installutil.exe", L"regasm.exe", L"regsvcs.exe", L"infdefaultinstall.exe",
    L"forfiles.exe", L"odbcconf.exe", L"pcalua.exe", L"msdt.exe",
    /* launchers whose command line picks the code: a surrogate class, a .cpl, a process, a task, CHM script */
    L"dllhost.exe", L"control.exe", L"conhost.exe", L"runas.exe", L"schtasks.exe", L"at.exe",
    L"hh.exe", L"wsl.exe", L"bash.exe", L"wslhost.exe",
    /* installers and service control that act on a caller-named package, cab or service */
    L"wusa.exe", L"pkgmgr.exe", L"dism.exe", L"sc.exe",
    /* write a caller-named file from a caller-named source */
    L"certutil.exe", L"bitsadmin.exe",
};

/* Elevated, these hand a medium-IL caller process creation or caller-named file writes */
static const WCHAR * const TilDeniedComClasses[] =
{
    L"{3E5FC7F9-9A51-4367-9063-A120244FBEC7}",  /* CMSTPLUA, ICMLuaUtil::ShellExec */
    L"{D2E7041B-2927-42FB-8E9F-7CE93B6DC937}",  /* ColorDataProxy, launches a caller-steered image */
    L"{E9495B87-D950-4AB5-87A5-FF6D70BF3E90}",  /* FwCplLua, launches a caller-steered image */
    L"{3AD05575-8857-4850-9277-11B85BDB8E09}",  /* FileOperation, copies and deletes caller-named files */
};

/* Path or bare file name; the last component, without any ":stream" suffix, is compared */
static __inline BOOL TilIsDeniedAutoElevateImage(const WCHAR *Path)
{
    const WCHAR *Name = Path, *p;
    SIZE_T i, Length;

    for (p = Path; *p; p++)
    {
        if (*p == L'\\' || *p == L'/')
            Name = p + 1;
    }
    for (Length = 0; Name[Length] && Name[Length] != L':'; Length++)
        ;
    for (i = 0; i < sizeof(TilDeniedAutoElevateImages) / sizeof(TilDeniedAutoElevateImages[0]); i++)
    {
        if (wcslen(TilDeniedAutoElevateImages[i]) == Length && !_wcsnicmp(Name, TilDeniedAutoElevateImages[i], Length))
            return TRUE;
    }
    return FALSE;
}

static __inline BOOL TilIsDeniedComClass(const WCHAR *Clsid)
{
    SIZE_T i;

    for (i = 0; i < sizeof(TilDeniedComClasses) / sizeof(TilDeniedComClasses[0]); i++)
    {
        if (!_wcsicmp(Clsid, TilDeniedComClasses[i]))
            return TRUE;
    }
    return FALSE;
}

/* A double-NUL list of class ids */
static __inline BOOL TilHasDeniedComClass(const WCHAR *Clsids)
{
    const WCHAR *Item;

    for (Item = Clsids; Item && *Item; Item += wcslen(Item) + 1)
    {
        if (TilIsDeniedComClass(Item))
            return TRUE;
    }
    return FALSE;
}
