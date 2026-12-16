/*
 * PROJECT:     Orosi Troubleshooting
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Control Panel item: built-in troubleshooters that check and fix common problems
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#define COBJMACROS
#include <stdarg.h>
#include <windef.h>
#include <winbase.h>
#include <wingdi.h>
#include <winuser.h>
#include <winsvc.h>
#include <winspool.h>
#include <winsock2.h>
#include <iphlpapi.h>
#include <commctrl.h>
#include <objbase.h>
#include <initguid.h>
#include <mmdeviceapi.h>
#include <stdlib.h>
#include <shellapi.h>
#include <shlobj.h>
#include <cpl.h>
#include <strsafe.h>

#include "resource.h"

#ifndef BCM_SETSHIELD
#define BCM_SETSHIELD (0x1600 + 0x000C)
#endif

static HINSTANCE g_hApplet;

#define WM_APP_FIXED    (WM_APP + 1)    /* the fix thread is done */
#define WM_APP_RECHECK  (WM_APP + 2)    /* the elevated copy has exited */
static BOOL g_bAdmin;     /* the fixes that need an administrator can run */

/* ---- Findings ------------------------------------------------------------ */

typedef BOOL (*FIXPROC)(LPARAM);

typedef struct _FINDING
{
    UINT idCheck;           /* what was checked */
    WCHAR szResult[160];    /* what was found */
    BOOL bProblem;
    FIXPROC pfnFix;         /* NULL when the troubleshooter cannot fix it */
    LPARAM lFix;
    BOOL bNeedsAdmin;       /* the fix changes services or the network */
} FINDING;

typedef struct _RUN
{
    FINDING Items[8];
    UINT cItems;
} RUN;

static FINDING *
AddFinding(RUN *pRun, UINT idCheck, BOOL bProblem, UINT idResult, PCWSTR pszArg)
{
    FINDING *pItem;
    WCHAR szFormat[160];

    if (pRun->cItems >= _countof(pRun->Items))
        return NULL;
    pItem = &pRun->Items[pRun->cItems++];
    ZeroMemory(pItem, sizeof(*pItem));
    pItem->idCheck = idCheck;
    pItem->bProblem = bProblem;
    LoadStringW(g_hApplet, idResult, szFormat, _countof(szFormat));
    StringCchPrintfW(pItem->szResult, _countof(pItem->szResult), szFormat, pszArg ? pszArg : L"");
    return pItem;
}

/* ---- Services ------------------------------------------------------------ */

static const PCWSTR g_ServiceNames[] = { L"Dhcp", L"Dnscache", L"AudioSrv", L"Spooler", L"wuauserv" };
enum { SVC_DHCP, SVC_DNS, SVC_AUDIO, SVC_SPOOLER, SVC_UPDATE };

/* FALSE when the service is not installed */
static BOOL
QueryService(PCWSTR pszName, DWORD *pState, DWORD *pStartType)
{
    SC_HANDLE hScm = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);
    SC_HANDLE hSvc;
    SERVICE_STATUS Status;
    BYTE Buffer[8192];
    DWORD cb;
    BOOL bOk = FALSE;

    if (!hScm)
        return FALSE;
    hSvc = OpenServiceW(hScm, pszName, SERVICE_QUERY_STATUS | SERVICE_QUERY_CONFIG);
    if (hSvc)
    {
        bOk = QueryServiceStatus(hSvc, &Status);
        *pState = bOk ? Status.dwCurrentState : SERVICE_STOPPED;
        *pStartType = SERVICE_DEMAND_START;
        if (QueryServiceConfigW(hSvc, (LPQUERY_SERVICE_CONFIGW)Buffer, sizeof(Buffer), &cb))
            *pStartType = ((LPQUERY_SERVICE_CONFIGW)Buffer)->dwStartType;
        CloseServiceHandle(hSvc);
    }
    CloseServiceHandle(hScm);
    return bOk;
}

/* Starts the service (enabling it first when it is disabled) and waits for it */
static BOOL
FixService(LPARAM lIndex)
{
    SC_HANDLE hScm = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);
    SC_HANDLE hSvc;
    SERVICE_STATUS Status;
    BOOL bOk = FALSE;
    DWORD dwError = ERROR_SUCCESS;

    if (!hScm)
        return FALSE;
    hSvc = OpenServiceW(hScm, g_ServiceNames[lIndex], SERVICE_START | SERVICE_QUERY_STATUS | SERVICE_CHANGE_CONFIG);
    if (!hSvc)
        dwError = GetLastError();
    if (hSvc)
    {
        DWORD State, StartType;

        if (QueryService(g_ServiceNames[lIndex], &State, &StartType) && StartType == SERVICE_DISABLED)
        {
            ChangeServiceConfigW(hSvc, SERVICE_NO_CHANGE, SERVICE_DEMAND_START, SERVICE_NO_CHANGE,
                                 NULL, NULL, NULL, NULL, NULL, NULL, NULL);
        }
        if (!StartServiceW(hSvc, 0, NULL) && GetLastError() != ERROR_SERVICE_ALREADY_RUNNING)
        {
            dwError = GetLastError();
        }
        else
        {
            for (int i = 0; i < 40; i++)
            {
                if (QueryServiceStatus(hSvc, &Status) && Status.dwCurrentState == SERVICE_RUNNING)
                {
                    bOk = TRUE;
                    break;
                }
                Sleep(250);
            }
            if (!bOk)
                dwError = ERROR_SERVICE_REQUEST_TIMEOUT;
        }
        CloseServiceHandle(hSvc);
    }
    CloseServiceHandle(hScm);
    SetLastError(bOk ? ERROR_SUCCESS : dwError);
    return bOk;
}

/* A service the troubleshooter needs running */
static VOID
CheckRunning(RUN *pRun, UINT idCheck, int iService)
{
    DWORD State, StartType;
    FINDING *pItem;

    if (!QueryService(g_ServiceNames[iService], &State, &StartType))
    {
        AddFinding(pRun, idCheck, TRUE, IDS_R_SVC_MISSING, NULL);
        return;
    }
    if (State == SERVICE_RUNNING)
    {
        AddFinding(pRun, idCheck, FALSE, IDS_R_SVC_RUNNING, NULL);
        return;
    }
    pItem = AddFinding(pRun, idCheck, TRUE, StartType == SERVICE_DISABLED ? IDS_R_SVC_DISABLED : IDS_R_SVC_STOPPED, NULL);
    if (pItem)
    {
        pItem->pfnFix = FixService;
        pItem->lFix = iService;
        pItem->bNeedsAdmin = TRUE;
    }
}

/* ---- Network ------------------------------------------------------------- */

static BOOL
FixRenew([[maybe_unused]] LPARAM lUnused)
{
    PIP_INTERFACE_INFO pInfo;
    ULONG cb = 0;
    BOOL bAny = FALSE;
    DWORD dwError = ERROR_NOT_FOUND;

    DWORD dwSize = GetInterfaceInfo(NULL, &cb);

    if (dwSize != ERROR_INSUFFICIENT_BUFFER)
    {
        SetLastError(dwSize == NO_ERROR ? ERROR_NOT_FOUND : dwSize);
        return FALSE;
    }
    pInfo = HeapAlloc(GetProcessHeap(), 0, cb);
    if (!pInfo)
    {
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return FALSE;
    }
    if (GetInterfaceInfo(pInfo, &cb) == NO_ERROR)
    {
        for (LONG i = 0; i < pInfo->NumAdapters; i++)
        {
            DWORD dwResult = IpRenewAddress(&pInfo->Adapter[i]);

            if (dwResult == NO_ERROR)
                bAny = TRUE;
            else
                dwError = dwResult;
        }
    }
    HeapFree(GetProcessHeap(), 0, pInfo);
    SetLastError(bAny ? ERROR_SUCCESS : dwError);
    return bAny;
}

static VOID
RunNetwork(RUN *pRun)
{
    PIP_ADAPTER_ADDRESSES pList, pUp = NULL;
    ULONG cb = 16 * 1024;
    BOOL bAddress = FALSE, bGateway = FALSE, bDhcp = FALSE;
    FINDING *pItem;

    ULONG Result = ERROR_BUFFER_OVERFLOW;

    /* The list grows with the adapters: ask again with the size it reports */
    pList = NULL;
    for (int Try = 0; Try < 4 && Result == ERROR_BUFFER_OVERFLOW; Try++)
    {
        if (pList)
            HeapFree(GetProcessHeap(), 0, pList);
        pList = HeapAlloc(GetProcessHeap(), 0, cb);
        if (!pList)
            break;
        Result = GetAdaptersAddresses(AF_INET, GAA_FLAG_INCLUDE_GATEWAYS | GAA_FLAG_SKIP_ANYCAST |
                                      GAA_FLAG_SKIP_MULTICAST, NULL, pList, &cb);
    }
    if (pList && Result == NO_ERROR)
    {
        for (PIP_ADAPTER_ADDRESSES p = pList; p; p = p->Next)
        {
            if (p->IfType == IF_TYPE_SOFTWARE_LOOPBACK || p->OperStatus != IfOperStatusUp)
                continue;
            if (!pUp)
                pUp = p;
            bDhcp |= (p->Flags & IP_ADAPTER_DHCP_ENABLED) != 0;
            for (PIP_ADAPTER_UNICAST_ADDRESS a = p->FirstUnicastAddress; a; a = a->Next)
            {
                SOCKADDR_IN *pSin = (SOCKADDR_IN *)a->Address.lpSockaddr;

                /* 169.254.x.x is what an adapter takes when DHCP did not answer */
                if (pSin->sin_family == AF_INET &&
                    (pSin->sin_addr.S_un.S_un_b.s_b1 != 169 || pSin->sin_addr.S_un.S_un_b.s_b2 != 254))
                {
                    bAddress = TRUE;
                    pUp = p;
                }
            }
            if (p->FirstGatewayAddress)
                bGateway = TRUE;
        }
    }

    if (pUp)
        AddFinding(pRun, IDS_C_ADAPTER, FALSE, IDS_R_ADAPTER_UP, pUp->FriendlyName);
    else
        AddFinding(pRun, IDS_C_ADAPTER, TRUE, IDS_R_ADAPTER_DOWN, NULL);

    if (pUp)
    {
        pItem = AddFinding(pRun, IDS_C_ADDRESS, !bAddress, bAddress ? IDS_R_ADDRESS_OK : IDS_R_ADDRESS_NONE, NULL);
        if (pItem && !bAddress && bDhcp)
        {
            pItem->pfnFix = FixRenew;
            pItem->bNeedsAdmin = TRUE;
        }
        AddFinding(pRun, IDS_C_GATEWAY, !bGateway, bGateway ? IDS_R_GATEWAY_OK : IDS_R_GATEWAY_NONE, NULL);
    }
    if (pList)
        HeapFree(GetProcessHeap(), 0, pList);

    CheckRunning(pRun, IDS_C_SVC_DHCP, SVC_DHCP);
    CheckRunning(pRun, IDS_C_SVC_DNS, SVC_DNS);
}

/* ---- Audio --------------------------------------------------------------- */

static VOID
RunAudio(RUN *pRun)
{
    IMMDeviceEnumerator *pEnum = NULL;
    IMMDevice *pDevice = NULL;
    BOOL bDevice = FALSE;
    HRESULT hrInit = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);

    CheckRunning(pRun, IDS_C_SVC_AUDIO, SVC_AUDIO);

    if (SUCCEEDED(CoCreateInstance(&CLSID_MMDeviceEnumerator, NULL, CLSCTX_INPROC_SERVER,
                                   &IID_IMMDeviceEnumerator, (void **)&pEnum)))
    {
        if (SUCCEEDED(IMMDeviceEnumerator_GetDefaultAudioEndpoint(pEnum, eRender, eMultimedia, &pDevice)))
        {
            bDevice = TRUE;
            IMMDevice_Release(pDevice);
        }
        IMMDeviceEnumerator_Release(pEnum);
    }
    if (SUCCEEDED(hrInit))
        CoUninitialize();
    AddFinding(pRun, IDS_C_OUTPUT, !bDevice, bDevice ? IDS_R_OUTPUT_OK : IDS_R_OUTPUT_NONE, NULL);
}

/* ---- Printer ------------------------------------------------------------- */

static DWORD
CountPrinters(PWSTR pszFirst, DWORD cchFirst)
{
    DWORD cb = 0, Count = 0;
    PRINTER_INFO_4W *pInfo;

    EnumPrintersW(PRINTER_ENUM_LOCAL | PRINTER_ENUM_CONNECTIONS, NULL, 4, NULL, 0, &cb, &Count);
    if (!cb)
        return 0;
    pInfo = HeapAlloc(GetProcessHeap(), 0, cb);
    if (!pInfo)
        return 0;
    if (!EnumPrintersW(PRINTER_ENUM_LOCAL | PRINTER_ENUM_CONNECTIONS, NULL, 4, (LPBYTE)pInfo, cb, &cb, &Count))
        Count = 0;
    if (Count && pszFirst)
        StringCchCopyW(pszFirst, cchFirst, pInfo[0].pPrinterName);
    HeapFree(GetProcessHeap(), 0, pInfo);
    return Count;
}

static BOOL
FixDefaultPrinter([[maybe_unused]] LPARAM lUnused)
{
    WCHAR szFirst[MAX_PATH];

    return CountPrinters(szFirst, _countof(szFirst)) && SetDefaultPrinterW(szFirst);
}

static VOID
RunPrinter(RUN *pRun)
{
    DWORD State, StartType;
    WCHAR szName[MAX_PATH], szCount[16];
    DWORD cch = _countof(szName), Count;
    FINDING *pItem;

    CheckRunning(pRun, IDS_C_SVC_SPOOLER, SVC_SPOOLER);
    if (!QueryService(g_ServiceNames[SVC_SPOOLER], &State, &StartType) || State != SERVICE_RUNNING)
        return;     /* the rest needs the spooler */

    Count = CountPrinters(NULL, 0);
    StringCchPrintfW(szCount, _countof(szCount), L"%lu", Count);
    AddFinding(pRun, IDS_C_PRINTERS, Count == 0, Count ? IDS_R_PRINTERS_OK : IDS_R_PRINTERS_NONE, szCount);
    if (!Count)
        return;

    if (GetDefaultPrinterW(szName, &cch))
    {
        AddFinding(pRun, IDS_C_DEFAULT, FALSE, IDS_R_DEFAULT_OK, szName);
    }
    else
    {
        pItem = AddFinding(pRun, IDS_C_DEFAULT, TRUE, IDS_R_DEFAULT_NONE, NULL);
        if (pItem)
            pItem->pfnFix = FixDefaultPrinter;
    }
}

/* ---- Update -------------------------------------------------------------- */

static VOID
RunUpdate(RUN *pRun)
{
    DWORD State, StartType;
    FINDING *pItem;

    /* The update service starts on demand: stopped is normal, disabled is not */
    if (!QueryService(g_ServiceNames[SVC_UPDATE], &State, &StartType))
    {
        AddFinding(pRun, IDS_C_SVC_UPDATE, TRUE, IDS_R_SVC_MISSING, NULL);
        return;
    }
    if (StartType != SERVICE_DISABLED)
    {
        AddFinding(pRun, IDS_C_SVC_UPDATE, FALSE, IDS_R_SVC_CANSTART, NULL);
        return;
    }
    pItem = AddFinding(pRun, IDS_C_SVC_UPDATE, TRUE, IDS_R_SVC_DISABLED, NULL);
    if (pItem)
    {
        pItem->pfnFix = FixService;
        pItem->lFix = SVC_UPDATE;
        pItem->bNeedsAdmin = TRUE;
    }
}

/* ---- Troubleshooters ----------------------------------------------------- */

typedef struct _TROUBLESHOOTER
{
    UINT idName;
    UINT idDescription;
    VOID (*pfnRun)(RUN *);
    BOOL bAdmin;            /* its fixes change services or the network: it runs elevated */
} TROUBLESHOOTER;

static const TROUBLESHOOTER g_Troubleshooters[] =
{
    { IDS_T_NETWORK, IDS_D_NETWORK, RunNetwork, TRUE },
    { IDS_T_AUDIO, IDS_D_AUDIO, RunAudio, FALSE },
    { IDS_T_PRINTER, IDS_D_PRINTER, RunPrinter, FALSE },
    { IDS_T_UPDATE, IDS_D_UPDATE, RunUpdate, TRUE },
};

typedef struct _RESULTCTX
{
    const TROUBLESHOOTER *pTs;
    RUN Run;
    UINT FailedChecks[8];   /* checks whose fix failed in the last Fix problems */
    DWORD FailedErrors[8];
    UINT cFailed;
    HWND hDlg;
    BOOL bFixOnOpen;        /* started elevated to apply the fixes */
    BOOL bAdminFixes;       /* some fixes wait for an administrator */
} RESULTCTX;

static VOID
AppendRes(FINDING *pItem, UINT idText, DWORD dwArg)
{
    WCHAR szFormat[128], szText[160];

    LoadStringW(g_hApplet, idText, szFormat, _countof(szFormat));
    StringCchPrintfW(szText, _countof(szText), szFormat, dwArg);
    StringCchCatW(pItem->szResult, _countof(pItem->szResult), L" ");
    StringCchCatW(pItem->szResult, _countof(pItem->szResult), szText);
}

static VOID
ShowRun(HWND hDlg, RESULTCTX *pCtx)
{
    HWND hList = GetDlgItem(hDlg, IDC_RESULTS);
    WCHAR szText[160];
    BOOL bFixable = FALSE, bProblem = FALSE;
    HCURSOR hOld = SetCursor(LoadCursorW(NULL, (LPCWSTR)IDC_WAIT));

    BOOL bFailed = FALSE, bAdminFixes = FALSE;

    ZeroMemory(&pCtx->Run, sizeof(pCtx->Run));
    pCtx->pTs->pfnRun(&pCtx->Run);
    SetCursor(hOld);

    for (UINT i = 0; i < pCtx->Run.cItems; i++)
    {
        FINDING *pItem = &pCtx->Run.Items[i];

        if (!pItem->bProblem)
            continue;
        /* A standard user cannot start services or renew the address: say so, offer no button */
        if (pItem->pfnFix && pItem->bNeedsAdmin && !g_bAdmin)
        {
            pItem->pfnFix = NULL;
            AppendRes(pItem, IDS_R_NEEDS_ADMIN, 0);
            bAdminFixes = TRUE;
        }
        /* A fix that was tried and did not work says why */
        for (UINT j = 0; j < pCtx->cFailed; j++)
        {
            if (pCtx->FailedChecks[j] != pItem->idCheck)
                continue;
            if (pCtx->FailedErrors[j] == ERROR_ACCESS_DENIED)
                AppendRes(pItem, IDS_R_FIX_DENIED, 0);
            else
                AppendRes(pItem, IDS_R_FIX_FAILED, pCtx->FailedErrors[j]);
            pItem->pfnFix = NULL;
            bFailed = TRUE;
        }
    }

    ListView_DeleteAllItems(hList);
    for (UINT i = 0; i < pCtx->Run.cItems; i++)
    {
        FINDING *pItem = &pCtx->Run.Items[i];
        LVITEMW lvi = { LVIF_TEXT | LVIF_IMAGE, (int)i };
        int iItem;

        LoadStringW(g_hApplet, pItem->idCheck, szText, _countof(szText));
        lvi.pszText = szText;
        lvi.iImage = pItem->bProblem ? (pItem->pfnFix ? 1 : 2) : 0;
        iItem = ListView_InsertItem(hList, &lvi);
        if (iItem >= 0)
            ListView_SetItemText(hList, iItem, 1, pItem->szResult);
        bProblem |= pItem->bProblem;
        bFixable |= pItem->bProblem && pItem->pfnFix;
    }

    LoadStringW(g_hApplet, !bProblem ? IDS_SUMMARY_OK :
                           (bFailed ? IDS_SUMMARY_FAILED : (bFixable ? IDS_SUMMARY_FIXABLE :
                           (bAdminFixes ? IDS_SUMMARY_ADMIN : IDS_SUMMARY_MANUAL))),
                szText, _countof(szText));
    SetDlgItemTextW(hDlg, IDC_SUMMARY, szText);
    EnableWindow(GetDlgItem(hDlg, IDC_FIX), bFixable);
    pCtx->bAdminFixes = bAdminFixes;
    ShowWindow(GetDlgItem(hDlg, IDC_FIXADMIN), bAdminFixes ? SW_SHOW : SW_HIDE);
    EnableWindow(GetDlgItem(hDlg, IDC_FIXADMIN), bAdminFixes);
}

/* Applies the fixes away from the window, which a service start can hold for seconds */
static DWORD WINAPI
FixThread(LPVOID pParam)
{
    RESULTCTX *pCtx = (RESULTCTX *)pParam;

    pCtx->cFailed = 0;
    for (UINT i = 0; i < pCtx->Run.cItems; i++)
    {
        FINDING *pItem = &pCtx->Run.Items[i];

        if (!pItem->bProblem || !pItem->pfnFix)
            continue;
        SetLastError(ERROR_SUCCESS);
        if (!pItem->pfnFix(pItem->lFix) && pCtx->cFailed < _countof(pCtx->FailedChecks))
        {
            pCtx->FailedChecks[pCtx->cFailed] = pItem->idCheck;
            pCtx->FailedErrors[pCtx->cFailed] = GetLastError() ? GetLastError() : ERROR_GEN_FAILURE;
            pCtx->cFailed++;
        }
    }
    PostMessageW(pCtx->hDlg, WM_APP_FIXED, 0, 0);
    return 0;
}

static VOID
EnableButtons(HWND hDlg, BOOL bEnable)
{
    static const int Ids[] = { IDC_FIX, IDC_FIXADMIN, IDC_RERUN, IDCANCEL };

    for (int i = 0; i < (int)_countof(Ids); i++)
        EnableWindow(GetDlgItem(hDlg, Ids[i]), bEnable);
}

/* Runs this troubleshooter again as an administrator, with its fixes applied */
static VOID
FixElevated(HWND hDlg, RESULTCTX *pCtx)
{
    WCHAR szModule[MAX_PATH], szParams[MAX_PATH + 64];
    SHELLEXECUTEINFOW sei = { sizeof(sei) };

    if (!GetModuleFileNameW(g_hApplet, szModule, _countof(szModule)))
        return;
    /* rundll32 adds the W itself and calls TroubleshootW with the Unicode command line;
       naming TroubleshootW here would make it fall back to an ANSI call */
    StringCchPrintfW(szParams, _countof(szParams), L"\"%s\",Troubleshoot %u /fix",
                     szModule, (UINT)(pCtx->pTs - g_Troubleshooters));
    sei.fMask = SEE_MASK_NOCLOSEPROCESS;
    sei.hwnd = hDlg;
    sei.lpVerb = L"runas";
    sei.lpFile = L"rundll32.exe";
    sei.lpParameters = szParams;
    sei.nShow = SW_SHOWNORMAL;
    if (!ShellExecuteExW(&sei) || !sei.hProcess)
        return;     /* the user said no: nothing changed */

    /* The elevated copy shows its own results; check again here when it is closed */
    EnableButtons(hDlg, FALSE);
    BOOL bQuit = FALSE;
    INT_PTR QuitCode = 0;

    while (!bQuit && MsgWaitForMultipleObjects(1, &sei.hProcess, FALSE, INFINITE, QS_ALLINPUT) == WAIT_OBJECT_0 + 1)
    {
        MSG Msg;

        while (PeekMessageW(&Msg, NULL, 0, 0, PM_REMOVE))
        {
            if (Msg.message == WM_QUIT)
            {
                /* Not ours to eat: hand it back to the loop that owns it */
                bQuit = TRUE;
                QuitCode = Msg.wParam;
                break;
            }
            if (!IsDialogMessageW(hDlg, &Msg))
            {
                TranslateMessage(&Msg);
                DispatchMessageW(&Msg);
            }
        }
    }
    if (bQuit)
        PostQuitMessage((int)QuitCode);
    CloseHandle(sei.hProcess);
    EnableButtons(hDlg, TRUE);
    pCtx->cFailed = 0;
    ShowRun(hDlg, pCtx);
}

static INT_PTR CALLBACK
ResultDlgProc(HWND hDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    RESULTCTX *pCtx = (RESULTCTX *)GetWindowLongPtrW(hDlg, DWLP_USER);

    switch (uMsg)
    {
        case WM_INITDIALOG:
        {
            HWND hList = GetDlgItem(hDlg, IDC_RESULTS);
            HIMAGELIST hImages = ImageList_Create(GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON),
                                                  ILC_COLOR32 | ILC_MASK, 3, 0);
            WCHAR szText[64];
            LVCOLUMNW lvc = { LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM };

            pCtx = (RESULTCTX *)lParam;
            SetWindowLongPtrW(hDlg, DWLP_USER, (LONG_PTR)pCtx);
            pCtx->hDlg = hDlg;
            SendDlgItemMessageW(hDlg, IDC_FIXADMIN, BCM_SETSHIELD, 0, TRUE);
            LoadStringW(g_hApplet, pCtx->pTs->idName, szText, _countof(szText));
            SetWindowTextW(hDlg, szText);

            if (hImages)
            {
                ImageList_AddIcon(hImages, LoadIconW(NULL, (LPCWSTR)IDI_INFORMATION));
                ImageList_AddIcon(hImages, LoadIconW(NULL, (LPCWSTR)IDI_WARNING));
                ImageList_AddIcon(hImages, LoadIconW(NULL, (LPCWSTR)IDI_ERROR));
                ListView_SetImageList(hList, hImages, LVSIL_SMALL);
            }
            ListView_SetExtendedListViewStyle(hList, LVS_EX_FULLROWSELECT);
            LoadStringW(g_hApplet, IDS_COL_CHECK, szText, _countof(szText));
            lvc.pszText = szText;
            lvc.cx = 150;
            ListView_InsertColumn(hList, 0, &lvc);
            LoadStringW(g_hApplet, IDS_COL_RESULT, szText, _countof(szText));
            lvc.cx = 260;
            lvc.iSubItem = 1;
            ListView_InsertColumn(hList, 1, &lvc);

            ShowRun(hDlg, pCtx);
            if (pCtx->bFixOnOpen && IsWindowEnabled(GetDlgItem(hDlg, IDC_FIX)))
                PostMessageW(hDlg, WM_COMMAND, IDC_FIX, 0);
            return TRUE;
        }

        case WM_APP_FIXED:
            /* Check again: the list shows what the fixes really changed */
            EnableButtons(hDlg, TRUE);
            ShowRun(hDlg, pCtx);
            return TRUE;

        case WM_COMMAND:
            switch (LOWORD(wParam))
            {
                case IDC_FIX:
                {
                    HANDLE hThread;

                    EnableButtons(hDlg, FALSE);
                    SetDlgItemTextW(hDlg, IDC_SUMMARY, L"");
                    hThread = CreateThread(NULL, 0, FixThread, pCtx, 0, NULL);
                    if (hThread)
                        CloseHandle(hThread);
                    else
                        EnableButtons(hDlg, TRUE);
                    return TRUE;
                }

                case IDC_FIXADMIN:
                    FixElevated(hDlg, pCtx);
                    return TRUE;

                case IDC_RERUN:
                    pCtx->cFailed = 0;
                    ShowRun(hDlg, pCtx);
                    return TRUE;

                case IDCANCEL:
                    if (IsWindowEnabled(GetDlgItem(hDlg, IDCANCEL)))
                        EndDialog(hDlg, IDCANCEL);
                    return TRUE;
            }
            break;
    }
    return FALSE;
}

static VOID
ShowDescription(HWND hDlg)
{
    int iSel = (int)SendDlgItemMessageW(hDlg, IDC_LIST, LB_GETCURSEL, 0, 0);
    WCHAR szText[256] = L"";

    if (iSel >= 0 && iSel < (int)_countof(g_Troubleshooters))
        LoadStringW(g_hApplet, g_Troubleshooters[iSel].idDescription, szText, _countof(szText));
    SetDlgItemTextW(hDlg, IDC_DESCRIPTION, szText);
    EnableWindow(GetDlgItem(hDlg, IDC_RUN), iSel >= 0);
    /* Without administrator rights (standard user, or an administrator under UAC)
       the troubleshooters that change services or the network run elevated */
    SendDlgItemMessageW(hDlg, IDC_RUN, BCM_SETSHIELD, 0,
                        !g_bAdmin && iSel >= 0 && iSel < (int)_countof(g_Troubleshooters) &&
                        g_Troubleshooters[iSel].bAdmin);
}

/* Starts troubleshooter Index as an administrator; it shows its own window */
static VOID
RunElevated(HWND hDlg, UINT Index)
{
    WCHAR szModule[MAX_PATH], szParams[MAX_PATH + 64];
    SHELLEXECUTEINFOW sei = { sizeof(sei) };

    if (!GetModuleFileNameW(g_hApplet, szModule, _countof(szModule)))
        return;
    StringCchPrintfW(szParams, _countof(szParams), L"\"%s\",Troubleshoot %u", szModule, Index);
    sei.hwnd = hDlg;
    sei.lpVerb = L"runas";
    sei.lpFile = L"rundll32.exe";
    sei.lpParameters = szParams;
    sei.nShow = SW_SHOWNORMAL;
    ShellExecuteExW(&sei);  /* declined: nothing runs */
}

static INT_PTR CALLBACK
MainDlgProc(HWND hDlg, UINT uMsg, WPARAM wParam, [[maybe_unused]] LPARAM lParam)
{
    switch (uMsg)
    {
        case WM_INITDIALOG:
        {
            HICON hIcon = LoadIconW(g_hApplet, MAKEINTRESOURCEW(IDI_CPLICON));
            WCHAR szText[128];

            SendMessageW(hDlg, WM_SETICON, ICON_BIG, (LPARAM)hIcon);
            SendMessageW(hDlg, WM_SETICON, ICON_SMALL, (LPARAM)hIcon);
            g_bAdmin = IsUserAnAdmin();
            for (UINT i = 0; i < _countof(g_Troubleshooters); i++)
            {
                LoadStringW(g_hApplet, g_Troubleshooters[i].idName, szText, _countof(szText));
                SendDlgItemMessageW(hDlg, IDC_LIST, LB_ADDSTRING, 0, (LPARAM)szText);
            }
            SendDlgItemMessageW(hDlg, IDC_LIST, LB_SETCURSEL, 0, 0);
            ShowDescription(hDlg);
            return TRUE;
        }

        case WM_COMMAND:
            switch (LOWORD(wParam))
            {
                case IDC_LIST:
                    if (HIWORD(wParam) == LBN_SELCHANGE)
                        ShowDescription(hDlg);
                    else if (HIWORD(wParam) == LBN_DBLCLK)
                        SendMessageW(hDlg, WM_COMMAND, IDC_RUN, 0);
                    return TRUE;

                case IDC_RUN:
                {
                    int iSel = (int)SendDlgItemMessageW(hDlg, IDC_LIST, LB_GETCURSEL, 0, 0);
                    RESULTCTX *pCtx;

                    if (iSel < 0 || iSel >= (int)_countof(g_Troubleshooters))
                        return TRUE;
                    if (!g_bAdmin && g_Troubleshooters[iSel].bAdmin)
                    {
                        RunElevated(hDlg, (UINT)iSel);
                        return TRUE;
                    }
                    pCtx = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*pCtx));
                    if (!pCtx)
                        return TRUE;
                    pCtx->pTs = &g_Troubleshooters[iSel];
                    DialogBoxParamW(g_hApplet, MAKEINTRESOURCEW(IDD_RESULT), hDlg, ResultDlgProc, (LPARAM)pCtx);
                    HeapFree(GetProcessHeap(), 0, pCtx);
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

/* rundll32 troubleshoot.cpl,Troubleshoot <index> [/fix]: one troubleshooter, its fixes applied at once with /fix */
VOID WINAPI
TroubleshootW([[maybe_unused]] HWND hwnd, [[maybe_unused]] HINSTANCE hinst, LPWSTR pszCmdLine, [[maybe_unused]] int nCmdShow)
{
    RESULTCTX *pCtx;
    UINT Index;

    if (!pszCmdLine)
        return;
    Index = (UINT)wcstoul(pszCmdLine, NULL, 10);
    if (Index >= _countof(g_Troubleshooters))
        return;
    pCtx = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*pCtx));
    if (!pCtx)
        return;
    g_bAdmin = IsUserAnAdmin();
    pCtx->pTs = &g_Troubleshooters[Index];
    pCtx->bFixOnOpen = wcsstr(pszCmdLine, L"/fix") != NULL;
    DialogBoxParamW(g_hApplet, MAKEINTRESOURCEW(IDD_RESULT), NULL, ResultDlgProc, (LPARAM)pCtx);
    HeapFree(GetProcessHeap(), 0, pCtx);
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
            DialogBoxW(g_hApplet, MAKEINTRESOURCEW(IDD_MAIN), hwndCPl, MainDlgProc);
            break;
    }
    return 0;
}

BOOL WINAPI
DllMain(HINSTANCE hinstDLL, DWORD dwReason, [[maybe_unused]] LPVOID lpvReserved)
{
    if (dwReason == DLL_PROCESS_ATTACH)
    {
        INITCOMMONCONTROLSEX icc = { sizeof(icc), ICC_LISTVIEW_CLASSES };

        g_hApplet = hinstDLL;
        DisableThreadLibraryCalls(hinstDLL);
        InitCommonControlsEx(&icc);
    }
    return TRUE;
}
