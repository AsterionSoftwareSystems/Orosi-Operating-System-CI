/*
 * PROJECT:     shell32
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Choose Details dialog (the columns a folder view shows, their order and width)
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#pragma once

/* One detail the dialog offers: a folder column (FolderColumn >= 0) or a property of the
 * property system (FolderColumn < 0, HasKey) that the view shows through the item property store. */
struct CHOOSEDETAILS_ENTRY
{
    WCHAR Name[128];
    int FolderColumn;   // -1 for a property the view would show through its property store
    BOOL HasKey;
    PROPERTYKEY Key;
    BOOL Shown;
    UINT Width;         // pixels, for a shown column
};

/* A detail the view can show: a folder column, or a property with a key */
#define CHOOSEDETAILS_CAN_SHOW(e) ((e)->FolderColumn >= 0 || (e)->HasKey)

/* Entries come in display order (the shown ones first, as the view shows them) and go out in the
 * order the user chose, with Shown and Width updated. S_OK on OK, S_FALSE on Cancel. */
HRESULT SHELL_ChooseDetailsDialog(HWND hwndOwner, CHOOSEDETAILS_ENTRY *Entries, UINT Count);
