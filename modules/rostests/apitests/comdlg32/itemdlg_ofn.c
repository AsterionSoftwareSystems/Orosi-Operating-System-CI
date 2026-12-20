/*
 * PROJECT:     Orosi API tests
 * LICENSE:     GPL-3.0-or-later
 * PURPOSE:     The OPENFILENAME result layout of the Common Item Dialog, and a live multi-select Open
 */

#include <apitest.h>
#include <windows.h>
#include <commdlg.h>
#include <commctrl.h>
#include <dlgs.h>
#include <shlwapi.h>
#include <stdlib.h>
#include "../../../../dll/win32/comdlg32/itemdlg_result.h"

static void test_layout(void)
{
    const WCHAR *one[] = { L"C:\\dir\\a.txt" };
    const WCHAR *two[] = { L"C:\\dir\\a.txt", L"C:\\dir\\b.txt" };
    const WCHAR *root[] = { L"C:\\a.txt", L"C:\\b.txt" };
    static const WCHAR two_explorer[] = L"C:\\dir\0a.txt\0b.txt\0";
    static const WCHAR root_explorer[] = L"C:\\\0a.txt\0b.txt\0";
    OPENFILENAMEW ofn;
    WCHAR title[32], *text;
    UINT n;

    /* one path: the path itself, the offsets of its name and extension, the title */
    n = itemdlg_result_format(one, 1, TRUE, &text);
    ok(n == 13, "one: %u\n", n);
    ok(text && !wcscmp(text, L"C:\\dir\\a.txt"), "one: text\n");
    memset(&ofn, 0, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.lpstrFile = text;
    ofn.lpstrFileTitle = title;
    ofn.nMaxFileTitle = ARRAY_SIZE(title);
    ofn.lpstrDefExt = L"txt";
    ofn.Flags = OFN_EXPLORER | OFN_READONLY;
    itemdlg_result_offsets(&ofn, 1, TRUE);
    ok(ofn.nFileOffset == 7, "one: offset %u\n", ofn.nFileOffset);
    ok(ofn.nFileExtension == 9, "one: extension %u\n", ofn.nFileExtension);
    ok(!wcscmp(title, L"a.txt"), "one: title\n");
    ok(!(ofn.Flags & (OFN_READONLY | OFN_EXTENSIONDIFFERENT)), "one: flags %#lx\n", ofn.Flags);
    ofn.lpstrDefExt = L"reg";
    itemdlg_result_offsets(&ofn, 1, TRUE);
    ok((ofn.Flags & OFN_EXTENSIONDIFFERENT) != 0, "one: extension differs\n");
    free(text);

    /* two paths, explorer layout: the folder, the names, a double NUL; nFileOffset is the first name */
    n = itemdlg_result_format(two, 2, TRUE, &text);
    ok(n == ARRAY_SIZE(two_explorer), "two: %u\n", n);
    ok(text && !memcmp(text, two_explorer, sizeof(two_explorer)), "two: text\n");
    ofn.lpstrFile = text;
    title[0] = 'x';
    title[1] = 0;
    itemdlg_result_offsets(&ofn, 2, TRUE);
    ok(ofn.nFileOffset == 7, "two: offset %u\n", ofn.nFileOffset);
    ok(ofn.nFileExtension == 0, "two: extension %u\n", ofn.nFileExtension);
    ok(!wcscmp(title, L"x"), "two: the title stays\n");
    free(text);

    /* the root folder keeps its backslash */
    n = itemdlg_result_format(root, 2, TRUE, &text);
    ok(n == ARRAY_SIZE(root_explorer), "root: %u\n", n);
    ok(text && !memcmp(text, root_explorer, sizeof(root_explorer)), "root: text\n");
    ofn.lpstrFile = text;
    itemdlg_result_offsets(&ofn, 2, TRUE);
    ok(ofn.nFileOffset == 4, "root: offset %u\n", ofn.nFileOffset);
    free(text);

    /* the old style: one string with spaces */
    n = itemdlg_result_format(two, 2, FALSE, &text);
    ok(text && !wcscmp(text, L"C:\\dir a.txt b.txt"), "old: text\n");
    ofn.lpstrFile = text;
    itemdlg_result_offsets(&ofn, 2, FALSE);
    ok(ofn.nFileOffset == 7, "old: offset %u\n", ofn.nFileOffset);
    free(text);
}

/* The live test: a thread selects every file in the view of the dialog and presses Open */
static volatile LONG driver_state; /* 0 running, 1 pressed Open, 2 gave up */

static BOOL CALLBACK find_listview(HWND hwnd, LPARAM lparam)
{
    WCHAR cls[64];
    if (GetClassNameW(hwnd, cls, ARRAY_SIZE(cls)) && !wcscmp(cls, WC_LISTVIEWW))
    {
        *(HWND *)lparam = hwnd;
        return FALSE;
    }
    return TRUE;
}

static DWORD WINAPI driver(void *arg)
{
    DWORD start = GetTickCount();
    HWND dlg = NULL, list = NULL;

    while (GetTickCount() - start < 20000)
    {
        dlg = FindWindowW(L"#32770", L"Open");
        if (dlg)
        {
            list = NULL;
            EnumChildWindows(dlg, find_listview, (LPARAM)&list);
            if (list && ListView_GetItemCount(list) >= 2)
            {
                /* the two names in the File name box, as a user types them; then Open */
                HWND edit = GetDlgItem(dlg, edt1);
                ListView_SetItemState(list, -1, LVIS_SELECTED, LVIS_SELECTED);
                Sleep(300);
                if (edit)
                    SetWindowTextW(edit, L"\"a.txt\" \"b.txt\"");
                Sleep(100);
                InterlockedExchange(&driver_state, 1);
                PostMessageW(dlg, WM_COMMAND, MAKEWPARAM(IDOK, BN_CLICKED), 0);
                return 0;
            }
        }
        Sleep(200);
    }
    InterlockedExchange(&driver_state, 2);
    if (dlg)
        PostMessageW(dlg, WM_COMMAND, MAKEWPARAM(IDCANCEL, BN_CLICKED), 0);
    return 0;
}

static void test_live_multiselect(void)
{
    WCHAR dir[MAX_PATH], file[MAX_PATH], buffer[2048] = L"";
    OPENFILENAMEW ofn;
    HANDLE thread, h;
    BOOL ret;
    const WCHAR *p;
    UINT names = 0;

    GetTempPathW(ARRAY_SIZE(dir), dir);
    PathAppendW(dir, L"itemdlg_multiselect");
    CreateDirectoryW(dir, NULL);
    GetLongPathNameW(dir, dir, ARRAY_SIZE(dir)); /* the dialog returns long names; the temp path may be 8.3 */
    PathCombineW(file, dir, L"a.txt");
    h = CreateFileW(file, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    PathCombineW(file, dir, L"b.txt");
    h = CreateFileW(file, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    if (h != INVALID_HANDLE_VALUE) CloseHandle(h);

    memset(&ofn, 0, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.lpstrFilter = L"Text\0*.txt\0";
    ofn.lpstrFile = buffer;
    ofn.nMaxFile = ARRAY_SIZE(buffer);
    ofn.lpstrInitialDir = dir;
    ofn.Flags = OFN_EXPLORER | OFN_ALLOWMULTISELECT | OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR;

    driver_state = 0;
    thread = CreateThread(NULL, 0, driver, NULL, 0, NULL);
    ret = GetOpenFileNameW(&ofn);
    if (thread)
    {
        WaitForSingleObject(thread, 5000);
        CloseHandle(thread);
    }
    if (driver_state == 2)
    {
        skip("the item dialog did not show its files within 20 s\n");
    }
    else
    {
        ok(ret, "GetOpenFileNameW: %d, error %#lx\n", ret, CommDlgExtendedError());
        ok(!lstrcmpiW(buffer, dir), "folder: %ls\n", buffer);
        ok(ofn.nFileOffset == lstrlenW(dir) + 1, "offset %u, folder %u\n", ofn.nFileOffset, lstrlenW(dir));
        ok(ofn.nFileExtension == 0, "extension %u\n", ofn.nFileExtension);
        for (p = buffer + ofn.nFileOffset; ofn.nFileOffset && *p; p += lstrlenW(p) + 1)
        {
            ok(!lstrcmpiW(p, L"a.txt") || !lstrcmpiW(p, L"b.txt"), "name: %ls\n", p);
            names++;
        }
        ok(names == 2, "names: %u\n", names);
    }
    PathCombineW(file, dir, L"a.txt");
    DeleteFileW(file);
    PathCombineW(file, dir, L"b.txt");
    DeleteFileW(file);
    RemoveDirectoryW(dir);
}

/* New folder from the dialog in the longest folder a plain CreateDirectory accepts: the command of the Windows 11 frame
 * (itemdlg_w11.h W11_NEWFOLDER), then Cancel; the folder must exist and the process must survive */
#define W11_NEWFOLDER 0x5a23

static DWORD WINAPI newfolder_driver(void *arg)
{
    DWORD start = GetTickCount();
    HWND dlg = NULL, list = NULL;

    while (GetTickCount() - start < 20000)
    {
        dlg = FindWindowW(L"#32770", L"Open");
        if (dlg)
        {
            list = NULL;
            EnumChildWindows(dlg, find_listview, (LPARAM)&list);
            if (list)
            {
                Sleep(500);
                PostMessageW(dlg, WM_COMMAND, MAKEWPARAM(W11_NEWFOLDER, BN_CLICKED), 0);
                Sleep(1500);
                InterlockedExchange(&driver_state, 1);
                PostMessageW(dlg, WM_COMMAND, MAKEWPARAM(IDCANCEL, BN_CLICKED), 0);
                return 0;
            }
        }
        Sleep(200);
    }
    InterlockedExchange(&driver_state, 2);
    if (dlg)
        PostMessageW(dlg, WM_COMMAND, MAKEWPARAM(IDCANCEL, BN_CLICKED), 0);
    return 0;
}

static void test_long_path_new_folder(void)
{
    WCHAR dir[MAX_PATH], created[MAX_PATH], buffer[1024] = L"";
    OPENFILENAMEW ofn;
    HANDLE thread;
    UINT len;
    BOOL ret;

    /* a 230 character path of 40 character folders: with "\New folder" it stays within the 248 of CreateDirectory */
    GetTempPathW(ARRAY_SIZE(dir), dir);
    GetLongPathNameW(dir, dir, ARRAY_SIZE(dir));
    len = lstrlenW(dir);
    if (len && dir[len - 1] == '\\')
        dir[--len] = 0;
    while (len < 230)
    {
        UINT n = min(40, 230 - len - 1);
        dir[len++] = '\\';
        while (n--)
        {
            dir[len] = (WCHAR)('a' + (len % 26));
            len++;
        }
        dir[len] = 0;
        if (!CreateDirectoryW(dir, NULL) && GetLastError() != ERROR_ALREADY_EXISTS)
        {
            skip("cannot create the long folder %ls (%lu)\n", dir, GetLastError());
            return;
        }
    }
    memset(&ofn, 0, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.lpstrFilter = L"All\0*.*\0";
    ofn.lpstrFile = buffer;
    ofn.nMaxFile = ARRAY_SIZE(buffer);
    ofn.lpstrInitialDir = dir;
    ofn.Flags = OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR;

    driver_state = 0;
    thread = CreateThread(NULL, 0, newfolder_driver, NULL, 0, NULL);
    ret = GetOpenFileNameW(&ofn);
    if (thread)
    {
        WaitForSingleObject(thread, 5000);
        CloseHandle(thread);
    }
    if (driver_state == 2)
        skip("the item dialog did not show within 20 s\n");
    else
    {
        ok(!ret && CommDlgExtendedError() == 0, "cancelled: %d, error %#lx\n", ret, CommDlgExtendedError());
        PathCombineW(created, dir, L"New folder");
        ok(GetFileAttributesW(created) != INVALID_FILE_ATTRIBUTES, "New folder in the long path: %lu\n", GetLastError());
        if (GetFileAttributesW(created) == INVALID_FILE_ATTRIBUTES)
        {
            /* where did the dialog open? */
            WCHAR cur[MAX_PATH], other[MAX_PATH];
            GetCurrentDirectoryW(ARRAY_SIZE(cur), cur);
            PathCombineW(other, cur, L"New folder");
            trace("long folder %ls (%u chars); current %ls; New folder there: %d\n", dir, lstrlenW(dir), cur, GetFileAttributesW(other) != INVALID_FILE_ATTRIBUTES);
            if (GetFileAttributesW(other) != INVALID_FILE_ATTRIBUTES)
                RemoveDirectoryW(other);
        }
        RemoveDirectoryW(created);
    }
    /* the nested folders, deepest first, up to the temp folder itself */
    while (RemoveDirectoryW(dir))
    {
        WCHAR *cut = wcsrchr(dir, L'\\');
        if (!cut)
            break;
        *cut = 0;
        if (lstrlenW(dir) <= 40)
            break;
    }
}

START_TEST(itemdlg_ofn)
{
    test_layout();
    test_live_multiselect();
    test_long_path_new_folder();
}
