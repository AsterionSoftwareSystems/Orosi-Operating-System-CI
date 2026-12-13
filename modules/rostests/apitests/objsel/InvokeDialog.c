/*
 * PROJECT:     Orosi API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     objsel.dll IDsObjectPicker: Initialize, InvokeDialog driven by a helper thread, DS_SELECTION_LIST
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */
#define COBJMACROS
#include <apitest.h>
#include <objbase.h>
#include <oleauto.h>
#include <objsel.h>
#include <sddl.h>

static const WCHAR *Attributes[] = { L"ObjectSid" };

typedef struct _DRIVER { const WCHAR *Names; BOOL Cancel; BOOL Seen; } DRIVER;

/* Finds the picker dialog of this process, types the names and presses OK (or Cancel). */
static BOOL CALLBACK FindPicker(HWND h, LPARAM l)
{
    HWND *out = (HWND *)l;
    WCHAR title[128];
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    if (pid != GetCurrentProcessId() || !IsWindowVisible(h)) return TRUE;
    if (!GetWindowTextW(h, title, 128)) return TRUE;
    if (wcsncmp(title, L"Select ", 7) == 0 && !wcsstr(title, L"(Advanced)")) { *out = h; return FALSE; }
    return TRUE;
}

static DWORD WINAPI Drive(LPVOID p)
{
    DRIVER *d = (DRIVER *)p;
    HWND dlg = NULL;
    int i;
    for (i = 0; i < 100 && !dlg; i++) { Sleep(100); EnumWindows(FindPicker, (LPARAM)&dlg); }
    if (!dlg) return 1;
    d->Seen = TRUE;
    if (d->Cancel) { PostMessageW(dlg, WM_COMMAND, IDCANCEL, 0); return 0; }
    {
        HWND edit = GetDlgItem(dlg, 108); /* IDC_PICK_NAMES */
        SendMessageW(edit, WM_SETTEXT, 0, (LPARAM)d->Names);
        Sleep(200);
        PostMessageW(dlg, WM_COMMAND, IDOK, 0);
    }
    /* A Name Not Found prompt would keep the dialog up: cancel it after a while so the test ends. */
    for (i = 0; i < 50; i++) { Sleep(100); if (!IsWindow(dlg)) break; }
    if (IsWindow(dlg)) { PostMessageW(dlg, WM_COMMAND, IDCANCEL, 0); return 2; }
    return 0;
}

static void RunPicker(const WCHAR *names, BOOL cancel, ULONG options, HRESULT *hr, IDataObject **data)
{
    IDsObjectPicker *picker = NULL;
    DSOP_SCOPE_INIT_INFO scope = { sizeof(scope), DSOP_SCOPE_TYPE_TARGET_COMPUTER,
        DSOP_SCOPE_FLAG_DEFAULT_FILTER_USERS | DSOP_SCOPE_FLAG_DEFAULT_FILTER_GROUPS | DSOP_SCOPE_FLAG_STARTING_SCOPE,
        { { 0, 0, 0 }, DSOP_DOWNLEVEL_FILTER_USERS | DSOP_DOWNLEVEL_FILTER_LOCAL_GROUPS | DSOP_DOWNLEVEL_FILTER_ALL_WELLKNOWN_SIDS }, NULL, NULL, S_OK };
    DSOP_INIT_INFO init = { sizeof(init), NULL, 1, &scope, options, 1, (PCWSTR *)Attributes };
    DRIVER d = { names, cancel, FALSE };
    HANDLE thread;
    *data = NULL;
    *hr = CoCreateInstance(&CLSID_DsObjectPicker, NULL, CLSCTX_INPROC_SERVER, &IID_IDsObjectPicker, (void **)&picker);
    ok(*hr == S_OK, "CoCreateInstance: 0x%lx\n", *hr);
    if (FAILED(*hr)) return;
    *hr = picker->lpVtbl->Initialize(picker, &init);
    ok(*hr == S_OK, "Initialize: 0x%lx\n", *hr);
    ok(scope.hr == S_OK, "target computer scope hr: 0x%lx\n", scope.hr);
    thread = CreateThread(NULL, 0, Drive, &d, 0, NULL);
    *hr = picker->lpVtbl->InvokeDialog(picker, NULL, data);
    WaitForSingleObject(thread, 15000);
    CloseHandle(thread);
    ok(d.Seen, "the picker dialog was not shown\n");
    picker->lpVtbl->Release(picker);
}

START_TEST(InvokeDialog)
{
    HRESULT hr;
    IDataObject *data;
    CoInitialize(NULL);

    /* 1. Cancel -> S_FALSE and no data object. */
    RunPicker(L"", TRUE, DSOP_FLAG_MULTISELECT, &hr, &data);
    ok(hr == S_FALSE, "cancelled InvokeDialog: 0x%lx\n", hr);
    ok(data == NULL, "cancelled dialog returned a data object\n");

    /* 2. Two names resolved on OK -> S_OK and a DS_SELECTION_LIST with both, class, WinNT path and ObjectSid. */
    RunPicker(L"Everyone; BUILTIN\\Administrators", FALSE, DSOP_FLAG_MULTISELECT, &hr, &data);
    ok(hr == S_OK, "InvokeDialog: 0x%lx\n", hr);
    ok(data != NULL, "no data object\n");
    if (data)
    {
        FORMATETC fe = { (CLIPFORMAT)RegisterClipboardFormatW(L"CFSTR_DSOP_DS_SELECTION_LIST"), NULL, DVASPECT_CONTENT, -1, TYMED_HGLOBAL };
        STGMEDIUM stm;
        hr = IDataObject_QueryGetData(data, &fe);
        ok(hr == S_OK, "QueryGetData: 0x%lx\n", hr);
        hr = IDataObject_GetData(data, &fe, &stm);
        ok(hr == S_OK, "GetData: 0x%lx\n", hr);
        if (SUCCEEDED(hr))
        {
            PDS_SELECTION_LIST list = GlobalLock(stm.hGlobal);
            ok(list != NULL, "no selection list\n");
            if (list)
            {
                ULONG i;
                ok(list->cItems == 2, "cItems %lu\n", list->cItems);
                ok(list->cFetchedAttributes == 1, "cFetchedAttributes %lu\n", list->cFetchedAttributes);
                for (i = 0; i < list->cItems; i++)
                {
                    DS_SELECTION *s = &list->aDsSelection[i];
                    PSID sid = NULL;
                    WCHAR name[128], domain[128];
                    DWORD cn = 128, cd = 128;
                    SID_NAME_USE use;
                    ok(s->pwzName && *s->pwzName, "item %lu: empty name\n", i);
                    ok(s->pwzADsPath && wcsncmp(s->pwzADsPath, L"WinNT://", 8) == 0, "item %lu: path %s\n", i, wine_dbgstr_w(s->pwzADsPath));
                    ok(s->pwzClass && (!wcscmp(s->pwzClass, L"group") || !wcscmp(s->pwzClass, L"wellKnownPrincipal")), "item %lu: class %s\n", i, wine_dbgstr_w(s->pwzClass));
                    ok(s->flScopeType == DSOP_SCOPE_TYPE_TARGET_COMPUTER, "item %lu: scope 0x%lx\n", i, s->flScopeType);
                    ok(s->pvarFetchedAttributes && V_VT(s->pvarFetchedAttributes) == (VT_ARRAY | VT_UI1), "item %lu: ObjectSid variant\n", i);
                    if (s->pvarFetchedAttributes && V_VT(s->pvarFetchedAttributes) == (VT_ARRAY | VT_UI1) &&
                        SUCCEEDED(SafeArrayAccessData(V_ARRAY(s->pvarFetchedAttributes), (void **)&sid)))
                    {
                        ok(IsValidSid(sid), "item %lu: invalid SID\n", i);
                        ok(LookupAccountSidW(NULL, sid, name, &cn, domain, &cd, &use) && !_wcsicmp(name, s->pwzName),
                           "item %lu: SID resolves to %s, name is %s\n", i, wine_dbgstr_w(name), wine_dbgstr_w(s->pwzName));
                        SafeArrayUnaccessData(V_ARRAY(s->pvarFetchedAttributes));
                    }
                }
                ok(wcscmp(list->aDsSelection[0].pwzName, L"Everyone") == 0, "first name %s\n", wine_dbgstr_w(list->aDsSelection[0].pwzName));
                GlobalUnlock(stm.hGlobal);
            }
            ReleaseStgMedium(&stm);
        }
        IDataObject_Release(data);
    }

    /* 3. Single-select rejects two names: the dialog stays up until the driver cancels it -> S_FALSE. */
    RunPicker(L"Everyone; Guests", FALSE, 0, &hr, &data);
    ok(hr == S_FALSE, "single-select with two names: 0x%lx\n", hr);
    if (data) IDataObject_Release(data);

    CoUninitialize();
}
