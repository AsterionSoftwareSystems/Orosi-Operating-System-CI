/*
 * PROJECT:     Orosi System Control Panel
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Roll back the most recent Orosi update (System Protection page)
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 *
 * The dialog runs elevated (sysdm.cpl,,-3). It reads the servicing state with libservicing and asks the
 * LiberNT Update service, over its pipe, to roll the package back. No servicing logic lives here.
 */

#include <windows.h>
#include <commctrl.h>
#include <stdio.h>
#include <string.h>
#include <libservicing.h>
#include "../../../base/applications/cmdutils/libernt-update/service_client.h"
#include "resource.h"

extern HINSTANCE hApplet;

/* The transaction ids a package can have, one per operation (servicing.c: install, apply, rollback) */
static const char *const RevertOperations[] = { "install", "apply", "rollback" };

typedef struct _REVERT_TARGET
{
    BOOL Found;
    WCHAR Id[LN_UPDATE_SERVICE_ID_MAX];
    WCHAR Version[LN_UPDATE_SERVICE_ID_MAX];
} REVERT_TARGET;

static BOOL
PhaseIsInstalled(const char *phase)
{
    return !strcmp(phase, "applied") || !strcmp(phase, "confirmed") || !strcmp(phase, "pending-first-boot");
}

/* The installed package whose latest journal entry is the newest. Returns a Win32 error; a target
 * without a servicing tree, a store or a journal has no update and returns ERROR_SUCCESS. */
static DWORD
FindLastInstalledUpdate(REVERT_TARGET *out)
{
    LN_TARGET target;
    LN_JOURNAL journal;
    char (*ids)[130] = NULL;
    size_t count = 0, i;
    long long newest = -1;
    DWORD error;

    ZeroMemory(out, sizeof(*out));
    ZeroMemory(&journal, sizeof(journal));
    error = LnTargetOpen(&target, LnTargetOnline, NULL, FALSE);
    if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND)
        return ERROR_SUCCESS;
    if (error)
        return error;
    error = LnJournalRead(&target, &journal);
    if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND)
        return ERROR_SUCCESS;
    if (error)
        return error;
    error = LnStoreList(&target, &ids, &count);
    if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND)
    {
        LnJournalFree(&journal);
        return ERROR_SUCCESS;
    }

    for (i = 0; !error && i < count; i++)
    {
        LN_MANIFEST manifest;
        const char *phase = NULL;
        long long last = -1;
        size_t op, e;

        ZeroMemory(&manifest, sizeof(manifest));
        if (!strchr(ids[i], '\\'))
            continue;
        {
            char id[65], version[65];
            const char *sep = strchr(ids[i], '\\');
            size_t idLength = (size_t)(sep - ids[i]);

            if (idLength >= sizeof(id) || strlen(sep + 1) >= sizeof(version))
                continue;
            memcpy(id, ids[i], idLength);
            id[idLength] = 0;
            strcpy(version, sep + 1);
            if (LnStoreLoadManifest(&target, id, version, &manifest) != ERROR_SUCCESS)
                continue;
        }
        for (op = 0; op < _countof(RevertOperations); op++)
        {
            char tx[65];

            LnTransactionId(target.identity, manifest.packageId, manifest.releaseVersion,
                            manifest.manifestSha256, RevertOperations[op], tx);
            for (e = 0; e < journal.count; e++)
            {
                if (!strcmp(journal.entries[e].transactionId, tx) && journal.entries[e].sequence > last)
                {
                    last = journal.entries[e].sequence;
                    phase = journal.entries[e].phase;
                }
            }
        }
        if (phase && PhaseIsInstalled(phase) && last > newest &&
            MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, manifest.packageId, -1,
                                out->Id, _countof(out->Id)) &&
            MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, manifest.releaseVersion, -1,
                                out->Version, _countof(out->Version)))
        {
            newest = last;
            out->Found = TRUE;
        }
        LnManifestFree(&manifest);
    }

    free(ids);
    LnJournalFree(&journal);
    return error;
}

static VOID
SetInfoText(HWND hwndDlg, UINT idString, ...)
{
    WCHAR format[256], text[512];
    va_list args;

    if (!LoadStringW(hApplet, idString, format, _countof(format)))
        return;
    va_start(args, idString);
    _vsnwprintf(text, _countof(text) - 1, format, args);
    va_end(args);
    text[_countof(text) - 1] = UNICODE_NULL;
    SetDlgItemTextW(hwndDlg, IDC_REVERT_INFO, text);
}

static VOID
EndWithClose(HWND hwndDlg)
{
    WCHAR close[64];

    EnableWindow(GetDlgItem(hwndDlg, IDC_REVERT_DO), FALSE);
    if (LoadStringW(hApplet, IDS_REVERT_CLOSE, close, _countof(close)))
        SetDlgItemTextW(hwndDlg, IDCANCEL, close);
    SendMessageW(hwndDlg, DM_SETDEFID, IDCANCEL, 0);
    SetFocus(GetDlgItem(hwndDlg, IDCANCEL));
}

INT_PTR CALLBACK
RevertUpdateDlgProc(HWND hwndDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    static REVERT_TARGET Target;

    UNREFERENCED_PARAMETER(lParam);

    switch (uMsg)
    {
        case WM_INITDIALOG:
        {
            DWORD error = FindLastInstalledUpdate(&Target);

            if (error)
            {
                SetInfoText(hwndDlg, IDS_REVERT_READFAIL, error);
                EndWithClose(hwndDlg);
            }
            else if (!Target.Found)
            {
                SetInfoText(hwndDlg, IDS_REVERT_NONE);
                EndWithClose(hwndDlg);
            }
            else
            {
                SetInfoText(hwndDlg, IDS_REVERT_LAST, Target.Id, Target.Version);
            }
            return TRUE;
        }

        case WM_COMMAND:
            switch (LOWORD(wParam))
            {
                case IDC_REVERT_DO:
                {
                    LN_UPDATE_SERVICE_RESPONSE response;
                    HCURSOR hOld;
                    DWORD error;

                    if (!Target.Found)
                        break;
                    hOld = SetCursor(LoadCursorW(NULL, IDC_WAIT));
                    error = LnUpdateServiceCall(L"rollback", Target.Id, Target.Version, &response);
                    SetCursor(hOld);
                    if (error == ERROR_SUCCESS)
                        SetInfoText(hwndDlg, IDS_REVERT_DONE, Target.Id, Target.Version);
                    else if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PIPE_BUSY)
                        SetInfoText(hwndDlg, IDS_REVERT_NOSERVICE);
                    else
                        SetInfoText(hwndDlg, IDS_REVERT_FAIL, error);
                    EndWithClose(hwndDlg);
                    break;
                }

                case IDCANCEL:
                    EndDialog(hwndDlg, IDCANCEL);
                    break;
            }
            break;
    }

    return FALSE;
}
