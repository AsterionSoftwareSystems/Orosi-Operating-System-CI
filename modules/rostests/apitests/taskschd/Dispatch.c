/*
 * PROJECT:     LiberNT api tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Task Scheduler 2.0: every object is an automation object (type info, names, Invoke)
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#define COBJMACROS
#include <apitest.h>
#include <objbase.h>
#include <oleauto.h>
#include <initguid.h>
#include <taskschd.h>

static void check_dispatch(IUnknown *unk, const WCHAR *name, const WCHAR *label)
{
    IDispatch *disp = NULL;
    ITypeInfo *info = NULL;
    UINT count = 0;
    DISPID id = 0;
    LPOLESTR names[1];
    VARIANT res;
    DISPPARAMS none = {0};
    HRESULT hr;

    hr = IUnknown_QueryInterface(unk, &IID_IDispatch, (void **)&disp);
    ok(hr == S_OK, "%S: QueryInterface(IDispatch) 0x%08lx\n", label, hr);
    if (!disp) return;

    hr = IDispatch_GetTypeInfoCount(disp, &count);
    ok(hr == S_OK && count == 1, "%S: GetTypeInfoCount 0x%08lx %u\n", label, hr, count);

    hr = IDispatch_GetTypeInfo(disp, 0, LOCALE_USER_DEFAULT, &info);
    ok(hr == S_OK && info, "%S: GetTypeInfo(0) 0x%08lx\n", label, hr);
    if (info) ITypeInfo_Release(info);
    info = (ITypeInfo *)(ULONG_PTR)1;
    hr = IDispatch_GetTypeInfo(disp, 1, LOCALE_USER_DEFAULT, &info);
    ok(hr == DISP_E_BADINDEX && !info, "%S: GetTypeInfo(1) 0x%08lx\n", label, hr);

    names[0] = (LPOLESTR)name;
    hr = IDispatch_GetIDsOfNames(disp, &IID_NULL, names, 1, LOCALE_USER_DEFAULT, &id);
    ok(hr == S_OK, "%S: GetIDsOfNames(%S) 0x%08lx\n", label, name, hr);
    names[0] = (LPOLESTR)L"NoSuchMemberOnThisObject";
    hr = IDispatch_GetIDsOfNames(disp, &IID_NULL, names, 1, LOCALE_USER_DEFAULT, &id);
    ok(hr == DISP_E_UNKNOWNNAME, "%S: unknown name 0x%08lx\n", label, hr);

    names[0] = (LPOLESTR)name;
    IDispatch_GetIDsOfNames(disp, &IID_NULL, names, 1, LOCALE_USER_DEFAULT, &id);
    VariantInit(&res);
    hr = IDispatch_Invoke(disp, id, &IID_NULL, LOCALE_USER_DEFAULT, DISPATCH_PROPERTYGET, &none, &res, NULL, NULL);
    ok(hr == S_OK || hr == S_FALSE || FAILED(hr), "%S: Invoke 0x%08lx\n", label, hr);
    ok(hr != DISP_E_MEMBERNOTFOUND && hr != E_NOTIMPL, "%S: Invoke(%S) routed to the object 0x%08lx\n", label, name, hr);
    VariantClear(&res);
    IDispatch_Release(disp);
}

START_TEST(Dispatch)
{
    ITaskService *service = NULL;
    ITaskDefinition *def = NULL;
    HRESULT hr;

    hr = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    ok(SUCCEEDED(hr), "CoInitializeEx 0x%08lx\n", hr);
    hr = CoCreateInstance(&CLSID_TaskScheduler, NULL, CLSCTX_INPROC_SERVER, &IID_ITaskService, (void **)&service);
    if (FAILED(hr)) { skip("TaskScheduler not available: 0x%08lx\n", hr); CoUninitialize(); return; }

    check_dispatch((IUnknown *)service, L"Connected", L"ITaskService");

    hr = ITaskService_NewTask(service, 0, &def);
    ok(hr == S_OK, "NewTask 0x%08lx\n", hr);
    if (def)
    {
        check_dispatch((IUnknown *)def, L"XmlText", L"ITaskDefinition");
        IRegistrationInfo *ri = NULL;
        if (SUCCEEDED(ITaskDefinition_get_RegistrationInfo(def, &ri)) && ri) { check_dispatch((IUnknown *)ri, L"Author", L"IRegistrationInfo"); IRegistrationInfo_Release(ri); }
        ITaskSettings *st = NULL;
        if (SUCCEEDED(ITaskDefinition_get_Settings(def, &st)) && st) { check_dispatch((IUnknown *)st, L"Enabled", L"ITaskSettings"); ITaskSettings_Release(st); }
        IPrincipal *pr = NULL;
        if (SUCCEEDED(ITaskDefinition_get_Principal(def, &pr)) && pr) { check_dispatch((IUnknown *)pr, L"RunLevel", L"IPrincipal"); IPrincipal_Release(pr); }
        ITriggerCollection *tc = NULL;
        if (SUCCEEDED(ITaskDefinition_get_Triggers(def, &tc)) && tc)
        {
            ITrigger *tr = NULL;
            check_dispatch((IUnknown *)tc, L"Count", L"ITriggerCollection");
            if (SUCCEEDED(ITriggerCollection_Create(tc, TASK_TRIGGER_DAILY, &tr)) && tr)
            {
                IDailyTrigger *dt = NULL;
                if (SUCCEEDED(ITrigger_QueryInterface(tr, &IID_IDailyTrigger, (void **)&dt)))
                { check_dispatch((IUnknown *)dt, L"DaysInterval", L"IDailyTrigger"); IDailyTrigger_Release(dt); }
                ITrigger_Release(tr);
            }
            ITriggerCollection_Release(tc);
        }
        IActionCollection *ac = NULL;
        if (SUCCEEDED(ITaskDefinition_get_Actions(def, &ac)) && ac)
        {
            check_dispatch((IUnknown *)ac, L"Count", L"IActionCollection");
            IActionCollection_Release(ac);
        }
        ITaskDefinition_Release(def);
    }
    ITaskService_Release(service);
    CoUninitialize();
}
