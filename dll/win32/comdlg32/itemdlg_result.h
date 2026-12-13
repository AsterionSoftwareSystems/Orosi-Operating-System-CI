/*
 * Orosi: the OPENFILENAME result layout of the Common Item Dialog, kept pure (no COM, no window) so that
 * comdlg32_apitest exercises it: one path, or the folder and the names of a multi-select in the layout of
 * OFN_EXPLORER (NUL separated, double NUL) or of the old style (space separated).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once

static inline const WCHAR *itemdlg_result_name(const WCHAR *path)
{
    const WCHAR *s = wcsrchr(path, '\\');
    return s ? s + 1 : path;
}

/* The folder of a path without its terminator: "C:\dir" -> 6, "C:\a.txt" -> 3 (the root keeps its backslash) */
static inline UINT itemdlg_result_dirlen(const WCHAR *path)
{
    const WCHAR *s = wcsrchr(path, '\\');
    UINT n;

    if (!s)
        return 0;
    n = (UINT)(s - path);
    return n == 2 ? 3 : n;
}

/* The text for count paths: the characters including every terminator, 0 when it cannot be built. The caller frees it. */
static inline UINT itemdlg_result_format(const WCHAR *const *paths, UINT count, BOOL explorer, WCHAR **out)
{
    UINT i, total, dirlen, pos;
    WCHAR *text;

    *out = NULL;
    if (!count || !paths[0])
        return 0;
    if (count == 1)
    {
        total = lstrlenW(paths[0]) + 1;
        text = malloc(total * sizeof(WCHAR));
        if (!text)
            return 0;
        memcpy(text, paths[0], total * sizeof(WCHAR));
        *out = text;
        return total;
    }
    dirlen = itemdlg_result_dirlen(paths[0]);
    total = dirlen + 1;
    for (i = 0; i < count; i++)
        total += lstrlenW(itemdlg_result_name(paths[i])) + 1;
    total += 1; /* the second terminator */
    text = malloc(total * sizeof(WCHAR));
    if (!text)
        return 0;
    memcpy(text, paths[0], dirlen * sizeof(WCHAR));
    text[dirlen] = 0;
    pos = dirlen + 1;
    for (i = 0; i < count; i++)
    {
        const WCHAR *name = itemdlg_result_name(paths[i]);
        UINT n = lstrlenW(name);
        memcpy(text + pos, name, n * sizeof(WCHAR));
        pos += n;
        text[pos++] = 0;
    }
    text[pos] = 0;
    if (!explorer)
    {
        /* the old style: one string, the folder and the names separated by spaces */
        for (i = 0; i + 1 < pos; i++)
            if (!text[i])
                text[i] = ' ';
    }
    *out = text;
    return pos + 1;
}

/* nFileOffset, nFileExtension, lpstrFileTitle and the flags after the text is in lpstrFile */
static inline void itemdlg_result_offsets(OPENFILENAMEW *ofn, UINT count, BOOL explorer)
{
    const WCHAR *name, *ext;

    ofn->Flags &= ~(OFN_READONLY | OFN_EXTENSIONDIFFERENT);
    if (count > 1)
    {
        /* the first name follows the folder; the extension and the title stay, as on Windows */
        const WCHAR *first = explorer ? ofn->lpstrFile + lstrlenW(ofn->lpstrFile) + 1 : wcschr(ofn->lpstrFile, ' ');
        ofn->nFileOffset = (WORD)(first ? (first - ofn->lpstrFile) + (explorer ? 0 : 1) : 0);
        ofn->nFileExtension = 0;
        return;
    }
    name = itemdlg_result_name(ofn->lpstrFile);
    ofn->nFileOffset = (WORD)(name - ofn->lpstrFile);
    ext = wcsrchr(name, '.');
    ofn->nFileExtension = (WORD)(ext ? (ext + 1 - ofn->lpstrFile) : lstrlenW(ofn->lpstrFile));
    if (ext && ofn->lpstrDefExt && *ofn->lpstrDefExt && _wcsicmp(ext + 1, ofn->lpstrDefExt))
        ofn->Flags |= OFN_EXTENSIONDIFFERENT;
    if (ofn->lpstrFileTitle && ofn->nMaxFileTitle)
        lstrcpynW(ofn->lpstrFileTitle, name, ofn->nMaxFileTitle);
}
