#pragma once

extern HWND hBootPage;

INT_PTR CALLBACK BootPageWndProc(HWND hDlg, UINT message, WPARAM wParam, LPARAM lParam);

/* Writes pending Boot page changes through the boot configuration contract */
BOOL BootPageApply(VOID);

/* TRUE when the running loader's store is freeldr.ini (shows the raw FREELDR.INI view) */
BOOL BootPageIsFreeLoaderStore(VOID);
