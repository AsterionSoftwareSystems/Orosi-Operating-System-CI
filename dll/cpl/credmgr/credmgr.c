/*
 * PROJECT:     Orosi Credential Manager
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Control Panel item: view, add, edit and remove saved web and Windows credentials
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include <stdarg.h>
#include <stdlib.h>
#include <windef.h>
#include <winbase.h>
#include <wingdi.h>
#include <winuser.h>
#include <winnls.h>
#include <wincred.h>
#include <commctrl.h>
#include <shellapi.h>
#define SECURITY_WIN32
#include <security.h>
#include <cpl.h>
#include <strsafe.h>

#include "resource.h"

#define FRAME_CLASS     L"OrosiCredentialManager"

static HINSTANCE g_hApplet;

/* ---- Credential list ---------------------------------------------------- */

typedef enum _CM_GROUP
{
    CMG_WEB,            /* generic credentials whose address is a web URL */
    CMG_WINDOWS,        /* domain passwords */
    CMG_CERTIFICATE,    /* domain certificates */
    CMG_GENERIC,        /* the other generic credentials */
    CMG_COUNT
} CM_GROUP;

typedef struct _CM_ENTRY
{
    CM_GROUP Group;
    DWORD Type;
    DWORD Persist;
    FILETIME LastWritten;
    PWSTR pszTarget;
    PWSTR pszUser;
    PWSTR pszComment;
    BOOL bExpanded;
    PWSTR pszRevealed;      /* the password after the user proved who they are */
    SIZE_T cbRevealed;
} CM_ENTRY;

static CM_ENTRY *g_pEntries;
static DWORD g_cEntries;
static BOOL g_bWebView = TRUE;

/* What the edit dialog works on */
typedef struct _CREDEDIT
{
    DWORD Type;                         /* CRED_TYPE_DOMAIN_PASSWORD or CRED_TYPE_GENERIC */
    BOOL bExisting;                     /* editing a stored credential: the address is fixed */
    WCHAR szTarget[CRED_MAX_GENERIC_TARGET_NAME_LENGTH + 1];
    WCHAR szUser[CRED_MAX_USERNAME_LENGTH + 1];
    DWORD Persist;
} CREDEDIT, *PCREDEDIT;

static PWSTR
DupString(PCWSTR psz)
{
    SIZE_T cch;
    PWSTR pszCopy;

    if (!psz)
        psz = L"";
    cch = wcslen(psz) + 1;
    pszCopy = (PWSTR)HeapAlloc(GetProcessHeap(), 0, cch * sizeof(WCHAR));
    if (pszCopy)
        StringCchCopyW(pszCopy, cch, psz);
    return pszCopy;
}

static VOID
HideRevealed(CM_ENTRY *pEntry)
{
    if (pEntry->pszRevealed)
    {
        SecureZeroMemory(pEntry->pszRevealed, pEntry->cbRevealed);
        HeapFree(GetProcessHeap(), 0, pEntry->pszRevealed);
        pEntry->pszRevealed = NULL;
        pEntry->cbRevealed = 0;
    }
}

static VOID
FreeEntries(VOID)
{
    for (DWORD i = 0; i < g_cEntries; i++)
    {
        HideRevealed(&g_pEntries[i]);
        HeapFree(GetProcessHeap(), 0, g_pEntries[i].pszTarget);
        HeapFree(GetProcessHeap(), 0, g_pEntries[i].pszUser);
        HeapFree(GetProcessHeap(), 0, g_pEntries[i].pszComment);
    }
    if (g_pEntries)
        HeapFree(GetProcessHeap(), 0, g_pEntries);
    g_pEntries = NULL;
    g_cEntries = 0;
}

/* Web passwords are generic credentials saved for a web address */
static BOOL
IsWebTarget(PCWSTR pszTarget)
{
    return !_wcsnicmp(pszTarget, L"http://", 7) || !_wcsnicmp(pszTarget, L"https://", 8);
}

static VOID
LoadEntries(VOID)
{
    PCREDENTIALW *pCreds = NULL;
    DWORD Count = 0, cKept = 0;

    FreeEntries();
    if (!CredEnumerateW(NULL, 0, &Count, &pCreds) || !Count)
        return;

    g_pEntries = (CM_ENTRY *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Count * sizeof(CM_ENTRY));
    if (g_pEntries)
    {
        for (DWORD i = 0; i < Count; i++)
        {
            CM_ENTRY *pEntry = &g_pEntries[cKept];
            PCREDENTIALW pCred = pCreds[i];

            switch (pCred->Type)
            {
                case CRED_TYPE_DOMAIN_PASSWORD:
                    pEntry->Group = CMG_WINDOWS;
                    break;
                case CRED_TYPE_DOMAIN_CERTIFICATE:
                    pEntry->Group = CMG_CERTIFICATE;
                    break;
                case CRED_TYPE_GENERIC:
                    pEntry->Group = IsWebTarget(pCred->TargetName) ? CMG_WEB : CMG_GENERIC;
                    break;
                default:
                    continue;
            }
            pEntry->Type = pCred->Type;
            pEntry->Persist = pCred->Persist;
            pEntry->LastWritten = pCred->LastWritten;
            pEntry->pszTarget = DupString(pCred->TargetName);
            pEntry->pszUser = DupString(pCred->UserName);
            pEntry->pszComment = DupString(pCred->Comment);
            if (!pEntry->pszTarget || !pEntry->pszUser || !pEntry->pszComment)
            {
                HeapFree(GetProcessHeap(), 0, pEntry->pszTarget);
                HeapFree(GetProcessHeap(), 0, pEntry->pszUser);
                HeapFree(GetProcessHeap(), 0, pEntry->pszComment);
                ZeroMemory(pEntry, sizeof(*pEntry));
                continue;
            }
            cKept++;
        }
        g_cEntries = cKept;
    }
    CredFree(pCreds);
}

/* ---- Messages and the edit dialog --------------------------------------- */

static VOID
LoadText(UINT ids, PWSTR psz, UINT cch)
{
    if (!LoadStringW(g_hApplet, ids, psz, cch))
        psz[0] = UNICODE_NULL;
}

static int
MessageRes(HWND hwnd, UINT idText, UINT idTitle, UINT uType)
{
    WCHAR szText[256], szTitle[128];

    LoadText(idText, szText, _countof(szText));
    LoadText(idTitle, szTitle, _countof(szTitle));
    return MessageBoxW(hwnd, szText, szTitle, uType);
}

static INT_PTR CALLBACK
EditDlgProc(HWND hDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    PCREDEDIT pEdit = (PCREDEDIT)GetWindowLongPtrW(hDlg, DWLP_USER);

    switch (uMsg)
    {
        case WM_INITDIALOG:
        {
            WCHAR szTitle[128];

            pEdit = (PCREDEDIT)lParam;
            SetWindowLongPtrW(hDlg, DWLP_USER, (LONG_PTR)pEdit);

            LoadText(pEdit->bExisting ? IDS_EDIT_TITLE :
                     (pEdit->Type == CRED_TYPE_GENERIC ? IDS_ADD_GENERIC : IDS_ADD_WINDOWS),
                     szTitle, _countof(szTitle));
            SetWindowTextW(hDlg, szTitle);

            SendDlgItemMessageW(hDlg, IDC_TARGET, EM_LIMITTEXT, _countof(pEdit->szTarget) - 1, 0);
            SendDlgItemMessageW(hDlg, IDC_USER, EM_LIMITTEXT, _countof(pEdit->szUser) - 1, 0);
            SendDlgItemMessageW(hDlg, IDC_PASSWORD, EM_LIMITTEXT, CRED_MAX_CREDENTIAL_BLOB_SIZE / sizeof(WCHAR), 0);
            SetDlgItemTextW(hDlg, IDC_TARGET, pEdit->szTarget);
            SetDlgItemTextW(hDlg, IDC_USER, pEdit->szUser);
            SendDlgItemMessageW(hDlg, IDC_TARGET, EM_SETREADONLY, pEdit->bExisting, 0);
            ShowWindow(GetDlgItem(hDlg, IDC_KEEPHINT), pEdit->bExisting ? SW_SHOW : SW_HIDE);
            SetFocus(GetDlgItem(hDlg, pEdit->bExisting ? IDC_USER : IDC_TARGET));
            return FALSE;
        }

        case WM_COMMAND:
            switch (LOWORD(wParam))
            {
                case IDOK:
                {
                    CREDENTIALW Cred = { 0 };
                    WCHAR szPassword[CRED_MAX_CREDENTIAL_BLOB_SIZE / sizeof(WCHAR) + 1];
                    DWORD Flags = 0;
                    int cchPassword;
                    BOOL bOk;

                    GetDlgItemTextW(hDlg, IDC_TARGET, pEdit->szTarget, _countof(pEdit->szTarget));
                    GetDlgItemTextW(hDlg, IDC_USER, pEdit->szUser, _countof(pEdit->szUser));
                    cchPassword = GetDlgItemTextW(hDlg, IDC_PASSWORD, szPassword, _countof(szPassword));

                    if (!pEdit->szTarget[0] || !pEdit->szUser[0] || (!pEdit->bExisting && cchPassword == 0))
                    {
                        MessageRes(hDlg, IDS_ERR_NEEDED, IDS_CPLNAME, MB_OK | MB_ICONWARNING);
                        return TRUE;
                    }

                    PCREDENTIALW pStored = NULL;
                    PCREDENTIALW pCred = &Cred;
                    LPBYTE pOldBlob = NULL;
                    DWORD cbOldBlob = 0;

                    /* Editing starts from the stored credential, so what the page does not
                       show (comment, alias, attributes, flags) stays as its program wrote it */
                    if (pEdit->bExisting)
                    {
                        if (!CredReadW(pEdit->szTarget, pEdit->Type, 0, &pStored))
                        {
                            SecureZeroMemory(szPassword, sizeof(szPassword));
                            MessageRes(hDlg, IDS_ERR_SAVE, IDS_CPLNAME, MB_OK | MB_ICONERROR);
                            return TRUE;
                        }
                        pCred = pStored;
                        /* The stored password is wiped before its buffer is freed */
                        pOldBlob = pStored->CredentialBlob;
                        cbOldBlob = pStored->CredentialBlobSize;
                    }
                    else
                    {
                        Cred.Type = pEdit->Type;
                        Cred.TargetName = pEdit->szTarget;
                        Cred.Persist = pEdit->Persist;
                    }
                    pCred->UserName = pEdit->szUser;
                    if (cchPassword > 0)
                    {
                        pCred->CredentialBlob = (LPBYTE)szPassword;
                        pCred->CredentialBlobSize = (DWORD)cchPassword * sizeof(WCHAR);
                    }
                    else
                    {
                        /* Editing without a new password keeps the stored one */
                        Flags = CRED_PRESERVE_CREDENTIAL_BLOB;
                        pCred->CredentialBlob = NULL;
                        pCred->CredentialBlobSize = 0;
                    }

                    bOk = CredWriteW(pCred, Flags);
                    SecureZeroMemory(szPassword, sizeof(szPassword));
                    if (pOldBlob && cbOldBlob)
                        SecureZeroMemory(pOldBlob, cbOldBlob);
                    if (pStored)
                        CredFree(pStored);
                    if (!bOk)
                    {
                        MessageRes(hDlg, IDS_ERR_SAVE, IDS_CPLNAME, MB_OK | MB_ICONERROR);
                        return TRUE;
                    }
                    EndDialog(hDlg, IDOK);
                    return TRUE;
                }

                case IDCANCEL:
                    EndDialog(hDlg, IDCANCEL);
                    return TRUE;
            }
            break;
    }
    return FALSE;
}

/* Returns TRUE when a credential was written */
static BOOL
EditCredential(HWND hwnd, DWORD Type, const CM_ENTRY *pEntry)
{
    CREDEDIT Edit = { 0 };

    Edit.Type = Type;
    Edit.Persist = CRED_PERSIST_LOCAL_MACHINE;
    if (pEntry)
    {
        StringCchCopyW(Edit.szTarget, _countof(Edit.szTarget), pEntry->pszTarget);
        StringCchCopyW(Edit.szUser, _countof(Edit.szUser), pEntry->pszUser);
        Edit.Persist = pEntry->Persist;
        Edit.bExisting = TRUE;
    }
    return DialogBoxParamW(g_hApplet, MAKEINTRESOURCEW(IDD_EDIT), hwnd, EditDlgProc, (LPARAM)&Edit) == IDOK;
}

static BOOL
RemoveCredential(HWND hwnd, const CM_ENTRY *pEntry)
{
    if (MessageRes(hwnd, IDS_REMOVE_CONFIRM, IDS_REMOVE_TITLE, MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES)
        return FALSE;
    if (!CredDeleteW(pEntry->pszTarget, pEntry->Type, 0))
    {
        MessageRes(hwnd, IDS_ERR_REMOVE, IDS_CPLNAME, MB_OK | MB_ICONERROR);
        return FALSE;
    }
    return TRUE;
}

/* ---- Showing a password: the signed-in user proves who they are first ---- */

static PSID
TokenUserSid(HANDLE hToken)
{
    DWORD cb = 0;
    PTOKEN_USER pUser;
    PSID pSid = NULL;

    GetTokenInformation(hToken, TokenUser, NULL, 0, &cb);
    if (!cb)
        return NULL;
    pUser = (PTOKEN_USER)HeapAlloc(GetProcessHeap(), 0, cb);
    if (!pUser)
        return NULL;
    if (GetTokenInformation(hToken, TokenUser, pUser, cb, &cb))
    {
        DWORD cbSid = GetLengthSid(pUser->User.Sid);

        pSid = HeapAlloc(GetProcessHeap(), 0, cbSid);
        if (pSid && !CopySid(cbSid, pSid, pUser->User.Sid))
        {
            HeapFree(GetProcessHeap(), 0, pSid);
            pSid = NULL;
        }
    }
    HeapFree(GetProcessHeap(), 0, pUser);
    return pSid;
}

static BOOL
VerifySignedInUser(HWND hwnd)
{
    WCHAR szUser[CREDUI_MAX_USERNAME_LENGTH + 1], szPassword[CREDUI_MAX_PASSWORD_LENGTH + 1];
    WCHAR szName[CREDUI_MAX_USERNAME_LENGTH + 1], szDomain[CREDUI_MAX_DOMAIN_TARGET_LENGTH + 1];
    WCHAR szCaption[128], szMessage[256], szTarget[64];
    CREDUI_INFOW Info = { sizeof(Info) };
    HANDLE hSelf = NULL, hLogon = NULL;
    PSID pSelf = NULL, pLogon = NULL;
    DWORD cchUser = _countof(szUser);
    BOOL bSave = FALSE, bOk = FALSE;

    if (!GetUserNameExW(NameSamCompatible, szUser, &cchUser))
    {
        cchUser = _countof(szUser);
        if (!GetUserNameW(szUser, &cchUser))
            return FALSE;
    }
    szPassword[0] = UNICODE_NULL;

    LoadText(IDS_VERIFY_CAPTION, szCaption, _countof(szCaption));
    LoadText(IDS_VERIFY_MESSAGE, szMessage, _countof(szMessage));
    LoadText(IDS_CPLNAME, szTarget, _countof(szTarget));
    Info.hwndParent = hwnd;
    Info.pszCaptionText = szCaption;
    Info.pszMessageText = szMessage;

    if (CredUIPromptForCredentialsW(&Info, szTarget, NULL, 0, szUser, _countof(szUser), szPassword,
                                    _countof(szPassword), &bSave,
                                    CREDUI_FLAGS_DO_NOT_PERSIST | CREDUI_FLAGS_GENERIC_CREDENTIALS |
                                    CREDUI_FLAGS_KEEP_USERNAME | CREDUI_FLAGS_ALWAYS_SHOW_UI) != NO_ERROR)
    {
        SecureZeroMemory(szPassword, sizeof(szPassword));
        return FALSE;
    }

    szDomain[0] = UNICODE_NULL;
    if (CredUIParseUserNameW(szUser, szName, _countof(szName), szDomain, _countof(szDomain)) != NO_ERROR)
        StringCchCopyW(szName, _countof(szName), szUser);
    if (!szDomain[0])
        StringCchCopyW(szDomain, _countof(szDomain), L".");

    /* The password must belong to the account that runs this page */
    /* A network logon refuses a blank password (LimitBlankPasswordUse); the local
       interactive check accepts it, as the logon screen does */
    if (!LogonUserW(szName, szDomain, szPassword, LOGON32_LOGON_NETWORK, LOGON32_PROVIDER_DEFAULT, &hLogon) &&
        !szPassword[0])
    {
        hLogon = NULL;
        if (!LogonUserW(szName, szDomain, szPassword, LOGON32_LOGON_INTERACTIVE, LOGON32_PROVIDER_DEFAULT, &hLogon))
            hLogon = NULL;
    }
    if (hLogon && OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &hSelf))
    {
        pSelf = TokenUserSid(hSelf);
        pLogon = TokenUserSid(hLogon);
        bOk = pSelf && pLogon && EqualSid(pSelf, pLogon);
    }
    SecureZeroMemory(szPassword, sizeof(szPassword));

    if (pSelf)
        HeapFree(GetProcessHeap(), 0, pSelf);
    if (pLogon)
        HeapFree(GetProcessHeap(), 0, pLogon);
    if (hSelf)
        CloseHandle(hSelf);
    if (hLogon)
        CloseHandle(hLogon);
    if (!bOk)
        MessageRes(hwnd, IDS_VERIFY_FAILED, IDS_CPLNAME, MB_OK | MB_ICONWARNING);
    return bOk;
}

#define MAX_SHOWN   256

static BOOL
RevealPassword(HWND hwnd, CM_ENTRY *pEntry)
{
    PCREDENTIALW pCred = NULL;
    SIZE_T cch;

    if (pEntry->Group != CMG_WEB || pEntry->Type != CRED_TYPE_GENERIC)
        return FALSE;
    if (!VerifySignedInUser(hwnd))
        return FALSE;
    if (!CredReadW(pEntry->pszTarget, pEntry->Type, 0, &pCred))
    {
        MessageRes(hwnd, IDS_ERR_READ, IDS_CPLNAME, MB_OK | MB_ICONERROR);
        return FALSE;
    }

    cch = pCred->CredentialBlobSize / sizeof(WCHAR);
    if (cch > MAX_SHOWN)
        cch = MAX_SHOWN;
    for (SIZE_T i = 0; i < cch; i++)
    {
        if (!((PCWSTR)pCred->CredentialBlob)[i])
        {
            cch = i;
            break;
        }
    }
    pEntry->cbRevealed = (cch + 1) * sizeof(WCHAR);
    pEntry->pszRevealed = (PWSTR)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, pEntry->cbRevealed);
    if (pEntry->pszRevealed && cch)
        CopyMemory(pEntry->pszRevealed, pCred->CredentialBlob, cch * sizeof(WCHAR));
    if (!pEntry->pszRevealed)
        pEntry->cbRevealed = 0;
    if (pCred->CredentialBlob && pCred->CredentialBlobSize)
        SecureZeroMemory(pCred->CredentialBlob, pCred->CredentialBlobSize);
    CredFree(pCred);
    return pEntry->pszRevealed != NULL;
}

/* ---- The page ------------------------------------------------------------ */

typedef enum _CM_ACTION
{
    CMA_HOME,
    CMA_USERACCOUNTS,
    CMA_TILE_WEB,
    CMA_TILE_WINDOWS,
    CMA_ADD_WINDOWS,
    CMA_ADD_GENERIC,
    CMA_TOGGLE,
    CMA_SHOW,
    CMA_HIDE,
    CMA_EDIT,
    CMA_REMOVE
} CM_ACTION;

typedef struct _CM_HOT
{
    RECT rc;                /* client coordinates of the frame */
    CM_ACTION Action;
    int iEntry;
} CM_HOT;

#define MAX_HOT     512
static CM_HOT g_Hot[MAX_HOT];
static int g_cHot, g_iFocus = -1, g_iHover = -1;
static HFONT g_hFont, g_hFontBold, g_hFontHeading, g_hFontTile;
static HICON g_hIconWeb, g_hIconWindows;
static int g_iDpi = 96, g_yScroll, g_cyContent;
static HWND g_hwndFrame;
static BOOL g_bDone;

static BOOL g_bHighContrast;

#define CLR_LINK        (g_bHighContrast ? GetSysColor(COLOR_HOTLIGHT) : RGB(0x00, 0x66, 0xCC))
#define CLR_NAVY        (g_bHighContrast ? GetSysColor(COLOR_WINDOWTEXT) : RGB(0x1E, 0x39, 0x91))
#define CLR_GREY        (g_bHighContrast ? GetSysColor(COLOR_GRAYTEXT) : RGB(0x6D, 0x6D, 0x6D))
#define CLR_RULE        (g_bHighContrast ? GetSysColor(COLOR_WINDOWTEXT) : RGB(0xD9, 0xD9, 0xD9))
#define CLR_TILE_FILL   (g_bHighContrast ? GetSysColor(COLOR_HIGHLIGHT) : RGB(0xCC, 0xE8, 0xFF))
#define CLR_TILE_EDGE   (g_bHighContrast ? GetSysColor(COLOR_HIGHLIGHT) : RGB(0x26, 0x4F, 0x78))
#define CLR_TILE_HOT    (g_bHighContrast ? GetSysColor(COLOR_WINDOW) : RGB(0xE5, 0xF3, 0xFF))

#define LEFT_W          290
#define CONTENT_X       (LEFT_W + 46)
#define CONTENT_W       850
#define TILE_W          400
#define TILE_H          72

static int
Sc(int x)
{
    return MulDiv(x, g_iDpi, 96);
}

static VOID
AddHot(const RECT *prc, CM_ACTION Action, int iEntry)
{
    if (g_cHot < MAX_HOT)
    {
        g_Hot[g_cHot].rc = *prc;
        g_Hot[g_cHot].Action = Action;
        g_Hot[g_cHot].iEntry = iEntry;
        g_cHot++;
    }
}

static BOOL
IsHot(int iHot)
{
    return iHot >= 0 && (iHot == g_iHover || iHot == g_iFocus);
}

/* Draws text at x,y; returns its right edge. With bLink the text is a hot spot */
static int
DrawTextAt(HDC hdc, HFONT hFont, COLORREF cr, int x, int y, PCWSTR psz, BOOL bLink, CM_ACTION Action, int iEntry)
{
    SIZE size;
    RECT rc;
    HGDIOBJ hOld = SelectObject(hdc, hFont);

    GetTextExtentPoint32W(hdc, psz, (int)wcslen(psz), &size);
    SetRect(&rc, x, y, x + size.cx, y + size.cy);
    if (bLink)
    {
        int iHot = g_cHot;

        AddHot(&rc, Action, iEntry);
        if (IsHot(iHot))
        {
            LOGFONTW lf;
            HFONT hUnder;

            GetObjectW(hFont, sizeof(lf), &lf);
            lf.lfUnderline = TRUE;
            hUnder = CreateFontIndirectW(&lf);
            if (hUnder)
            {
                SelectObject(hdc, hUnder);
                SetTextColor(hdc, cr);
                TextOutW(hdc, x, y, psz, (int)wcslen(psz));
                SelectObject(hdc, hFont);
                DeleteObject(hUnder);
            }
            if (iHot == g_iFocus)
                DrawFocusRect(hdc, &rc);
            SelectObject(hdc, hOld);
            return rc.right;
        }
    }
    SetTextColor(hdc, cr);
    TextOutW(hdc, x, y, psz, (int)wcslen(psz));
    SelectObject(hdc, hOld);
    return rc.right;
}

static int
LineHeight(HDC hdc, HFONT hFont)
{
    TEXTMETRICW tm;
    HGDIOBJ hOld = SelectObject(hdc, hFont);

    GetTextMetricsW(hdc, &tm);
    SelectObject(hdc, hOld);
    return tm.tmHeight;
}

static VOID
DrawRule(HDC hdc, int x1, int x2, int y)
{
    HPEN hPen = CreatePen(PS_SOLID, 1, CLR_RULE);
    HGDIOBJ hOld = SelectObject(hdc, hPen);

    MoveToEx(hdc, x1, y, NULL);
    LineTo(hdc, x2, y);
    SelectObject(hdc, hOld);
    DeleteObject(hPen);
}

static VOID
DrawChevron(HDC hdc, int x, int y, BOOL bUp)
{
    HPEN hPen = CreatePen(PS_SOLID, 1, RGB(0x40, 0x40, 0x40));
    HGDIOBJ hOld = SelectObject(hdc, hPen);
    int d = Sc(5);

    if (bUp)
    {
        MoveToEx(hdc, x - d, y + d / 2, NULL);
        LineTo(hdc, x, y - d / 2);
        LineTo(hdc, x + d + 1, y + d / 2 + 1);
    }
    else
    {
        MoveToEx(hdc, x - d, y - d / 2, NULL);
        LineTo(hdc, x, y + d / 2);
        LineTo(hdc, x + d + 1, y - d / 2 - 1);
    }
    SelectObject(hdc, hOld);
    DeleteObject(hPen);
}

static VOID
DrawTile(HDC hdc, int x, int y, HICON hIcon, UINT idsText, BOOL bSelected, CM_ACTION Action)
{
    RECT rc;
    WCHAR szText[96];
    int iHot = g_cHot;

    SetRect(&rc, x, y, x + Sc(TILE_W), y + Sc(TILE_H));
    AddHot(&rc, Action, -1);
    if (bSelected || IsHot(iHot))
    {
        HBRUSH hbr = CreateSolidBrush(bSelected ? CLR_TILE_FILL : CLR_TILE_HOT);
        HPEN hPen = CreatePen(PS_SOLID, 1, bSelected ? CLR_TILE_EDGE : CLR_TILE_FILL);
        HGDIOBJ hOldBrush = SelectObject(hdc, hbr), hOldPen = SelectObject(hdc, hPen);

        Rectangle(hdc, rc.left, rc.top, rc.right, rc.bottom);
        SelectObject(hdc, hOldBrush);
        SelectObject(hdc, hOldPen);
        DeleteObject(hbr);
        DeleteObject(hPen);
    }
    if (iHot == g_iFocus)
    {
        RECT rcFocus = rc;

        InflateRect(&rcFocus, -Sc(3), -Sc(3));
        DrawFocusRect(hdc, &rcFocus);
    }
    if (hIcon)
        DrawIconEx(hdc, x + Sc(14), y + (Sc(TILE_H) - Sc(48)) / 2, hIcon, Sc(48), Sc(48), 0, NULL, DI_NORMAL);
    LoadText(idsText, szText, _countof(szText));
    DrawTextAt(hdc, g_hFontTile, GetSysColor(g_bHighContrast && bSelected ? COLOR_HIGHLIGHTTEXT : COLOR_WINDOWTEXT),
               x + Sc(70), y + (Sc(TILE_H) - LineHeight(hdc, g_hFontTile)) / 2, szText, FALSE, CMA_HOME, -1);
}

static VOID
FormatModified(const FILETIME *pft, PWSTR psz, UINT cch)
{
    WCHAR szFormat[64], szDate[64];
    FILETIME ftLocal;
    SYSTEMTIME st;

    LoadText(IDS_MODIFIED, szFormat, _countof(szFormat));
    szDate[0] = UNICODE_NULL;
    if (FileTimeToLocalFileTime(pft, &ftLocal) && FileTimeToSystemTime(&ftLocal, &st))
        GetDateFormatW(LOCALE_USER_DEFAULT, DATE_SHORTDATE, &st, NULL, szDate, _countof(szDate));
    StringCchPrintfW(psz, cch, szFormat, szDate);
}

/* One field line of an expanded entry: label, then value */
static int
DrawField(HDC hdc, int x, int y, UINT idsLabel, PCWSTR pszValue)
{
    WCHAR szLabel[96];
    int xValue;

    LoadText(idsLabel, szLabel, _countof(szLabel));
    xValue = DrawTextAt(hdc, g_hFont, GetSysColor(COLOR_WINDOWTEXT), x, y, szLabel, FALSE, CMA_HOME, -1);
    DrawTextAt(hdc, g_hFont, GetSysColor(COLOR_WINDOWTEXT), xValue + Sc(8), y, pszValue, FALSE, CMA_HOME, -1);
    return y + Sc(33);
}

static int
DrawEntry(HDC hdc, int x, int y, int cx, int iEntry)
{
    CM_ENTRY *pEntry = &g_pEntries[iEntry];
    WCHAR szText[128], szDots[] = L"\x2022\x2022\x2022\x2022\x2022\x2022\x2022\x2022";
    int cyLine = LineHeight(hdc, g_hFont), xLabel = x + Sc(39);
    RECT rcRow;
    int iHot = g_cHot;

    /* The header row toggles the details */
    SetRect(&rcRow, x, y, x + cx, y + Sc(40));
    AddHot(&rcRow, CMA_TOGGLE, iEntry);
    if (IsHot(iHot))
    {
        HBRUSH hbr = CreateSolidBrush(CLR_TILE_HOT);

        FillRect(hdc, &rcRow, hbr);
        DeleteObject(hbr);
        if (iHot == g_iFocus)
            DrawFocusRect(hdc, &rcRow);
    }
    DrawTextAt(hdc, g_hFont, CLR_LINK, x + Sc(6), y + (Sc(40) - cyLine) / 2, pEntry->pszTarget, FALSE, CMA_HOME, -1);
    if (pEntry->Group == CMG_WEB)
    {
        DrawTextAt(hdc, g_hFont, CLR_LINK, x + cx * 3 / 5, y + (Sc(40) - cyLine) / 2, pEntry->pszUser, FALSE, CMA_HOME, -1);
    }
    else
    {
        FormatModified(&pEntry->LastWritten, szText, _countof(szText));
        DrawTextAt(hdc, g_hFont, GetSysColor(COLOR_WINDOWTEXT), x + cx * 3 / 5, y + (Sc(40) - cyLine) / 2,
                   szText, FALSE, CMA_HOME, -1);
    }
    DrawChevron(hdc, x + cx - Sc(18), y + Sc(20), pEntry->bExpanded);
    y += Sc(40);

    if (pEntry->bExpanded)
    {
        int xRight;

        y += Sc(2);
        if (pEntry->Group == CMG_WEB)
        {
            y = DrawField(hdc, xLabel, y, IDS_FIELD_URL, pEntry->pszTarget);
            y = DrawField(hdc, xLabel, y, IDS_FIELD_USER, pEntry->pszUser);
            LoadText(pEntry->Persist == CRED_PERSIST_ENTERPRISE ? IDS_YES : IDS_NO, szText, _countof(szText));
            y = DrawField(hdc, xLabel, y, IDS_FIELD_ROAMING, szText);
            if (pEntry->pszComment[0])
                y = DrawField(hdc, xLabel, y, IDS_FIELD_SAVEDBY, pEntry->pszComment);
        }
        else
        {
            UINT idsPersist = IDS_PERSIST_LOCAL;

            if (pEntry->Persist == CRED_PERSIST_SESSION)
                idsPersist = IDS_PERSIST_SESSION;
            else if (pEntry->Persist == CRED_PERSIST_ENTERPRISE)
                idsPersist = IDS_PERSIST_ENTERPRISE;
            y = DrawField(hdc, xLabel, y, IDS_FIELD_ADDRESS, pEntry->pszTarget);
            y = DrawField(hdc, xLabel, y, IDS_FIELD_USER, pEntry->pszUser);
            LoadText(idsPersist, szText, _countof(szText));
            y = DrawField(hdc, xLabel, y, IDS_FIELD_PERSIST, szText);
        }

        /* Password: dots, or the value once the user proved who they are */
        LoadText(IDS_FIELD_PASSWORD, szText, _countof(szText));
        xRight = DrawTextAt(hdc, g_hFont, GetSysColor(COLOR_WINDOWTEXT), xLabel, y, szText, FALSE, CMA_HOME, -1);
        if (pEntry->Group == CMG_WEB)
        {
            xRight = DrawTextAt(hdc, g_hFont, GetSysColor(COLOR_WINDOWTEXT), xRight + Sc(10), y,
                                pEntry->pszRevealed ? pEntry->pszRevealed : szDots, FALSE, CMA_HOME, -1);
            LoadText(pEntry->pszRevealed ? IDS_HIDE : IDS_SHOW, szText, _countof(szText));
            DrawTextAt(hdc, g_hFont, CLR_LINK, xRight + Sc(14), y, szText, TRUE,
                       pEntry->pszRevealed ? CMA_HIDE : CMA_SHOW, iEntry);
        }
        else
        {
            /* Only web passwords are shown: Windows passwords stay with the system, and generic
               or certificate secrets are often binary tokens or a PIN */
            DrawTextAt(hdc, g_hFont, GetSysColor(COLOR_WINDOWTEXT), xRight + Sc(10), y, szDots, FALSE, CMA_HOME, -1);
        }
        y += Sc(31);

        xRight = xLabel;
        if (pEntry->Group != CMG_WEB && pEntry->Group != CMG_CERTIFICATE)
        {
            LoadText(IDS_EDIT, szText, _countof(szText));
            xRight = DrawTextAt(hdc, g_hFont, CLR_LINK, xLabel, y, szText, TRUE, CMA_EDIT, iEntry) + Sc(20);
        }
        LoadText(IDS_REMOVE, szText, _countof(szText));
        DrawTextAt(hdc, g_hFont, CLR_LINK, xRight, y, szText, TRUE, CMA_REMOVE, iEntry);
        y += cyLine + Sc(12);
    }

    DrawRule(hdc, x, x + cx, y);
    return y + 1;
}

/* A section: its heading, an optional link on the right, then its entries */
static int
DrawSection(HDC hdc, int x, int y, int cx, CM_GROUP Group, UINT idsHeading, UINT idsAdd, CM_ACTION AddAction)
{
    WCHAR szText[128];
    int cyLine = LineHeight(hdc, g_hFont), cFound = 0;

    LoadText(idsHeading, szText, _countof(szText));
    DrawTextAt(hdc, g_hFont, GetSysColor(COLOR_WINDOWTEXT), x, y, szText, FALSE, CMA_HOME, -1);
    if (idsAdd)
    {
        SIZE size;
        HGDIOBJ hOld = SelectObject(hdc, g_hFont);

        LoadText(idsAdd, szText, _countof(szText));
        GetTextExtentPoint32W(hdc, szText, (int)wcslen(szText), &size);
        SelectObject(hdc, hOld);
        DrawTextAt(hdc, g_hFont, CLR_LINK, x + cx - size.cx - Sc(6), y, szText, TRUE, AddAction, -1);
    }
    y += cyLine + Sc(8);
    DrawRule(hdc, x, x + cx, y);
    y += 1;

    for (DWORD i = 0; i < g_cEntries; i++)
    {
        if (g_pEntries[i].Group != Group)
            continue;
        y = DrawEntry(hdc, x, y, cx, (int)i);
        cFound++;
    }
    if (!cFound)
    {
        LoadText(Group == CMG_CERTIFICATE ? IDS_NO_CERTIFICATES :
                 (Group == CMG_WEB ? IDS_NO_WEB : IDS_NO_ENTRIES), szText, _countof(szText));
        DrawTextAt(hdc, g_hFont, CLR_GREY, x + Sc(6), y + Sc(10), szText, FALSE, CMA_HOME, -1);
        y += cyLine + Sc(20);
    }
    return y + Sc(30);
}

static VOID
PaintPage(HDC hdc, const RECT *prcClient)
{
    WCHAR szText[256];
    int y, x = Sc(CONTENT_X), cx, cyLine;
    HIGHCONTRASTW hc = { sizeof(hc) };

    g_bHighContrast = SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(hc), &hc, 0) &&
                      (hc.dwFlags & HCF_HIGHCONTRASTON);
    g_cHot = 0;
    SetBkMode(hdc, TRANSPARENT);
    FillRect(hdc, prcClient, GetSysColorBrush(COLOR_WINDOW));
    cyLine = LineHeight(hdc, g_hFont);
    cx = min(Sc(CONTENT_W), prcClient->right - x - Sc(40));
    if (cx < Sc(300))
        cx = Sc(300);

    /* Left pane: Control Panel Home at the top, See also at the bottom */
    LoadText(IDS_HOME, szText, _countof(szText));
    {
        RECT rcHome = { Sc(56), Sc(30) - g_yScroll, Sc(LEFT_W), Sc(30) - g_yScroll + cyLine * 2 + Sc(4) };
        HGDIOBJ hOld = SelectObject(hdc, g_hFont);
        int iHot = g_cHot;
        RECT rcCalc = rcHome;

        DrawTextW(hdc, szText, -1, &rcCalc, DT_WORDBREAK | DT_CALCRECT);
        rcHome.bottom = rcCalc.bottom;
        AddHot(&rcHome, CMA_HOME, -1);
        SetTextColor(hdc, CLR_NAVY);
        DrawTextW(hdc, szText, -1, &rcHome, DT_WORDBREAK);
        if (iHot == g_iFocus)
            DrawFocusRect(hdc, &rcHome);
        SelectObject(hdc, hOld);
    }
    {
        int ySee = max(prcClient->bottom - Sc(86), Sc(400) - g_yScroll);

        LoadText(IDS_SEEALSO, szText, _countof(szText));
        DrawTextAt(hdc, g_hFont, CLR_GREY, Sc(56), ySee, szText, FALSE, CMA_HOME, -1);
        LoadText(IDS_USERACCOUNTS, szText, _countof(szText));
        DrawTextAt(hdc, g_hFont, CLR_NAVY, Sc(56), ySee + Sc(36), szText, TRUE, CMA_USERACCOUNTS, -1);
    }

    /* Heading, subtitle and the two tiles */
    y = Sc(28) - g_yScroll;
    LoadText(IDS_HEADING, szText, _countof(szText));
    DrawTextAt(hdc, g_hFontHeading, CLR_NAVY, x, y, szText, FALSE, CMA_HOME, -1);
    y += LineHeight(hdc, g_hFontHeading) + Sc(12);
    LoadText(IDS_SUBTITLE, szText, _countof(szText));
    DrawTextAt(hdc, g_hFont, GetSysColor(COLOR_WINDOWTEXT), x, y, szText, FALSE, CMA_HOME, -1);
    y += cyLine + Sc(28);
    DrawTile(hdc, x + Sc(2), y, g_hIconWeb, IDS_TILE_WEB, g_bWebView, CMA_TILE_WEB);
    DrawTile(hdc, x + Sc(2) + Sc(TILE_W) + Sc(16), y, g_hIconWindows, IDS_TILE_WINDOWS, !g_bWebView, CMA_TILE_WINDOWS);
    y += Sc(TILE_H) + Sc(64);

    x += Sc(8);
    if (g_bWebView)
    {
        y = DrawSection(hdc, x, y, cx, CMG_WEB, IDS_SEC_WEB, 0, CMA_HOME);
    }
    else
    {
        y = DrawSection(hdc, x, y, cx, CMG_WINDOWS, IDS_SEC_WINDOWS, IDS_ADD_WINDOWS_LINK, CMA_ADD_WINDOWS);
        y = DrawSection(hdc, x, y, cx, CMG_CERTIFICATE, IDS_SEC_CERTIFICATE, 0, CMA_HOME);
        y = DrawSection(hdc, x, y, cx, CMG_GENERIC, IDS_SEC_GENERIC, IDS_ADD_GENERIC_LINK, CMA_ADD_GENERIC);
    }

    g_cyContent = y + g_yScroll + Sc(40);
    if (g_iFocus >= g_cHot)
        g_iFocus = g_cHot ? g_cHot - 1 : -1;
}

static VOID
UpdateScroll(HWND hwnd)
{
    SCROLLINFO si = { sizeof(si) };
    RECT rc;
    int yMax;

    GetClientRect(hwnd, &rc);
    yMax = max(0, g_cyContent - rc.bottom);
    if (g_yScroll > yMax)
        g_yScroll = yMax;
    si.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
    si.nMax = g_cyContent - 1;
    si.nPage = rc.bottom;
    si.nPos = g_yScroll;
    SetScrollInfo(hwnd, SB_VERT, &si, TRUE);
}

static VOID
ScrollTo(HWND hwnd, int yNew)
{
    RECT rc;

    GetClientRect(hwnd, &rc);
    yNew = max(0, min(yNew, max(0, g_cyContent - rc.bottom)));
    if (yNew == g_yScroll)
        return;
    g_yScroll = yNew;
    SetScrollPos(hwnd, SB_VERT, g_yScroll, TRUE);
    InvalidateRect(hwnd, NULL, FALSE);
}

static VOID
Refresh(HWND hwnd)
{
    InvalidateRect(hwnd, NULL, FALSE);
    UpdateWindow(hwnd);
    UpdateScroll(hwnd);
}

static VOID
Reload(HWND hwnd)
{
    LoadEntries();
    g_iFocus = -1;
    Refresh(hwnd);
}

static VOID
DoAction(HWND hwnd, int iHot)
{
    CM_HOT Hot;
    CM_ENTRY *pEntry;

    if (iHot < 0 || iHot >= g_cHot)
        return;
    Hot = g_Hot[iHot];
    pEntry = (Hot.iEntry >= 0 && (DWORD)Hot.iEntry < g_cEntries) ? &g_pEntries[Hot.iEntry] : NULL;

    switch (Hot.Action)
    {
        case CMA_HOME:
            ShellExecuteW(hwnd, NULL, L"control.exe", NULL, NULL, SW_SHOWNORMAL);
            break;
        case CMA_USERACCOUNTS:
            ShellExecuteW(hwnd, NULL, L"control.exe", L"/name Microsoft.UserAccounts", NULL, SW_SHOWNORMAL);
            break;
        case CMA_TILE_WEB:
        case CMA_TILE_WINDOWS:
            g_bWebView = Hot.Action == CMA_TILE_WEB;
            g_yScroll = 0;
            Refresh(hwnd);
            break;
        case CMA_ADD_WINDOWS:
            if (EditCredential(hwnd, CRED_TYPE_DOMAIN_PASSWORD, NULL))
                Reload(hwnd);
            break;
        case CMA_ADD_GENERIC:
            if (EditCredential(hwnd, CRED_TYPE_GENERIC, NULL))
                Reload(hwnd);
            break;
        case CMA_TOGGLE:
            if (pEntry)
            {
                pEntry->bExpanded = !pEntry->bExpanded;
                if (!pEntry->bExpanded)
                    HideRevealed(pEntry);
                Refresh(hwnd);
            }
            break;
        case CMA_SHOW:
            if (pEntry && RevealPassword(hwnd, pEntry))
                Refresh(hwnd);
            break;
        case CMA_HIDE:
            if (pEntry)
            {
                HideRevealed(pEntry);
                Refresh(hwnd);
            }
            break;
        case CMA_EDIT:
            if (pEntry && EditCredential(hwnd, pEntry->Type, pEntry))
                Reload(hwnd);
            break;
        case CMA_REMOVE:
            if (pEntry && RemoveCredential(hwnd, pEntry))
                Reload(hwnd);
            break;
    }
}

static int
HitTest(int x, int y)
{
    POINT pt = { x, y };

    for (int i = g_cHot - 1; i >= 0; i--)
    {
        if (PtInRect(&g_Hot[i].rc, pt))
            return i;
    }
    return -1;
}

/* Keeps the focused item on screen */
static VOID
FocusVisible(HWND hwnd)
{
    RECT rc;

    if (g_iFocus < 0 || g_iFocus >= g_cHot)
        return;
    GetClientRect(hwnd, &rc);
    if (g_Hot[g_iFocus].rc.top < 0)
        ScrollTo(hwnd, g_yScroll + g_Hot[g_iFocus].rc.top - Sc(10));
    else if (g_Hot[g_iFocus].rc.bottom > rc.bottom)
        ScrollTo(hwnd, g_yScroll + g_Hot[g_iFocus].rc.bottom - rc.bottom + Sc(10));
}

static LRESULT CALLBACK
FrameWndProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    switch (uMsg)
    {
        case WM_PAINT:
        {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            RECT rc;
            HDC hdcMem;
            HBITMAP hbm;
            HGDIOBJ hOld;

            GetClientRect(hwnd, &rc);
            hdcMem = CreateCompatibleDC(hdc);
            hbm = CreateCompatibleBitmap(hdc, max(rc.right, 1), max(rc.bottom, 1));
            hOld = SelectObject(hdcMem, hbm);
            PaintPage(hdcMem, &rc);
            BitBlt(hdc, 0, 0, rc.right, rc.bottom, hdcMem, 0, 0, SRCCOPY);
            SelectObject(hdcMem, hOld);
            DeleteObject(hbm);
            DeleteDC(hdcMem);
            EndPaint(hwnd, &ps);
            return 0;
        }

        case WM_ERASEBKGND:
            return TRUE;

        /* High contrast or another colour scheme: repaint with the new system colours */
        case WM_SYSCOLORCHANGE:
        case WM_THEMECHANGED:
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;

        case WM_SETTINGCHANGE:
            InvalidateRect(hwnd, NULL, FALSE);
            break;

        case WM_SIZE:
            InvalidateRect(hwnd, NULL, FALSE);
            UpdateWindow(hwnd);
            UpdateScroll(hwnd);
            return 0;

        case WM_VSCROLL:
        {
            SCROLLINFO si = { sizeof(si), SIF_ALL };
            int yNew = g_yScroll;

            GetScrollInfo(hwnd, SB_VERT, &si);
            switch (LOWORD(wParam))
            {
                case SB_LINEUP:         yNew -= Sc(40); break;
                case SB_LINEDOWN:       yNew += Sc(40); break;
                case SB_PAGEUP:         yNew -= (int)si.nPage; break;
                case SB_PAGEDOWN:       yNew += (int)si.nPage; break;
                case SB_THUMBTRACK:
                case SB_THUMBPOSITION:  yNew = si.nTrackPos; break;
                case SB_TOP:            yNew = 0; break;
                case SB_BOTTOM:         yNew = g_cyContent; break;
            }
            ScrollTo(hwnd, yNew);
            return 0;
        }

        case WM_MOUSEWHEEL:
            ScrollTo(hwnd, g_yScroll - MulDiv(GET_WHEEL_DELTA_WPARAM(wParam), Sc(120), WHEEL_DELTA));
            return 0;

        case WM_MOUSEMOVE:
        {
            int iHot = HitTest((short)LOWORD(lParam), (short)HIWORD(lParam));

            if (iHot != g_iHover)
            {
                TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, hwnd, 0 };

                g_iHover = iHot;
                TrackMouseEvent(&tme);
                InvalidateRect(hwnd, NULL, FALSE);
            }
            return 0;
        }

        case WM_MOUSELEAVE:
            if (g_iHover >= 0)
            {
                g_iHover = -1;
                InvalidateRect(hwnd, NULL, FALSE);
            }
            return 0;

        case WM_SETCURSOR:
            if (LOWORD(lParam) == HTCLIENT && g_iHover >= 0)
            {
                SetCursor(LoadCursorW(NULL, (PCWSTR)IDC_HAND));
                return TRUE;
            }
            break;

        case WM_LBUTTONUP:
        {
            int iHot = HitTest((short)LOWORD(lParam), (short)HIWORD(lParam));

            if (iHot >= 0)
            {
                g_iFocus = iHot;
                DoAction(hwnd, iHot);
            }
            return 0;
        }

        case WM_KEYDOWN:
            switch (wParam)
            {
                case VK_TAB:
                    if (g_cHot)
                    {
                        BOOL bBack = GetKeyState(VK_SHIFT) < 0;

                        if (g_iFocus < 0)
                            g_iFocus = bBack ? g_cHot - 1 : 0;
                        else
                            g_iFocus = (g_iFocus + (bBack ? g_cHot - 1 : 1)) % g_cHot;
                        InvalidateRect(hwnd, NULL, FALSE);
                        UpdateWindow(hwnd);
                        FocusVisible(hwnd);
                    }
                    return 0;
                case VK_RETURN:
                case VK_SPACE:
                    DoAction(hwnd, g_iFocus);
                    return 0;
                case VK_ESCAPE:
                    DestroyWindow(hwnd);
                    return 0;
                case VK_UP:
                    ScrollTo(hwnd, g_yScroll - Sc(40));
                    return 0;
                case VK_DOWN:
                    ScrollTo(hwnd, g_yScroll + Sc(40));
                    return 0;
                case VK_PRIOR:
                    SendMessageW(hwnd, WM_VSCROLL, SB_PAGEUP, 0);
                    return 0;
                case VK_NEXT:
                    SendMessageW(hwnd, WM_VSCROLL, SB_PAGEDOWN, 0);
                    return 0;
            }
            break;

        case WM_GETMINMAXINFO:
        {
            MINMAXINFO *pmmi = (MINMAXINFO *)lParam;

            pmmi->ptMinTrackSize.x = Sc(CONTENT_X + 2 * TILE_W / 2 + 120);
            pmmi->ptMinTrackSize.y = Sc(420);
            return 0;
        }

        case WM_DESTROY:
            g_bDone = TRUE;
            return 0;
    }
    return DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

static BOOL
CreateFonts(VOID)
{
    NONCLIENTMETRICSW ncm = { sizeof(ncm) };
    LOGFONTW lf;

    if (!SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0))
        return FALSE;
    lf = ncm.lfMessageFont;
    g_hFont = CreateFontIndirectW(&lf);
    lf.lfWeight = FW_BOLD;
    g_hFontBold = CreateFontIndirectW(&lf);
    lf.lfHeight = lf.lfHeight * 7 / 6;
    g_hFontTile = CreateFontIndirectW(&lf);
    lf = ncm.lfMessageFont;
    lf.lfHeight = lf.lfHeight * 3 / 2;
    g_hFontHeading = CreateFontIndirectW(&lf);
    return g_hFont && g_hFontBold && g_hFontTile && g_hFontHeading;
}

static HICON
LoadStockIcon(SHSTOCKICONID Id)
{
    typedef HRESULT (WINAPI *PFNSHGETSTOCKICONINFO)(SHSTOCKICONID, UINT, SHSTOCKICONINFO *);
    HMODULE hShell32 = GetModuleHandleW(L"shell32.dll");
    PFNSHGETSTOCKICONINFO pfn = hShell32 ? (PFNSHGETSTOCKICONINFO)GetProcAddress(hShell32, "SHGetStockIconInfo") : NULL;
    SHSTOCKICONINFO sii = { sizeof(sii) };

    if (pfn && SUCCEEDED(pfn(Id, SHGSI_ICON | SHGSI_LARGEICON, &sii)))
        return sii.hIcon;
    return NULL;
}

static VOID
ShowCredentialManager(HWND hwndParent)
{
    WNDCLASSEXW wc = { sizeof(wc) };
    WCHAR szTitle[96];
    HDC hdc;
    MSG msg;
    BOOL bQuit = FALSE;
    WPARAM QuitCode = 0;

    /* Opened again while it is open: bring the open page forward */
    if (g_hwndFrame)
    {
        SetForegroundWindow(g_hwndFrame);
        return;
    }
    hdc = GetDC(NULL);
    g_iDpi = GetDeviceCaps(hdc, LOGPIXELSY);
    ReleaseDC(NULL, hdc);
    if (g_iDpi <= 0)
        g_iDpi = 96;
    g_bWebView = TRUE;
    g_yScroll = 0;
    g_iFocus = g_iHover = -1;
    g_bDone = FALSE;

    /* This page has its own top-level window, so the Control_RunDLL host must not keep a taskbar button */
    {
        WCHAR szHostClass[16];

        if (hwndParent && GetClassNameW(hwndParent, szHostClass, _countof(szHostClass)) &&
            _wcsicmp(szHostClass, L"RunDLL") == 0)
            ShowWindow(hwndParent, SW_HIDE);
    }

    if (!CreateFonts())
        goto Cleanup;
    g_hIconWeb = LoadStockIcon(SIID_INTERNET);
    g_hIconWindows = LoadStockIcon(SIID_DESKTOPPC);
    LoadEntries();

    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = FrameWndProc;
    wc.hInstance = g_hApplet;
    wc.hIcon = LoadIconW(g_hApplet, MAKEINTRESOURCEW(IDI_CPLICON));
    wc.hIconSm = (HICON)LoadImageW(g_hApplet, MAKEINTRESOURCEW(IDI_CPLICON), IMAGE_ICON,
                                   GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_SHARED);
    wc.hCursor = LoadCursorW(NULL, (PCWSTR)IDC_ARROW);
    wc.lpszClassName = FRAME_CLASS;
    RegisterClassExW(&wc);

    LoadText(IDS_CPLNAME, szTitle, _countof(szTitle));
    g_hwndFrame = CreateWindowExW(0, FRAME_CLASS, szTitle, WS_OVERLAPPEDWINDOW | WS_VSCROLL,
                                  CW_USEDEFAULT, CW_USEDEFAULT, Sc(1240), Sc(760), NULL, NULL, g_hApplet, NULL);
    if (!g_hwndFrame)
        goto Cleanup;

    /* Keep the whole page, See also included, inside the work area of small screens */
    {
        MONITORINFO mi = { sizeof(mi) };
        RECT rcFrame;

        GetWindowRect(g_hwndFrame, &rcFrame);
        if (GetMonitorInfoW(MonitorFromWindow(g_hwndFrame, MONITOR_DEFAULTTONEAREST), &mi))
        {
            LONG cxWork = mi.rcWork.right - mi.rcWork.left, cyWork = mi.rcWork.bottom - mi.rcWork.top;
            LONG cx = min(rcFrame.right - rcFrame.left, cxWork), cy = min(rcFrame.bottom - rcFrame.top, cyWork);

            SetWindowPos(g_hwndFrame, NULL, mi.rcWork.left + (cxWork - cx) / 2, mi.rcWork.top + (cyWork - cy) / 2,
                         cx, cy, SWP_NOZORDER | SWP_NOACTIVATE);
        }
    }
    ShowWindow(g_hwndFrame, SW_SHOWNORMAL);
    UpdateWindow(g_hwndFrame);
    UpdateScroll(g_hwndFrame);

    while (!g_bDone)
    {
        BOOL bRet = GetMessageW(&msg, NULL, 0, 0);

        if (bRet <= 0)
        {
            /* The host is quitting: close the page, then hand the quit back */
            bQuit = bRet == 0;
            QuitCode = msg.wParam;
            if (IsWindow(g_hwndFrame))
                DestroyWindow(g_hwndFrame);
            break;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

Cleanup:
    FreeEntries();
    if (g_hIconWeb)
        DestroyIcon(g_hIconWeb);
    if (g_hIconWindows)
        DestroyIcon(g_hIconWindows);
    g_hIconWeb = g_hIconWindows = NULL;
    if (g_hFont)
        DeleteObject(g_hFont);
    if (g_hFontBold)
        DeleteObject(g_hFontBold);
    if (g_hFontTile)
        DeleteObject(g_hFontTile);
    if (g_hFontHeading)
        DeleteObject(g_hFontHeading);
    g_hFont = g_hFontBold = g_hFontTile = g_hFontHeading = NULL;
    g_hwndFrame = NULL;
    UnregisterClassW(FRAME_CLASS, g_hApplet);
    if (bQuit)
        PostQuitMessage((int)QuitCode);
}

LONG CALLBACK
CPlApplet(HWND hwndCPl, UINT uMsg, [[maybe_unused]] LPARAM lParam1, LPARAM lParam2)
{
    switch (uMsg)
    {
        case CPL_INIT:
            return TRUE;

        case CPL_GETCOUNT:
            return 1;

        case CPL_INQUIRE:
        {
            CPLINFO *pInfo = (CPLINFO *)lParam2;

            pInfo->lData = 0;
            pInfo->idIcon = IDI_CPLICON;
            pInfo->idName = IDS_CPLNAME;
            pInfo->idInfo = IDS_CPLDESCRIPTION;
            break;
        }

        case CPL_DBLCLK:
            ShowCredentialManager(hwndCPl);
            break;
    }
    return 0;
}

BOOL WINAPI
DllMain(HINSTANCE hinstDLL, DWORD dwReason, [[maybe_unused]] LPVOID lpvReserved)
{
    if (dwReason == DLL_PROCESS_ATTACH)
    {
        g_hApplet = hinstDLL;
        DisableThreadLibraryCalls(hinstDLL);
    }
    return TRUE;
}
