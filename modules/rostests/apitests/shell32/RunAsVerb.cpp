/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     The runas and runasuser verbs in the context menu of a program
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "shelltest.h"
#include <shellutils.h>

/* Verb of every item QueryContextMenu inserted, in menu order */
static UINT CollectVerbs(IContextMenu *pcm, HMENU hMenu, UINT idFirst, WCHAR verbs[][64], UINT max)
{
    UINT count = 0;
    int i, n = GetMenuItemCount(hMenu);

    for (i = 0; i < n && count < max; i++)
    {
        UINT id = GetMenuItemID(hMenu, i);

        if (id == (UINT)-1 || id < idFirst)
            continue;
        verbs[count][0] = 0;
        if (SUCCEEDED(pcm->GetCommandString(id - idFirst, GCS_VERBW, NULL, (LPSTR)verbs[count], 64)))
            count++;
    }
    return count;
}

/* Menu text of the item whose verb is Verb */
static BOOL ItemText(IContextMenu *pcm, HMENU hMenu, UINT idFirst, PCWSTR Verb, PWSTR Text, int cch)
{
    int i, n = GetMenuItemCount(hMenu);

    for (i = 0; i < n; i++)
    {
        WCHAR verb[64] = L"";
        UINT id = GetMenuItemID(hMenu, i);

        if (id == (UINT)-1 || id < idFirst ||
            FAILED(pcm->GetCommandString(id - idFirst, GCS_VERBW, NULL, (LPSTR)verb, _countof(verb))) ||
            _wcsicmp(verb, Verb))
            continue;
        return GetMenuStringW(hMenu, id, Text, cch, MF_BYCOMMAND) > 0;
    }
    return FALSE;
}

static int FindVerb(WCHAR verbs[][64], UINT count, PCWSTR verb)
{
    for (UINT i = 0; i < count; i++)
    {
        if (!_wcsicmp(verbs[i], verb))
            return (int)i;
    }
    return -1;
}

static BOOL HasExefileVerb(PCWSTR verb)
{
    WCHAR key[64];
    HKEY hKey;

    wsprintfW(key, L"exefile\\shell\\%s", verb);
    if (RegOpenKeyExW(HKEY_CLASSES_ROOT, key, 0, KEY_READ, &hKey) != ERROR_SUCCESS)
        return FALSE;
    RegCloseKey(hKey);
    return TRUE;
}

START_TEST(RunAsVerb)
{
    WCHAR path[MAX_PATH], verbs[64][64];
    CComPtr<IShellFolder> psf;
    CComPtr<IContextMenu> pcm;
    PIDLIST_ABSOLUTE pidl = NULL;
    PCUITEMID_CHILD child;
    HMENU hMenu;
    UINT count;
    HRESULT hr;
    int runas, runasuser;

    CoInitialize(NULL);
    GetSystemDirectoryW(path, _countof(path));
    wcscat(path, L"\\notepad.exe");
    hr = SHParseDisplayName(path, NULL, &pidl, 0, NULL);
    ok_hex(hr, S_OK);
    if (FAILED(hr))
        goto out;
    hr = SHBindToParent(pidl, IID_PPV_ARG(IShellFolder, &psf), &child);
    ok_hex(hr, S_OK);
    if (FAILED(hr))
        goto out;
    hr = psf->GetUIObjectOf(NULL, 1, &child, IID_IContextMenu, NULL, (void **)&pcm);
    ok_hex(hr, S_OK);
    if (FAILED(hr))
        goto out;

    /* runas carries the shield bitmap; the items after it must still be inserted */
    hMenu = CreatePopupMenu();
    hr = pcm->QueryContextMenu(hMenu, 0, 1, 0x7fff, CMF_NORMAL | CMF_EXTENDEDVERBS);
    ok(SUCCEEDED(hr), "QueryContextMenu: 0x%08lx\n", hr);
    count = CollectVerbs(pcm, hMenu, 1, verbs, _countof(verbs));
    runas = FindVerb(verbs, count, L"runas");
    runasuser = FindVerb(verbs, count, L"runasuser");
    ok(FindVerb(verbs, count, L"open") >= 0, "no open verb among %u\n", count);
    ok(runas >= 0, "no runas verb among %u\n", count);
    if (HasExefileVerb(L"runasuser"))
    {
        ok(runasuser >= 0, "no runasuser verb with CMF_EXTENDEDVERBS among %u\n", count);
        ok(runasuser > runas, "runasuser at %d, not after runas at %d\n", runasuser, runas);
    }
    else if (runas >= 0 && runas + 1 >= (int)count)
    {
        skip("runas is the last verb and exefile has no runasuser: nothing after the shield to check\n");
    }
    {
        WCHAR openText[128], runasText[128];

        /* runas follows open on exefile; it must not reuse the "Open" text */
        if (ItemText(pcm, hMenu, 1, L"open", openText, _countof(openText)) &&
            ItemText(pcm, hMenu, 1, L"runas", runasText, _countof(runasText)))
        {
            ok(wcscmp(openText, runasText) != 0, "runas is labelled like open: %s\n", wine_dbgstr_w(runasText));
        }
    }
    DestroyMenu(hMenu);

    /* runasuser is an extended verb: only on Shift+right-click */
    hMenu = CreatePopupMenu();
    hr = pcm->QueryContextMenu(hMenu, 0, 1, 0x7fff, CMF_NORMAL);
    ok(SUCCEEDED(hr), "QueryContextMenu: 0x%08lx\n", hr);
    count = CollectVerbs(pcm, hMenu, 1, verbs, _countof(verbs));
    ok(FindVerb(verbs, count, L"runas") >= 0, "no runas verb without CMF_EXTENDEDVERBS\n");
    ok(FindVerb(verbs, count, L"runasuser") < 0, "runasuser shown without CMF_EXTENDEDVERBS\n");
    DestroyMenu(hMenu);

out:
    pcm.Release();
    psf.Release();
    ILFree(pidl);
    CoUninitialize();
}
