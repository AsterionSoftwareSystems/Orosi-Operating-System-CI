/*
 * PROJECT:     Orosi API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     RemoveMenu and DeleteMenu drop the menu's hold on a submenu, so destroying the tree frees every menu
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "precomp.h"

static DWORD UserObjects(void)
{
    return GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS);
}

static void BuildTree(HMENU *phBar, HMENU *phPopup, HMENU *phSub)
{
    *phBar = CreateMenu();
    *phPopup = CreatePopupMenu();
    *phSub = CreatePopupMenu();
    ok(*phBar && *phPopup && *phSub, "CreateMenu failed\n");
    AppendMenuW(*phSub, MF_STRING, 1, L"Item");
    AppendMenuW(*phPopup, MF_POPUP, (UINT_PTR)*phSub, L"Sub");
    AppendMenuW(*phBar, MF_POPUP, (UINT_PTR)*phPopup, L"Popup");
}

static void TestRemoveThenDestroy(void)
{
    HMENU hBar, hPopup, hSub;
    DWORD dwBefore;
    int i;

    dwBefore = UserObjects();
    for (i = 0; i < 20; i++)
    {
        BuildTree(&hBar, &hPopup, &hSub);
        ok(RemoveMenu(hBar, 0, MF_BYPOSITION), "RemoveMenu failed\n");
        ok(IsMenu(hPopup), "RemoveMenu destroyed the popup\n");
        ok(GetSubMenu(hPopup, 0) == hSub, "the removed popup lost its submenu\n");
        ok(DestroyMenu(hBar), "DestroyMenu(bar) failed\n");
        ok(IsMenu(hPopup), "destroying the bar destroyed the removed popup\n");
        ok(DestroyMenu(hPopup), "DestroyMenu(popup) failed\n");
        ok(!IsMenu(hSub), "the submenu of a destroyed popup is still a menu\n");
    }
    ok(UserObjects() == dwBefore, "RemoveMenu + DestroyMenu leaked %ld USER objects\n",
       (LONG)(UserObjects() - dwBefore));
}

static void TestDeleteMenu(void)
{
    HMENU hBar, hPopup, hSub;
    DWORD dwBefore;
    int i;

    dwBefore = UserObjects();
    for (i = 0; i < 20; i++)
    {
        BuildTree(&hBar, &hPopup, &hSub);
        ok(DeleteMenu(hBar, 0, MF_BYPOSITION), "DeleteMenu failed\n");
        ok(!IsMenu(hPopup), "DeleteMenu left the popup alive\n");
        ok(!IsMenu(hSub), "DeleteMenu left the nested submenu alive\n");
        ok(DestroyMenu(hBar), "DestroyMenu(bar) failed\n");
    }
    ok(UserObjects() == dwBefore, "DeleteMenu leaked %ld USER objects\n",
       (LONG)(UserObjects() - dwBefore));
}

static void TestRemovedSubmenuReinserted(void)
{
    HMENU hBar, hPopup, hSub, hOther;
    DWORD dwBefore;

    dwBefore = UserObjects();
    BuildTree(&hBar, &hPopup, &hSub);
    hOther = CreateMenu();
    ok(RemoveMenu(hBar, 0, MF_BYPOSITION), "RemoveMenu failed\n");
    ok(AppendMenuW(hOther, MF_POPUP, (UINT_PTR)hPopup, L"Again"), "reinserting the removed popup failed\n");
    ok(DestroyMenu(hBar), "DestroyMenu(bar) failed\n");
    ok(IsMenu(hPopup), "the reinserted popup was destroyed with its old parent\n");
    ok(DestroyMenu(hOther), "DestroyMenu(other) failed\n");
    ok(!IsMenu(hPopup), "the reinserted popup outlived its new parent\n");
    ok(!IsMenu(hSub), "the nested submenu outlived its tree\n");
    ok(UserObjects() == dwBefore, "reinsertion leaked %ld USER objects\n",
       (LONG)(UserObjects() - dwBefore));
}

static void TestSystemMenuCopies(void)
{
    HMENU hSys, hSub;
    HWND hwnd;
    DWORD dwBefore;
    int i;

    hwnd = CreateWindowW(L"STATIC", L"t", WS_OVERLAPPEDWINDOW, 0, 0, 100, 100, NULL, NULL, NULL, NULL);
    ok(hwnd != NULL, "CreateWindow failed\n");
    if (!hwnd)
        return;

    dwBefore = UserObjects();
    for (i = 0; i < 20; i++)
    {
        hSys = GetSystemMenu(hwnd, FALSE);
        ok(hSys != NULL, "GetSystemMenu failed\n");
        hSub = CreatePopupMenu();
        AppendMenuW(hSub, MF_STRING, 1, L"Item");
        AppendMenuW(hSys, MF_POPUP, (UINT_PTR)hSub, L"Sub");
        GetSystemMenu(hwnd, TRUE);
    }
    DestroyWindow(hwnd);
    ok(UserObjects() == dwBefore, "system menu copies leaked %ld USER objects\n", (LONG)(UserObjects() - dwBefore));
}

START_TEST(MenuRemoveRef)
{
    TestRemoveThenDestroy();
    TestDeleteMenu();
    TestRemovedSubmenuReinserted();
    TestSystemMenuCopies();
}
