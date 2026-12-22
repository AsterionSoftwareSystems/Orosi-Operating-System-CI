/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Preserve folder view contents across injected refresh failures
 * COPYRIGHT:   Copyright 2026 LeewayOpenSoftware <281492504+LeewayOpenSoftware@users.noreply.github.com>
 */

#include "shelltest.h"
#include <commctrl.h>

using namespace ATL;

enum FILL_FAULT
{
    FillHealthy,
    FillEnumFailure,
    FillNextFailure,
    FillPartialFailure,
    FillNullItem,
    FillInsertFailure,
    FillEmpty,
    FillVeto,
    FillReplaceGeneration,
    FillReentrantRefresh
};

struct FILL_STATE
{
    FILL_FAULT fault;
    UINT limit, attempts, completed, dialogs, inserts;
    BOOL transient, retryFromDialog, vetoed;
    HWND lastDialog;
    IShellView *view;
    BOOL reentered;
};

class FillEnumerator : public CComObjectRootEx<CComMultiThreadModelNoCS>, public IEnumIDList
{
public:
    CComPtr<IEnumIDList> inner;
    FILL_FAULT fault;
    UINT limit, returned;
    FILL_STATE *state;
    FillEnumerator() : fault(FillHealthy), limit(0), returned(0) {}
    BEGIN_COM_MAP(FillEnumerator)
        COM_INTERFACE_ENTRY_IID(IID_IEnumIDList, IEnumIDList)
    END_COM_MAP()
    STDMETHOD(Next)(ULONG count, PITEMID_CHILD *items, ULONG *fetched) override
    {
        if (!items || count != 1)
            return E_INVALIDARG;
        *items = NULL;
        if (fetched) *fetched = 0;
        if (fault == FillReplaceGeneration && !state->reentered)
        {
            state->reentered = TRUE;
            state->fault = FillHealthy;
            state->view->Refresh();
            return E_OUTOFMEMORY;
        }
        if (fault == FillNextFailure || (fault == FillPartialFailure && returned == 1))
            return E_OUTOFMEMORY;
        if (fault == FillNullItem)
        {
            if (fetched) *fetched = 1;
            return S_OK;
        }
        if (returned == limit)
            return S_FALSE;
        HRESULT hr = inner->Next(count, items, fetched);
        if (hr == S_OK) ++returned;
        return hr;
    }
    STDMETHOD(Skip)(ULONG) override { return E_NOTIMPL; }
    STDMETHOD(Reset)() override { returned = 0; return inner->Reset(); }
    STDMETHOD(Clone)(IEnumIDList **copy) override { *copy = NULL; return E_NOTIMPL; }
};

class FillFolder : public CComObjectRootEx<CComMultiThreadModelNoCS>,
                   public IShellFolder2, public IPersistFolder2
{
public:
    CComPtr<IShellFolder2> inner;
    FILL_STATE *state;
    BEGIN_COM_MAP(FillFolder)
        COM_INTERFACE_ENTRY_IID(IID_IShellFolder, IShellFolder)
        COM_INTERFACE_ENTRY_IID(IID_IShellFolder2, IShellFolder2)
        COM_INTERFACE_ENTRY_IID(IID_IPersist, IPersist)
        COM_INTERFACE_ENTRY_IID(IID_IPersistFolder, IPersistFolder)
        COM_INTERFACE_ENTRY_IID(IID_IPersistFolder2, IPersistFolder2)
    END_COM_MAP()
    STDMETHOD(GetClassID)(CLSID *id) override
    {
        CComQIPtr<IPersistFolder2> persist(inner);
        return persist ? persist->GetClassID(id) : E_NOINTERFACE;
    }
    STDMETHOD(Initialize)(PCIDLIST_ABSOLUTE) override { return E_NOTIMPL; }
    STDMETHOD(GetCurFolder)(PIDLIST_ABSOLUTE *pidl) override
    {
        CComQIPtr<IPersistFolder2> persist(inner);
        return persist ? persist->GetCurFolder(pidl) : E_NOINTERFACE;
    }
    STDMETHOD(ParseDisplayName)(HWND w, IBindCtx *b, LPWSTR n, ULONG *e, PIDLIST_RELATIVE *p, ULONG *a) override
        { return inner->ParseDisplayName(w, b, n, e, p, a); }
    STDMETHOD(EnumObjects)(HWND w, SHCONTF flags, IEnumIDList **result) override
    {
        *result = NULL;
        ++state->attempts;
        state->inserts = 0;
        FILL_FAULT fault = state->fault;
        if (state->transient && state->attempts > 1) fault = FillHealthy;
        if (fault == FillEnumFailure) return E_OUTOFMEMORY;
        if (fault == FillEmpty) return S_FALSE;
        CComObject<FillEnumerator> *enumerator;
        HRESULT hr = CComObject<FillEnumerator>::CreateInstance(&enumerator);
        if (FAILED(hr)) return hr;
        enumerator->AddRef();
        enumerator->fault = fault;
        enumerator->limit = state->limit;
        enumerator->state = state;
        hr = inner->EnumObjects(w, flags, &enumerator->inner);
        if (hr == S_OK && enumerator->inner)
            hr = enumerator->QueryInterface(IID_IEnumIDList, reinterpret_cast<void **>(result));
        else if (hr == S_OK)
            hr = E_UNEXPECTED;
        enumerator->Release();
        return hr;
    }
    STDMETHOD(BindToObject)(PCUIDLIST_RELATIVE p, IBindCtx *b, REFIID i, void **r) override
        { return inner->BindToObject(p, b, i, r); }
    STDMETHOD(BindToStorage)(PCUIDLIST_RELATIVE p, IBindCtx *b, REFIID i, void **r) override
        { return inner->BindToStorage(p, b, i, r); }
    STDMETHOD(CompareIDs)(LPARAM l, PCUIDLIST_RELATIVE a, PCUIDLIST_RELATIVE b) override
        { return inner->CompareIDs(l, a, b); }
    STDMETHOD(CreateViewObject)(HWND w, REFIID i, void **r) override
        { return inner->CreateViewObject(w, i, r); }
    STDMETHOD(GetAttributesOf)(UINT c, PCUITEMID_CHILD_ARRAY p, SFGAOF *a) override
        { return inner->GetAttributesOf(c, p, a); }
    STDMETHOD(GetUIObjectOf)(HWND w, UINT c, PCUITEMID_CHILD_ARRAY p, REFIID i, UINT *v, void **r) override
        { return inner->GetUIObjectOf(w, c, p, i, v, r); }
    STDMETHOD(GetDisplayNameOf)(PCUITEMID_CHILD p, SHGDNF f, STRRET *r) override
        { return inner->GetDisplayNameOf(p, f, r); }
    STDMETHOD(SetNameOf)(HWND w, PCUITEMID_CHILD p, LPCWSTR n, SHGDNF f, PITEMID_CHILD *r) override
        { return inner->SetNameOf(w, p, n, f, r); }
    STDMETHOD(GetDefaultSearchGUID)(GUID *g) override { return inner->GetDefaultSearchGUID(g); }
    STDMETHOD(EnumSearches)(IEnumExtraSearch **e) override { return inner->EnumSearches(e); }
    STDMETHOD(GetDefaultColumn)(DWORD r, ULONG *s, ULONG *d) override { return inner->GetDefaultColumn(r, s, d); }
    STDMETHOD(GetDefaultColumnState)(UINT c, SHCOLSTATEF *f) override { return inner->GetDefaultColumnState(c, f); }
    STDMETHOD(GetDetailsEx)(PCUITEMID_CHILD p, const SHCOLUMNID *c, VARIANT *v) override
        { return inner->GetDetailsEx(p, c, v); }
    STDMETHOD(GetDetailsOf)(PCUITEMID_CHILD p, UINT c, SHELLDETAILS *d) override
        { return inner->GetDetailsOf(p, c, d); }
    STDMETHOD(MapColumnToSCID)(UINT c, SHCOLUMNID *s) override { return inner->MapColumnToSCID(c, s); }
};

class FillCallback : public CComObjectRootEx<CComMultiThreadModelNoCS>, public IShellFolderViewCB
{
public:
    FILL_STATE *state;
    BEGIN_COM_MAP(FillCallback)
        COM_INTERFACE_ENTRY_IID(IID_IShellFolderViewCB, IShellFolderViewCB)
    END_COM_MAP()
    STDMETHOD(MessageSFVCB)(UINT message, WPARAM wParam, LPARAM) override
    {
        if (message == SFVM_LISTREFRESHED && !wParam)
        {
            ++state->completed;
            return S_OK;
        }
        if (message == SFVM_ADDINGOBJECT)
        {
            if (state->fault == FillReentrantRefresh && !state->reentered)
            {
                state->reentered = TRUE;
                HRESULT hr = state->view->Refresh();
                ok(hr == E_PENDING, "Reentrant refresh returned %08lx\n", hr);
            }
            if (state->fault == FillVeto && !state->vetoed)
            {
                state->vetoed = TRUE;
                return S_FALSE;
            }
            return S_OK;
        }
        return E_NOTIMPL;
    }
};

class FillBrowser : public CComObjectRootEx<CComMultiThreadModelNoCS>, public IShellBrowser
{
public:
    HWND window;
    IShellView *view;
    BEGIN_COM_MAP(FillBrowser)
        COM_INTERFACE_ENTRY_IID(IID_IOleWindow, IOleWindow)
        COM_INTERFACE_ENTRY_IID(IID_IShellBrowser, IShellBrowser)
    END_COM_MAP()
    STDMETHOD(GetWindow)(HWND *w) override { *w = window; return S_OK; }
    STDMETHOD(ContextSensitiveHelp)(BOOL) override { return E_NOTIMPL; }
    STDMETHOD(InsertMenusSB)(HMENU, LPOLEMENUGROUPWIDTHS) override { return S_OK; }
    STDMETHOD(SetMenuSB)(HMENU, HOLEMENU, HWND) override { return S_OK; }
    STDMETHOD(RemoveMenusSB)(HMENU) override { return S_OK; }
    STDMETHOD(SetStatusTextSB)(LPCOLESTR) override { return S_OK; }
    STDMETHOD(EnableModelessSB)(BOOL) override { return S_OK; }
    STDMETHOD(TranslateAcceleratorSB)(MSG *, WORD) override { return S_FALSE; }
    STDMETHOD(BrowseObject)(PCUIDLIST_RELATIVE, UINT) override { return E_NOTIMPL; }
    STDMETHOD(GetViewStateStream)(DWORD, IStream **s) override { *s = NULL; return E_NOTIMPL; }
    STDMETHOD(GetControlWindow)(UINT, HWND *w) override { *w = NULL; return E_NOTIMPL; }
    STDMETHOD(SendControlMsg)(UINT, UINT, WPARAM, LPARAM, LRESULT *r) override
        { if (r) *r = 0; return E_NOTIMPL; }
    STDMETHOD(QueryActiveShellView)(IShellView **v) override
        { *v = view; if (view) view->AddRef(); return view ? S_OK : E_FAIL; }
    STDMETHOD(OnViewWindowActive)(IShellView *) override { return S_OK; }
    STDMETHOD(SetToolbarItems)(LPTBBUTTONSB, UINT, UINT) override { return E_NOTIMPL; }
};

static FILL_STATE *g_State;
static WNDPROC g_ListProc;

static LRESULT CALLBACK FillListProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
{
    if ((message == LVM_INSERTITEMW || message == LVM_INSERTITEMA) &&
        g_State->fault == FillInsertFailure && ++g_State->inserts == 2)
        return -1;
    return CallWindowProcW(g_ListProc, window, message, wParam, lParam);
}

static LRESULT CALLBACK FillDialogHook(int code, WPARAM wParam, LPARAM lParam)
{
    if (code == HCBT_DESTROYWND && g_State &&
        reinterpret_cast<HWND>(wParam) == g_State->lastDialog)
        g_State->lastDialog = NULL;
    if (code == HCBT_ACTIVATE && g_State)
    {
        WCHAR name[32];
        HWND window = reinterpret_cast<HWND>(wParam);
        GetClassNameW(window, name, _countof(name));
        if (!lstrcmpW(name, L"#32770") && window != g_State->lastDialog)
        {
            g_State->lastDialog = window;
            ++g_State->dialogs;
            UINT choice = IDCANCEL;
            if (g_State->retryFromDialog)
            {
                g_State->fault = FillHealthy;
                g_State->retryFromDialog = FALSE;
                choice = IDRETRY;
            }
            PostMessageW(window, WM_COMMAND, choice, 0);
        }
    }
    return CallNextHookEx(NULL, code, wParam, lParam);
}

static void PumpFillMessages(DWORD milliseconds, const UINT *counter = NULL, UINT target = 0)
{
    DWORD start = GetTickCount();
    do
    {
        MSG message;
        while (GetTickCount() - start < milliseconds &&
               PeekMessageW(&message, NULL, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
        if (counter && *counter >= target) return;
        Sleep(10);
    } while (GetTickCount() - start < milliseconds);
}

static LPARAM ItemIdentity(HWND list, INT index)
{
    LVITEMW item = {0};
    item.mask = LVIF_PARAM;
    item.iItem = index;
    if (!SendMessageW(list, LVM_GETITEMW, 0, reinterpret_cast<LPARAM>(&item)))
        return 0;
    return item.lParam;
}

static void TestFillFailure(IShellFolder2 *realFolder, FILL_FAULT fault,
                            BOOL transient, BOOL retryFromDialog, BOOL destroyBeforeRetry = FALSE)
{
    FILL_STATE state = {FillHealthy, 2};
    g_State = &state;
    CComObject<FillFolder> *folder;
    CComObject<FillCallback> *callback;
    CComObject<FillBrowser> *browser;
    HRESULT hr = CComObject<FillFolder>::CreateInstance(&folder);
    if (FAILED(hr)) { skip("Folder fixture allocation failed\n"); return; }
    CComPtr<IShellFolder2> folderRef = folder;
    folder->inner = realFolder;
    folder->state = &state;
    hr = CComObject<FillCallback>::CreateInstance(&callback);
    if (FAILED(hr)) { skip("Callback fixture allocation failed\n"); return; }
    CComPtr<IShellFolderViewCB> callbackRef = callback;
    callback->state = &state;
    hr = CComObject<FillBrowser>::CreateInstance(&browser);
    if (FAILED(hr)) { skip("Browser fixture allocation failed\n"); return; }
    CComPtr<IShellBrowser> browserRef = browser;
    HWND host = CreateWindowExW(0, L"STATIC", L"Folder refresh error test",
        WS_OVERLAPPEDWINDOW, 0, 0, 640, 480, NULL, NULL, GetModuleHandleW(NULL), NULL);
    if (!host) { skip("No fixture host window\n"); return; }
    browser->window = host;
    browser->view = NULL;
    SFV_CREATE create = {sizeof(create), folder, NULL, callback};
    CComPtr<IShellView> view;
    hr = SHCreateShellFolderView(&create, &view);
    ok(hr == S_OK, "SHCreateShellFolderView: %08lx\n", hr);
    if (FAILED(hr)) { DestroyWindow(host); return; }
    browser->view = view;
    state.view = view;
    FOLDERSETTINGS settings = {FVM_DETAILS, FWF_NOCLIENTEDGE};
    RECT bounds = {0, 0, 640, 480};
    HWND viewWindow = NULL;
    hr = view->CreateViewWindow(NULL, &settings, browser, &bounds, &viewWindow);
    ok(hr == S_OK, "CreateViewWindow: %08lx\n", hr);
    if (FAILED(hr)) { browser->view = NULL; DestroyWindow(host); return; }
    HWND list = FindWindowExW(viewWindow, NULL, WC_LISTVIEWW, NULL);
    if (!list)
    {
        skip("This shell does not expose a list-view child; native UI behavior INFO_NEEDED\n");
        view->DestroyViewWindow();
        browser->view = NULL;
        DestroyWindow(host);
        return;
    }
    PumpFillMessages(5000, &state.completed, 1);
    ok(ListView_GetItemCount(list) == 2, "Initial count %d\n", ListView_GetItemCount(list));
    if (ListView_GetItemCount(list) == 2)
    {
        LPARAM identities[2] = {ItemIdentity(list, 0), ItemIdentity(list, 1)};
        UINT completed = state.completed;
        state.fault = fault;
        state.limit = 3;
        state.attempts = state.dialogs = state.inserts = 0;
        state.transient = transient;
        state.retryFromDialog = retryFromDialog;
        g_ListProc = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(list, GWLP_WNDPROC,
                      reinterpret_cast<LONG_PTR>(FillListProc)));
        HHOOK hook = SetWindowsHookExW(WH_CBT, FillDialogHook, NULL, GetCurrentThreadId());
        ok(hook != NULL, "Dialog hook failed: %lu\n", GetLastError());
        if (hook && g_ListProc)
        {
            hr = view->Refresh();
            if (fault == FillEnumFailure)
                ok(hr == E_OUTOFMEMORY, "Refresh swallowed EnumObjects failure: %08lx\n", hr);
            else
                ok(SUCCEEDED(hr), "Refresh start failed: %08lx\n", hr);
            BOOL success = transient || retryFromDialog || fault == FillEmpty || fault == FillVeto ||
                           fault == FillReplaceGeneration || fault == FillReentrantRefresh;
            UINT expectedCompletions = fault == FillReentrantRefresh ? 2 : 1;
            if (destroyBeforeRetry)
            {
                view->DestroyViewWindow();
                PumpFillMessages(500);
                ok(state.attempts == 1 && state.dialogs == 0 && state.completed == completed,
                   "Destroyed view retried or displayed an error: attempts=%u dialogs=%u completed=%u\n",
                   state.attempts, state.dialogs, state.completed);
            }
            else
            {
                PumpFillMessages(5000, success ? &state.completed : &state.dialogs,
                                 success ? completed + expectedCompletions : 1);
                PumpFillMessages(350);
            }
            if (!success && !destroyBeforeRetry)
            {
                ok(state.attempts == 2, "Fault %u: %u attempts, expected exactly 2\n", fault, state.attempts);
                ok(state.dialogs == 1, "Fault %u: %u error dialogs\n", fault, state.dialogs);
                ok(state.completed == completed, "Failure announced enumeration completion\n");
                ok(ListView_GetItemCount(list) == 2, "Failure replaced old rows: %d\n", ListView_GetItemCount(list));
                ok(ItemIdentity(list, 0) == identities[0] && ItemIdentity(list, 1) == identities[1],
                   "Failure destroyed/recreated the original rows\n");
                state.fault = FillHealthy;
                hr = view->Refresh();
                ok(SUCCEEDED(hr), "Manual refresh failed: %08lx\n", hr);
                PumpFillMessages(5000, &state.completed, completed + 1);
                ok(ListView_GetItemCount(list) == 3, "Manual recovery count %d\n", ListView_GetItemCount(list));
            }
            else if (!destroyBeforeRetry)
            {
                UINT expectedAttempts = transient || fault == FillReplaceGeneration ||
                    fault == FillReentrantRefresh ? 2 : retryFromDialog ? 3 : 1;
                INT expectedCount = fault == FillEmpty ? 0 : fault == FillVeto ? 2 : 3;
                ok(state.attempts == expectedAttempts, "Recovery attempts %u expected %u\n", state.attempts, expectedAttempts);
                ok(state.dialogs == (retryFromDialog ? 1u : 0u), "Unexpected dialogs: %u\n", state.dialogs);
                ok(state.completed == completed + expectedCompletions, "Completion count %u expected %u\n",
                   state.completed, completed + expectedCompletions);
                ok(ListView_GetItemCount(list) == expectedCount, "Recovered count %d expected %d\n", ListView_GetItemCount(list), expectedCount);
            }
        }
        if (hook) UnhookWindowsHookEx(hook);
        if (g_ListProc && IsWindow(list))
            SetWindowLongPtrW(list, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(g_ListProc));
    }
    if (IsWindow(viewWindow)) view->DestroyViewWindow();
    browser->view = NULL;
    DestroyWindow(host);
    g_State = NULL;
}

START_TEST(FolderViewErrors)
{
    HRESULT hr = CoInitialize(NULL);
    if (FAILED(hr)) { skip("COM unavailable: %08lx\n", hr); return; }
    WCHAR temp[MAX_PATH], directory[MAX_PATH], file[MAX_PATH];
    DWORD length = GetTempPathW(_countof(temp), temp);
    if (!length || length >= _countof(temp) - 32 ||
        !GetTempFileNameW(temp, L"fve", 0, directory))
    {
        skip("Temporary folder unavailable\n");
        CoUninitialize();
        return;
    }
    DeleteFileW(directory);
    if (!CreateDirectoryW(directory, NULL))
    {
        skip("Temporary directory creation failed\n");
        CoUninitialize();
        return;
    }
    BOOL ready = TRUE;
    for (UINT i = 0; i < 3; ++i)
    {
        wsprintfW(file, L"%s\\item%u.txt", directory, i);
        HANDLE handle = CreateFileW(file, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_NEW, 0, NULL);
        if (handle == INVALID_HANDLE_VALUE) ready = FALSE;
        else CloseHandle(handle);
    }
    if (ready)
    {
        CComHeapPtr<ITEMIDLIST> pidl;
        CComPtr<IShellFolder2> realFolder;
        hr = SHParseDisplayName(directory, NULL, &pidl, 0, NULL);
        if (SUCCEEDED(hr))
            hr = SHELL_BindToObject(NULL, pidl, NULL, IID_IShellFolder2, reinterpret_cast<void **>(&realFolder));
        ok(hr == S_OK, "Temporary folder bind failed: %08lx\n", hr);
        if (SUCCEEDED(hr))
        {
            TestFillFailure(realFolder, FillEnumFailure, FALSE, FALSE);
            TestFillFailure(realFolder, FillNextFailure, FALSE, FALSE);
            TestFillFailure(realFolder, FillPartialFailure, FALSE, FALSE);
            TestFillFailure(realFolder, FillNullItem, FALSE, FALSE);
            TestFillFailure(realFolder, FillInsertFailure, FALSE, FALSE);
            TestFillFailure(realFolder, FillNextFailure, TRUE, FALSE);
            TestFillFailure(realFolder, FillNextFailure, FALSE, TRUE);
            TestFillFailure(realFolder, FillEmpty, FALSE, FALSE);
            TestFillFailure(realFolder, FillVeto, FALSE, FALSE);
            TestFillFailure(realFolder, FillReplaceGeneration, FALSE, FALSE);
            TestFillFailure(realFolder, FillReentrantRefresh, FALSE, FALSE);
            TestFillFailure(realFolder, FillEnumFailure, FALSE, FALSE, TRUE);
        }
    }
    else skip("Test files could not be created\n");
    for (UINT i = 0; i < 3; ++i)
    {
        wsprintfW(file, L"%s\\item%u.txt", directory, i);
        DeleteFileW(file);
    }
    RemoveDirectoryW(directory);
    CoUninitialize();
}
