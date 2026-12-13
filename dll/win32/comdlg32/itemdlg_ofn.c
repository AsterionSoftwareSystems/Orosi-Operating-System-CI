/*
 * Orosi: GetOpenFileName / GetSaveFileName on the Common Item Dialog, as comdlg32 does since Windows Vista for
 * the callers that bring no hook and no template; the OPENFILENAME fields map onto IFileOpenDialog / IFileSaveDialog
 * and the chosen paths come back in the OPENFILENAME layout (single, or the multi-select lists of both styles).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "precomp.h"
#include <shobjidl.h>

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
        const WCHAR *name = filter, *pattern;
        pattern = name + lstrlenW(name) + 1;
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

static WCHAR *item_path(IShellItem *item)
{
    WCHAR *path = NULL;
    if (FAILED(IShellItem_GetDisplayName(item, SIGDN_FILESYSPATH, &path)))
        path = NULL;
    return path;
}

/* The result text in the OPENFILENAME layout; returns the characters needed including the terminators */
static UINT build_result(IFileDialog *dialog, BOOL save, BOOL explorer, WCHAR **out)
{
    IShellItemArray *items = NULL;
    IShellItem *item;
    WCHAR *text = NULL, *path, *name;
    UINT total = 0, count = 0, i;

    *out = NULL;
    if (!save && SUCCEEDED(IFileOpenDialog_GetResults((IFileOpenDialog *)dialog, &items)) && items)
        IShellItemArray_GetCount(items, (DWORD *)&count);
    if (count > 1)
    {
        /* folder, then the names: explorer style with NULs, the old style with spaces */
        UINT cap = 2;
        text = calloc(cap, sizeof(WCHAR));
        for (i = 0; i < count && text; i++)
        {
            if (FAILED(IShellItemArray_GetItemAt(items, i, &item)))
                continue;
            path = item_path(item);
            IShellItem_Release(item);
            if (!path)
                continue;
            name = wcsrchr(path, '\\');
            if (i == 0 && name)
            {
                UINT dirlen = (UINT)(name - path);
                if (dirlen == 2) dirlen = 3; /* C:\ */
                cap = dirlen + 1;
                text = realloc(text, (cap + 1) * sizeof(WCHAR));
                memcpy(text, path, dirlen * sizeof(WCHAR));
                text[dirlen] = 0;
                total = dirlen + 1;
            }
            if (name)
            {
                UINT len = lstrlenW(name + 1);
                text = realloc(text, (total + len + 2) * sizeof(WCHAR));
                if (text)
                {
                    if (!explorer && total)
                        text[total - 1] = ' ';
                    memcpy(text + total, name + 1, (len + 1) * sizeof(WCHAR));
                    total += len + 1;
                }
            }
            CoTaskMemFree(path);
        }
        if (text)
        {
            text[total] = 0;
            total += 1;
        }
    }
    else if (SUCCEEDED(IFileDialog_GetResult(dialog, &item)))
    {
        path = item_path(item);
        IShellItem_Release(item);
        if (path)
        {
            total = lstrlenW(path) + 1;
            text = calloc(total, sizeof(WCHAR));
            if (text)
                memcpy(text, path, total * sizeof(WCHAR));
            CoTaskMemFree(path);
        }
    }
    if (items)
        IShellItemArray_Release(items);
    *out = text;
    return text ? total : 0;
}

BOOL COMDLG32_ItemDialogW(OPENFILENAMEW *ofn, BOOL save)
{
    IFileDialog *dialog = NULL;
    HRESULT hr, init;
    WCHAR *text = NULL, *name, *ext, current[MAX_PATH] = L"";
    UINT total, index = 0;
    BOOL ret = FALSE;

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
        ERR("No item dialog (0x%08lx)\n", hr);
        COMDLG32_SetCommDlgExtendedError(CDERR_DIALOGFAILURE);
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
        total = build_result(dialog, save, (ofn->Flags & OFN_EXPLORER) != 0, &text);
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
            ofn->Flags &= ~(OFN_READONLY | OFN_EXTENSIONDIFFERENT);
            name = wcsrchr(ofn->lpstrFile, '\\');
            name = name ? name + 1 : ofn->lpstrFile;
            ofn->nFileOffset = (WORD)(name - ofn->lpstrFile);
            ext = wcsrchr(name, '.');
            ofn->nFileExtension = (WORD)(ext ? (ext + 1 - ofn->lpstrFile) : lstrlenW(ofn->lpstrFile));
            if (ext && ofn->lpstrDefExt && *ofn->lpstrDefExt && _wcsicmp(ext + 1, ofn->lpstrDefExt))
                ofn->Flags |= OFN_EXTENSIONDIFFERENT;
            if (ofn->lpstrFileTitle && ofn->nMaxFileTitle)
                lstrcpynW(ofn->lpstrFileTitle, name, ofn->nMaxFileTitle);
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

BOOL COMDLG32_ItemDialogA(OPENFILENAMEA *ofn, BOOL save)
{
    OPENFILENAMEW w;
    WCHAR *file, *filter, *title, *defext, *initdir, *filetitle = NULL;
    BOOL ret;
    UINT used, i;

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

    ret = file ? COMDLG32_ItemDialogW(&w, save) : FALSE;
    if (ret)
    {
        /* the list is double-NUL terminated for a multi-select, single otherwise */
        used = 0;
        while (file[used] || file[used + 1])
            used++;
        used += 2;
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
            ofn->nFileExtension = (WORD)WideCharToMultiByte(CP_ACP, 0, file, w.nFileExtension, NULL, 0, NULL, NULL);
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
