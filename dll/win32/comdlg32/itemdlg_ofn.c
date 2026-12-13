/*
 * Orosi: GetOpenFileName / GetSaveFileName on the Common Item Dialog, as comdlg32 does since Windows Vista for
 * the callers that bring no hook and no template; the OPENFILENAME fields map onto IFileOpenDialog / IFileSaveDialog
 * and the chosen paths come back in the OPENFILENAME layout (itemdlg_result.h: single, or the multi-select lists).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "precomp.h"
#include <shobjidl.h>
#include "itemdlg_result.h"

#ifndef OFN_FORCESHOWHIDDEN
#define OFN_FORCESHOWHIDDEN 0x10000000
#endif

WINE_DEFAULT_DEBUG_CHANNEL(commdlg);

BOOL COMDLG32_UseItemDialog(DWORD flags)
{
    return !(flags & (OFN_ENABLEHOOK | OFN_ENABLETEMPLATE | OFN_ENABLETEMPLATEHANDLE));
}

static UINT count_filters(const WCHAR *filter)
{
    UINT n = 0;
    while (filter && *filter)
    {
        const WCHAR *pattern = filter + lstrlenW(filter) + 1;
        if (!*pattern)
            break;
        n++;
        filter = pattern + lstrlenW(pattern) + 1;
    }
    return n;
}

static void apply_filters(IFileDialog *dialog, const OPENFILENAMEW *ofn)
{
    UINT n = count_filters(ofn->lpstrFilter), i;
    COMDLG_FILTERSPEC *specs;
    const WCHAR *p = ofn->lpstrFilter;

    if (!n)
        return;
    specs = calloc(n, sizeof(*specs));
    if (!specs)
        return;
    for (i = 0; i < n; i++)
    {
        specs[i].pszName = p;
        p += lstrlenW(p) + 1;
        specs[i].pszSpec = p;
        p += lstrlenW(p) + 1;
    }
    IFileDialog_SetFileTypes(dialog, n, specs);
    IFileDialog_SetFileTypeIndex(dialog, ofn->nFilterIndex && ofn->nFilterIndex <= n ? ofn->nFilterIndex : 1);
    free(specs);
}

static FILEOPENDIALOGOPTIONS options_from_flags(DWORD flags, BOOL save)
{
    FILEOPENDIALOGOPTIONS opts = FOS_FORCEFILESYSTEM;

    if (flags & OFN_FILEMUSTEXIST) opts |= FOS_FILEMUSTEXIST;
    if (flags & OFN_PATHMUSTEXIST) opts |= FOS_PATHMUSTEXIST;
    if (flags & OFN_OVERWRITEPROMPT) opts |= FOS_OVERWRITEPROMPT;
    if (flags & OFN_NOCHANGEDIR) opts |= FOS_NOCHANGEDIR;
    if (flags & OFN_CREATEPROMPT) opts |= FOS_CREATEPROMPT;
    if (flags & OFN_NOREADONLYRETURN) opts |= FOS_NOREADONLYRETURN;
    if (flags & OFN_NOTESTFILECREATE) opts |= FOS_NOTESTFILECREATE;
    if (flags & OFN_NOVALIDATE) opts |= FOS_NOVALIDATE;
    if (flags & OFN_NODEREFERENCELINKS) opts |= FOS_NODEREFERENCELINKS;
    if (flags & OFN_DONTADDTORECENT) opts |= FOS_DONTADDTORECENT;
    if (flags & OFN_FORCESHOWHIDDEN) opts |= FOS_FORCESHOWHIDDEN;
    if (flags & OFN_SHAREAWARE) opts |= FOS_SHAREAWARE;
    if (!save && (flags & OFN_ALLOWMULTISELECT)) opts |= FOS_ALLOWMULTISELECT;
    return opts;
}

static void apply_initial(IFileDialog *dialog, const OPENFILENAMEW *ofn)
{
    IShellItem *folder = NULL;
    WCHAR dir[MAX_PATH];
    const WCHAR *file = ofn->lpstrFile, *sep;

    if (file && *file)
    {
        sep = wcsrchr(file, '\\');
        if (!sep) sep = wcsrchr(file, '/');
        if (sep)
        {
            UINT n = (UINT)(sep - file);
            if (n >= ARRAY_SIZE(dir)) n = ARRAY_SIZE(dir) - 1;
            memcpy(dir, file, n * sizeof(WCHAR));
            dir[n] = 0;
            if (n == 2 && dir[1] == ':')
                lstrcatW(dir, L"\\");
            if (dir[0] && FAILED(SHCreateItemFromParsingName(dir, NULL, &IID_IShellItem, (void **)&folder)))
                folder = NULL;
            IFileDialog_SetFileName(dialog, sep + 1);
        }
        else
            IFileDialog_SetFileName(dialog, file);
    }
    if (!folder && ofn->lpstrInitialDir && *ofn->lpstrInitialDir)
    {
        if (FAILED(SHCreateItemFromParsingName(ofn->lpstrInitialDir, NULL, &IID_IShellItem, (void **)&folder)))
            folder = NULL;
    }
    if (!folder && GetCurrentDirectoryW(ARRAY_SIZE(dir), dir))
    {
        if (FAILED(SHCreateItemFromParsingName(dir, NULL, &IID_IShellItem, (void **)&folder)))
            folder = NULL;
    }
    if (folder)
    {
        IFileDialog_SetFolder(dialog, folder);
        IShellItem_Release(folder);
    }
}

/* The chosen paths, as file system paths; count comes back, the array and its strings are the caller's to free */
static WCHAR **chosen_paths(IFileDialog *dialog, BOOL save, UINT *count)
{
    IShellItemArray *items = NULL;
    IFileOpenDialog *open = NULL;
    IShellItem *item;
    WCHAR **paths = NULL, *path;
    DWORD n = 0, i, got = 0;

    *count = 0;
    /* GetResults lives on IFileOpenDialog: its own vtable, not the IFileDialog one */
    if (!save && SUCCEEDED(IFileDialog_QueryInterface(dialog, &IID_IFileOpenDialog, (void **)&open)))
    {
        if (SUCCEEDED(IFileOpenDialog_GetResults(open, &items)) && items)
            IShellItemArray_GetCount(items, &n);
        IFileOpenDialog_Release(open);
    }
    if (n > 1)
    {
        paths = calloc(n, sizeof(*paths));
        for (i = 0; paths && i < n; i++)
        {
            if (FAILED(IShellItemArray_GetItemAt(items, i, &item)))
                continue;
            if (SUCCEEDED(IShellItem_GetDisplayName(item, SIGDN_FILESYSPATH, &path)))
                paths[got++] = path;
            IShellItem_Release(item);
        }
    }
    else if (SUCCEEDED(IFileDialog_GetResult(dialog, &item)))
    {
        paths = calloc(1, sizeof(*paths));
        if (paths && SUCCEEDED(IShellItem_GetDisplayName(item, SIGDN_FILESYSPATH, &path)))
            paths[got++] = path;
        IShellItem_Release(item);
    }
    if (items)
        IShellItemArray_Release(items);
    *count = got;
    return paths;
}

static void free_paths(WCHAR **paths, UINT count)
{
    UINT i;
    for (i = 0; paths && i < count; i++)
        CoTaskMemFree(paths[i]);
    free(paths);
}

/* available: FALSE when the item dialog cannot be created (the caller falls back to the classic box);
 * used: the characters written to lpstrFile including every terminator */
static BOOL item_dialog(OPENFILENAMEW *ofn, BOOL save, BOOL *available, UINT *used)
{
    IFileDialog *dialog = NULL;
    HRESULT hr, init;
    WCHAR *text = NULL, **paths, current[MAX_PATH] = L"";
    UINT total, index = 0, count = 0;
    BOOL ret = FALSE, explorer = (ofn->Flags & OFN_EXPLORER) != 0;

    *available = TRUE;
    *used = 0;
    if (!ofn->lpstrFile || !ofn->nMaxFile)
    {
        COMDLG32_SetCommDlgExtendedError(CDERR_INITIALIZATION);
        return FALSE;
    }
    init = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    hr = CoCreateInstance(save ? &CLSID_FileSaveDialog : &CLSID_FileOpenDialog, NULL, CLSCTX_INPROC_SERVER,
                          &IID_IFileDialog, (void **)&dialog);
    if (FAILED(hr))
    {
        WARN("No item dialog (0x%08lx), the classic box follows\n", hr);
        *available = FALSE;
        if (SUCCEEDED(init)) CoUninitialize();
        return FALSE;
    }
    if (ofn->Flags & OFN_NOCHANGEDIR)
        GetCurrentDirectoryW(ARRAY_SIZE(current), current);

    IFileDialog_SetOptions(dialog, options_from_flags(ofn->Flags, save));
    apply_filters(dialog, ofn);
    if (ofn->lpstrTitle && *ofn->lpstrTitle)
        IFileDialog_SetTitle(dialog, ofn->lpstrTitle);
    if (ofn->lpstrDefExt && *ofn->lpstrDefExt)
        IFileDialog_SetDefaultExtension(dialog, ofn->lpstrDefExt);
    apply_initial(dialog, ofn);

    hr = IFileDialog_Show(dialog, ofn->hwndOwner);
    if (hr == HRESULT_FROM_WIN32(ERROR_CANCELLED))
        COMDLG32_SetCommDlgExtendedError(0);
    else if (FAILED(hr))
        COMDLG32_SetCommDlgExtendedError(CDERR_DIALOGFAILURE);
    else
    {
        IFileDialog_GetFileTypeIndex(dialog, &index);
        paths = chosen_paths(dialog, save, &count);
        total = count ? itemdlg_result_format((const WCHAR *const *)paths, count, explorer, &text) : 0;
        free_paths(paths, count);
        if (!text)
            COMDLG32_SetCommDlgExtendedError(CDERR_DIALOGFAILURE);
        else if (total > ofn->nMaxFile)
        {
            if (ofn->nMaxFile >= 2)
                *(WORD *)ofn->lpstrFile = (WORD)total;
            COMDLG32_SetCommDlgExtendedError(FNERR_BUFFERTOOSMALL);
        }
        else
        {
            memcpy(ofn->lpstrFile, text, total * sizeof(WCHAR));
            ofn->nFilterIndex = index;
            itemdlg_result_offsets(ofn, count, explorer);
            *used = total;
            COMDLG32_SetCommDlgExtendedError(0);
            ret = TRUE;
        }
        free(text);
    }
    IFileDialog_Release(dialog);
    if (current[0])
        SetCurrentDirectoryW(current);
    if (SUCCEEDED(init))
        CoUninitialize();
    return ret;
}

BOOL COMDLG32_ItemDialogW(OPENFILENAMEW *ofn, BOOL save, BOOL *available)
{
    UINT used;
    return item_dialog(ofn, save, available, &used);
}

static WCHAR *to_wide(const char *s)
{
    int n;
    WCHAR *w;

    if (!s)
        return NULL;
    n = MultiByteToWideChar(CP_ACP, 0, s, -1, NULL, 0);
    w = calloc(n ? n : 1, sizeof(WCHAR));
    if (w && n)
        MultiByteToWideChar(CP_ACP, 0, s, -1, w, n);
    return w;
}

/* A double-NUL list (the filter) */
static WCHAR *list_to_wide(const char *s)
{
    size_t len = 0;
    int n;
    WCHAR *w;

    if (!s)
        return NULL;
    while (s[len] || s[len + 1])
        len++;
    len += 2;
    n = MultiByteToWideChar(CP_ACP, 0, s, (int)len, NULL, 0);
    w = calloc(n ? n : 2, sizeof(WCHAR));
    if (w && n)
        MultiByteToWideChar(CP_ACP, 0, s, (int)len, w, n);
    return w;
}

BOOL COMDLG32_ItemDialogA(OPENFILENAMEA *ofn, BOOL save, BOOL *available)
{
    OPENFILENAMEW w;
    WCHAR *file, *filter, *title, *defext, *initdir, *filetitle = NULL;
    BOOL ret;
    UINT used = 0, i;

    *available = TRUE;
    if (!ofn->lpstrFile || !ofn->nMaxFile)
    {
        COMDLG32_SetCommDlgExtendedError(CDERR_INITIALIZATION);
        return FALSE;
    }
    memset(&w, 0, sizeof(w));
    w.lStructSize = sizeof(w);
    w.hwndOwner = ofn->hwndOwner;
    w.hInstance = ofn->hInstance;
    w.nFilterIndex = ofn->nFilterIndex;
    w.nMaxFile = ofn->nMaxFile;
    w.Flags = ofn->Flags;
    w.FlagsEx = ofn->FlagsEx;
    filter = list_to_wide(ofn->lpstrFilter);
    title = to_wide(ofn->lpstrTitle);
    defext = to_wide(ofn->lpstrDefExt);
    initdir = to_wide(ofn->lpstrInitialDir);
    file = calloc(ofn->nMaxFile + 1, sizeof(WCHAR));
    if (file && ofn->lpstrFile[0])
        MultiByteToWideChar(CP_ACP, 0, ofn->lpstrFile, -1, file, ofn->nMaxFile);
    if (ofn->lpstrFileTitle && ofn->nMaxFileTitle)
        filetitle = calloc(ofn->nMaxFileTitle + 1, sizeof(WCHAR));
    w.lpstrFilter = filter;
    w.lpstrTitle = title;
    w.lpstrDefExt = defext;
    w.lpstrInitialDir = initdir;
    w.lpstrFile = file;
    w.lpstrFileTitle = filetitle;
    w.nMaxFileTitle = filetitle ? ofn->nMaxFileTitle : 0;

    ret = file ? item_dialog(&w, save, available, &used) : FALSE;
    if (ret)
    {
        i = WideCharToMultiByte(CP_ACP, 0, file, used, ofn->lpstrFile, ofn->nMaxFile, NULL, NULL);
        if (!i)
        {
            ofn->lpstrFile[0] = 0;
            COMDLG32_SetCommDlgExtendedError(FNERR_BUFFERTOOSMALL);
            ret = FALSE;
        }
        else
        {
            if (i < ofn->nMaxFile) ofn->lpstrFile[i] = 0;
            ofn->nFileOffset = (WORD)WideCharToMultiByte(CP_ACP, 0, file, w.nFileOffset, NULL, 0, NULL, NULL);
            ofn->nFileExtension = w.nFileExtension ? (WORD)WideCharToMultiByte(CP_ACP, 0, file, w.nFileExtension, NULL, 0, NULL, NULL) : 0;
            ofn->nFilterIndex = w.nFilterIndex;
            ofn->Flags = w.Flags;
            if (filetitle && ofn->lpstrFileTitle)
                WideCharToMultiByte(CP_ACP, 0, filetitle, -1, ofn->lpstrFileTitle, ofn->nMaxFileTitle, NULL, NULL);
        }
    }
    else if (file && ofn->nMaxFile >= 2 && CommDlgExtendedError() == FNERR_BUFFERTOOSMALL)
        *(WORD *)ofn->lpstrFile = *(WORD *)file;
    free(filter);
    free(title);
    free(defext);
    free(initdir);
    free(file);
    free(filetitle);
    return ret;
}
