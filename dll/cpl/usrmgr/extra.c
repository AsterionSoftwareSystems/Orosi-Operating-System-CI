/*
 * COPYRIGHT:       See COPYING in the top level directory
 * PROJECT:         ReactOS User Manager Control Panel
 * FILE:            dll/cpl/usrmgr/extra.c
 * PURPOSE:         Extra property page
 *
 * PROGRAMMERS:     Eric Kohl
 */

#include "usrmgr.h"

INT_PTR CALLBACK
ExtraPageProc([[maybe_unused]] HWND hwndDlg,
              UINT uMsg,
              [[maybe_unused]] WPARAM wParam,
              [[maybe_unused]] LPARAM lParam)
{
    switch (uMsg)
    {
        case WM_INITDIALOG:
            break;

        case WM_COMMAND:
            break;
    }

    return FALSE;
}
