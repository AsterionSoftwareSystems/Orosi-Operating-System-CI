/*
 * PROJECT:     shell32
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Choose Details dialog (the columns a folder view shows, their order and width)
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#pragma once

/* One detail the dialog offers: a folder column (FolderColumn >= 0) or a property the folder
 * cannot show as a column yet (FolderColumn < 0, listed like Windows does, not checkable). */
struct CHOOSEDETAILS_ENTRY
{
    WCHAR Name[128];
    int FolderColumn;
    BOOL Shown;
    UINT Width;         // pixels, for a shown column
};

/* Entries come in display order (the shown ones first, as the view shows them) and go out in the
 * order the user chose, with Shown and Width updated. S_OK on OK, S_FALSE on Cancel. */
HRESULT SHELL_ChooseDetailsDialog(HWND hwndOwner, CHOOSEDETAILS_ENTRY *Entries, UINT Count);
