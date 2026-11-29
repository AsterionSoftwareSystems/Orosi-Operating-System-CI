/*
 * PROJECT:     Orosi Disk Utility
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Main window, background refresh and device change handling
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "app.h"

#include <objbase.h>
#include <gdiplus.h>
#include <dwmapi.h>
#include <uxtheme.h>
#include <dbt.h>
#include <shellapi.h>

#define DU_MAIN_CLASS   L"OrosiDiskUtility"
#define IDT_COALESCE    1

HINSTANCE g_hinst;
HWND g_main;
AppModel g_model;

orostor::broker::Client g_broker;

static orostor::Watcher s_watcher;
static HANDLE s_brokerProcess;
static volatile LONG s_brokerStarting;
static volatile LONG s_busy;
static volatile LONG s_again;

struct Result
{
    orostor::Snapshot Snap;
    std::vector<orostor::Health> Health;
};

static DWORD WINAPI RefreshThread(LPVOID param)
{
    HWND hwnd = (HWND)param;

    do
    {
        InterlockedExchange(&s_again, 0);
        Result *r = new Result;
        orostor::Enumerate(r->Snap);
        r->Health.resize(r->Snap.Disks.size());
        for (size_t i = 0; i < r->Snap.Disks.size(); i++)
        {
            orostor::QueryHealth(r->Snap.Disks[i], r->Health[i]);
            /* what needs an administrator handle comes from the broker when it runs */
            if (g_broker.Connected() && r->Health[i].Smart.State == orostor::Avail::AccessDenied)
            {
                orostor::Field<orostor::AtaSmart> smart;
                HRESULT hr = g_broker.QuerySmart(r->Snap.Disks[i], smart);
                if (SUCCEEDED(hr))
                    r->Health[i].Smart = smart;
                else if (hr == HRESULT_FROM_WIN32(ERROR_BROKEN_PIPE) || hr == HRESULT_FROM_WIN32(ERROR_PIPE_NOT_CONNECTED) ||
                         hr == HRESULT_FROM_WIN32(ERROR_NOT_CONNECTED))
                    g_broker.Close();
            }
        }
        if (!PostMessageW(hwnd, WM_DU_MODEL, 0, (LPARAM)r))
            delete r;
    } while (InterlockedCompareExchange(&s_again, 0, 1) == 1);
    InterlockedExchange(&s_busy, 0);
    return 0;
}

static void StartRefresh(HWND hwnd)
{
    if (InterlockedCompareExchange(&s_busy, 1, 0) != 0)
    {
        InterlockedExchange(&s_again, 1);   /* the running pass picks it up */
        return;
    }
    HANDLE h = CreateThread(NULL, 0, RefreshThread, hwnd, 0, NULL);
    if (h)
        CloseHandle(h);
    else
        InterlockedExchange(&s_busy, 0);
}

struct BrokerStart
{
    HWND Hwnd;
    std::wstring Name;
    HANDLE Process;
};

static DWORD WINAPI BrokerConnectThread(LPVOID param)
{
    BrokerStart *b = (BrokerStart *)param;
    HRESULT hr = g_broker.Connect(b->Name.c_str(), b->Process, 30000);
    DWORD pid = 0;
    if (SUCCEEDED(hr))
        hr = g_broker.Hello(pid);
    if (SUCCEEDED(hr) && pid != GetProcessId(b->Process))
        hr = HRESULT_FROM_WIN32(ERROR_ACCESS_DENIED);
    if (FAILED(hr))
        g_broker.Close();
    PostMessageW(b->Hwnd, WM_DU_BROKER, (WPARAM)hr, 0);
    delete b;
    return 0;
}

/* Starts "diskutil.exe /broker <name> <our pid>" through consent (ARCH 3.2) */
static void StartBroker(HWND hwnd)
{
    if (g_model.Elevated || g_broker.Connected() || InterlockedCompareExchange(&s_brokerStarting, 1, 0) != 0)
        return;
    std::wstring name = orostor::broker::NewPipeName();
    WCHAR self[MAX_PATH * 2], params[96];
    HRESULT hr = S_OK;

    if (name.empty() || !GetModuleFileNameW(NULL, self, ARRAYSIZE(self)))
        hr = E_FAIL;
    else
    {
        StringCchPrintfW(params, ARRAYSIZE(params), L"/broker %s %lu", name.c_str(), GetCurrentProcessId());
        SHELLEXECUTEINFOW sei = { sizeof(sei) };
        sei.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
        sei.hwnd = hwnd;
        sei.lpVerb = L"runas";
        sei.lpFile = self;
        sei.lpParameters = params;
        sei.nShow = SW_HIDE;
        if (!ShellExecuteExW(&sei) || !sei.hProcess)
            hr = HRESULT_FROM_WIN32(GetLastError() ? GetLastError() : ERROR_CANCELLED);
        else
        {
            if (s_brokerProcess)
                CloseHandle(s_brokerProcess);
            s_brokerProcess = sei.hProcess;
            BrokerStart *b = new BrokerStart{ hwnd, name, sei.hProcess };
            HANDLE t = CreateThread(NULL, 0, BrokerConnectThread, b, 0, NULL);
            if (t)
            {
                CloseHandle(t);
                return;
            }
            delete b;
            hr = HRESULT_FROM_WIN32(GetLastError());
        }
    }
    PostMessageW(hwnd, WM_DU_BROKER, (WPARAM)hr, 0);
}

static void CALLBACK OnDeviceChange(void *context)
{
    PostMessageW((HWND)context, WM_DU_CHANGED, 0, 0);
}

static bool IsElevated()
{
    HANDLE token;
    TOKEN_ELEVATION e = {};
    DWORD size;
    bool r = false;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
    {
        if (GetTokenInformation(token, TokenElevation, &e, sizeof(e), &size))
            r = e.TokenIsElevated != 0;
        CloseHandle(token);
    }
    return r;
}

static int WindowDpi(HWND hwnd)
{
    typedef UINT (WINAPI *PGETDPI)(HWND);
    static PGETDPI get = (PGETDPI)(void *)GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow");
    if (get && hwnd)
        return (int)get(hwnd);
    HDC dc = GetDC(NULL);
    int dpi = GetDeviceCaps(dc, LOGPIXELSX);
    ReleaseDC(NULL, dc);
    return dpi;
}

static void ApplyTheme(HWND hwnd)
{
    BOOL dark = ThemeSystemDark();
    ThemeLoad(dark != FALSE, WindowDpi(hwnd));
    DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
}

static void Layout(HWND hwnd)
{
    RECT rc;
    GetClientRect(hwnd, &rc);
    int side = Sc(276), tb = Sc(62), status = Sc(28);
    SetWindowPos(g_sidebar, NULL, 0, 0, side, rc.bottom, SWP_NOZORDER);
    SetWindowPos(g_toolbar, NULL, side, 0, rc.right - side, tb, SWP_NOZORDER);
    SetWindowPos(g_content, NULL, side, tb, rc.right - side, rc.bottom - tb - status, SWP_NOZORDER);
}

static void PaintStatus(HWND hwnd)
{
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(hwnd, &ps);
    RECT rc;
    GetClientRect(hwnd, &rc);
    RECT bar = { Sc(276), rc.bottom - Sc(28), rc.right, rc.bottom };
    SetDCBrushColor(dc, g_theme.Win);
    FillRect(dc, &bar, (HBRUSH)GetStockObject(DC_BRUSH));
    RECT line = { bar.left, bar.top, bar.right, bar.top + 1 };
    SetDCBrushColor(dc, g_theme.Line);
    FillRect(dc, &line, (HBRUSH)GetStockObject(DC_BRUSH));
    RECT text = { bar.left + Sc(18), bar.top, bar.right - Sc(18), bar.bottom };
    DrawText1(dc, g_model.Status(), text, g_theme.Small, g_theme.Faint, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    EndPaint(hwnd, &ps);
}

static LRESULT CALLBACK MainProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg)
    {
        case WM_CREATE:
            g_main = hwnd;
            ApplyTheme(hwnd);
            SidebarCreate(hwnd);
            ToolbarCreate(hwnd);
            ContentCreate(hwnd);
            ViewsRetheme();
            if (FAILED(s_watcher.Start(OnDeviceChange, hwnd)))
            {
                /* WM_DEVICECHANGE below still refreshes; the watcher only adds volume arrivals */
            }
            StartRefresh(hwnd);
            return 0;
        case WM_SIZE:
            Layout(hwnd);
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        case WM_GETMINMAXINFO:
            ((MINMAXINFO *)lp)->ptMinTrackSize.x = Sc(720);
            ((MINMAXINFO *)lp)->ptMinTrackSize.y = Sc(480);
            return 0;
        case WM_PAINT:
            PaintStatus(hwnd);
            return 0;
        case WM_ERASEBKGND:
            return 1;
        case WM_SETFOCUS:
            SetFocus(g_sidebar);
            return 0;
        case WM_DU_MODEL:
        {
            Result *r = (Result *)lp;
            g_model.Replace(std::move(r->Snap), std::move(r->Health));
            delete r;
            ViewsRefresh();
            return 0;
        }
        case WM_DU_BROKER:
        {
            HRESULT hr = (HRESULT)wp;
            InterlockedExchange(&s_brokerStarting, 0);
            g_model.BrokerConnected = SUCCEEDED(hr);
            g_model.Note = SUCCEEDED(hr) || hr == HRESULT_FROM_WIN32(ERROR_CANCELLED) ? std::wstring()
                                                                                      : Fmt(IDS_STATUS_BROKERFAIL, (UINT)hr);
            ViewsRefresh();
            if (SUCCEEDED(hr))
                StartRefresh(hwnd);
            return 0;
        }
        case WM_DU_CHANGED:
            SetTimer(hwnd, IDT_COALESCE, 600, NULL);
            return 0;
        case WM_DEVICECHANGE:
            if (wp == DBT_DEVICEARRIVAL || wp == DBT_DEVICEREMOVECOMPLETE)
                SetTimer(hwnd, IDT_COALESCE, 600, NULL);
            return TRUE;
        case WM_TIMER:
            if (wp == IDT_COALESCE)
            {
                KillTimer(hwnd, IDT_COALESCE);
                StartRefresh(hwnd);
            }
            return 0;
        case WM_COMMAND:
            if (LOWORD(wp) == IDC_REFRESH)
                StartRefresh(hwnd);
            else if (LOWORD(wp) == IDC_BROKER)
                StartBroker(hwnd);
            else if (LOWORD(wp) == IDC_FIND)
                SetFocus(GetDlgItem(g_sidebar, IDC_FIND));
            return 0;
        case WM_SETTINGCHANGE:
            if (lp && lstrcmpiW((LPCWSTR)lp, L"ImmersiveColorSet") == 0)
            {
                ApplyTheme(hwnd);
                ViewsRetheme();
                InvalidateRect(hwnd, NULL, FALSE);
            }
            return 0;
        case 0x02E0: /* WM_DPICHANGED */
        {
            const RECT *r = (const RECT *)lp;
            ThemeLoad(g_theme.Dark, HIWORD(wp));
            SetWindowPos(hwnd, NULL, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
            ViewsRetheme();
            return 0;
        }
        case WM_DESTROY:
            s_watcher.Stop();
            g_broker.Close();       /* the broker exits when its client or this process goes */
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

int WINAPI wWinMain(HINSTANCE hinst, HINSTANCE prev, LPWSTR cmd, int show)
{
    UNREFERENCED_PARAMETER(prev);
    g_hinst = hinst;

    /* elevated helper role: "/broker <pipe name> <caller pid>", no window */
    if (cmd && wcsncmp(cmd, L"/broker ", 8) == 0)
    {
        WCHAR name[64] = L"";
        const WCHAR *p = cmd + 8, *sp = wcschr(p, L' ');
        if (!sp || sp - p >= (ptrdiff_t)ARRAYSIZE(name))
            return 2;
        StringCchCopyNW(name, ARRAYSIZE(name), p, sp - p);
        DWORD pid = wcstoul(sp + 1, NULL, 10);
        return orostor::broker::RunServer(name, pid, orostor::broker::IdleTimeoutMs, true);
    }

    typedef BOOL (WINAPI *PSETCTX)(HANDLE);
    PSETCTX setCtx = (PSETCTX)(void *)GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetProcessDpiAwarenessContext");
    if (!setCtx || !setCtx((HANDLE)-4 /* PER_MONITOR_AWARE_V2 */))
        SetProcessDPIAware();

    INITCOMMONCONTROLSEX icc = { sizeof(icc), ICC_STANDARD_CLASSES | ICC_WIN95_CLASSES };
    InitCommonControlsEx(&icc);
    ULONG_PTR gdiplus;
    Gdiplus::GdiplusStartupInput gsi;
    Gdiplus::GdiplusStartup(&gdiplus, &gsi, NULL);

    g_model.Elevated = IsElevated();

    WNDCLASSEXW wc = { sizeof(wc) };
    wc.lpfnWndProc = MainProc;
    wc.hInstance = hinst;
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.hIcon = LoadIconW(hinst, MAKEINTRESOURCEW(IDI_MAIN));
    wc.hIconSm = (HICON)LoadImageW(hinst, MAKEINTRESOURCEW(IDI_MAIN), IMAGE_ICON, 16, 16, LR_SHARED);
    wc.lpszClassName = DU_MAIN_CLASS;
    RegisterClassExW(&wc);

    HDC dc = GetDC(NULL);
    int dpi = GetDeviceCaps(dc, LOGPIXELSX);
    ReleaseDC(NULL, dc);
    HWND hwnd = CreateWindowExW(0, DU_MAIN_CLASS, Res(IDS_APPTITLE).c_str(), WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
                                CW_USEDEFAULT, CW_USEDEFAULT, MulDiv(1280, dpi, 96), MulDiv(800, dpi, 96),
                                NULL, NULL, hinst, NULL);
    if (!hwnd)
        return 1;
    ShowWindow(hwnd, show);
    UpdateWindow(hwnd);

    HACCEL accel = LoadAcceleratorsW(hinst, MAKEINTRESOURCEW(IDA_MAIN));
    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0)
    {
        if (!TranslateAcceleratorW(hwnd, accel, &msg))
        {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    ThemeFree();
    Gdiplus::GdiplusShutdown(gdiplus);
    return (int)msg.wParam;
}
