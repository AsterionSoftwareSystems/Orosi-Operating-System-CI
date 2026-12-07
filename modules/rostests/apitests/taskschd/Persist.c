/*
 * PROJECT:     LiberNT api tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Task Scheduler 2.0: tasks and run history survive a reboot.
 *              PersistReg registers a time, a logon and a boot trigger task;
 *              PersistVerify runs after the reboot and checks them.
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#define COBJMACROS
#include <apitest.h>
#include <objbase.h>
#include <oleauto.h>
#include <initguid.h>
#include <taskschd.h>
#include <strsafe.h>
#include <aclapi.h>
#include <sddl.h>

#ifndef SCHED_S_TASK_HAS_NOT_RUN
#define SCHED_S_TASK_HAS_NOT_RUN    ((HRESULT)0x00041303)
#endif
#ifndef SCHED_S_TASK_RUNNING
#define SCHED_S_TASK_RUNNING        ((HRESULT)0x00041301)
#endif

static const WCHAR task_ns[] = L"http://schemas.microsoft.com/windows/2004/02/mit/task";
static const WCHAR time_name[] = L"PamG4Persist Time";
static const WCHAR logon_name[] = L"PamG4Persist Logon";
static const WCHAR boot_name[] = L"PamG4Persist Boot";
static const WCHAR boot_marker[] = L"C:\\tsk-boot.txt";

static VARIANT v_null, v_empty;

static void make_xml(WCHAR *buf, size_t cch, const WCHAR *triggers, const WCHAR *args)
{
    StringCchPrintfW(buf, cch,
        L"<?xml version=\"1.0\" encoding=\"UTF-16\"?>\n"
        L"<Task version=\"1.2\" xmlns=\"%s\">\n"
        L"  <RegistrationInfo><Description>persist apitest</Description></RegistrationInfo>\n"
        L"  <Triggers>%s</Triggers>\n"
        L"  <Principals><Principal id=\"Author\"><UserId>S-1-5-18</UserId>"
        L"<RunLevel>HighestAvailable</RunLevel></Principal></Principals>\n"
        L"  <Settings><MultipleInstancesPolicy>IgnoreNew</MultipleInstancesPolicy>"
        L"<DisallowStartIfOnBatteries>false</DisallowStartIfOnBatteries>"
        L"<AllowStartOnDemand>true</AllowStartOnDemand><Enabled>true</Enabled>"
        L"<ExecutionTimeLimit>PT5M</ExecutionTimeLimit></Settings>\n"
        L"  <Actions Context=\"Author\"><Exec><Command>%%SystemRoot%%\\System32\\cmd.exe</Command>"
        L"<Arguments>%s</Arguments></Exec></Actions>\n"
        L"</Task>\n", task_ns, triggers, args);
}

static HRESULT register_task(ITaskFolder *root, const WCHAR *name, const WCHAR *xml, IRegisteredTask **task)
{
    BSTR bname = SysAllocString(name), bxml = SysAllocString(xml);
    HRESULT hr;

    hr = ITaskFolder_RegisterTask(root, bname, bxml, TASK_CREATE_OR_UPDATE, v_null, v_null,
                                  TASK_LOGON_SERVICE_ACCOUNT, v_null, task);
    SysFreeString(bname);
    SysFreeString(bxml);
    return hr;
}

static IRegisteredTask *get_task(ITaskFolder *root, const WCHAR *name)
{
    BSTR bname = SysAllocString(name);
    IRegisteredTask *task = NULL;

    ITaskFolder_GetTask(root, bname, &task);
    SysFreeString(bname);
    return task;
}

static LONG wait_for_result(IRegisteredTask *task, DWORD timeout_ms)
{
    DWORD start = GetTickCount();
    LONG result = SCHED_S_TASK_HAS_NOT_RUN;

    while (GetTickCount() - start < timeout_ms)
    {
        if (IRegisteredTask_get_LastTaskResult(task, &result) == S_OK &&
            result != SCHED_S_TASK_HAS_NOT_RUN && result != SCHED_S_TASK_RUNNING)
            break;
        Sleep(500);
    }
    return result;
}

/* Number of listed tasks whose name is one of the three persist tasks. */
static int count_persist_tasks(ITaskFolder *root)
{
    IRegisteredTaskCollection *tasks = NULL;
    LONG count = 0, i;
    int found = 0;
    VARIANT idx;

    if (FAILED(ITaskFolder_GetTasks(root, 0, &tasks)) || !tasks) return -1;
    IRegisteredTaskCollection_get_Count(tasks, &count);
    V_VT(&idx) = VT_I4;
    for (i = 1; i <= count; i++)
    {
        IRegisteredTask *task = NULL;
        BSTR name = NULL;

        V_I4(&idx) = i;
        if (SUCCEEDED(IRegisteredTaskCollection_get_Item(tasks, idx, &task)) && task)
        {
            if (SUCCEEDED(IRegisteredTask_get_Name(task, &name)) && name &&
                (!wcscmp(name, time_name) || !wcscmp(name, logon_name) || !wcscmp(name, boot_name)))
                found++;
            SysFreeString(name);
            IRegisteredTask_Release(task);
        }
    }
    IRegisteredTaskCollection_Release(tasks);
    return found;
}

static BOOL connect_root(ITaskService **service, ITaskFolder **root)
{
    BSTR bpath;
    HRESULT hr;

    V_VT(&v_null) = VT_NULL;
    V_VT(&v_empty) = VT_EMPTY;
    *service = NULL;
    *root = NULL;

    hr = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    ok(SUCCEEDED(hr), "CoInitializeEx: 0x%08lx\n", hr);
    hr = CoCreateInstance(&CLSID_TaskScheduler, NULL, CLSCTX_INPROC_SERVER, &IID_ITaskService, (void **)service);
    if (FAILED(hr))
    {
        skip("TaskScheduler not available: 0x%08lx\n", hr);
        return FALSE;
    }
    hr = ITaskService_Connect(*service, v_null, v_null, v_null, v_null);
    if (FAILED(hr))
    {
        skip("Connect failed: 0x%08lx\n", hr);
        return FALSE;
    }
    bpath = SysAllocString(L"\\");
    hr = ITaskService_GetFolder(*service, bpath, root);
    SysFreeString(bpath);
    ok(hr == S_OK, "GetFolder: 0x%08lx\n", hr);
    return hr == S_OK;
}

START_TEST(PersistReg)
{
    ITaskService *service;
    ITaskFolder *root;

    if (connect_root(&service, &root))
    {
        WCHAR xml[4096], when[40];
        IRegisteredTask *task = NULL;
        IRunningTask *running = NULL;
        SYSTEMTIME st;
        LONG result;
        HRESULT hr;

        GetLocalTime(&st);
        StringCchPrintfW(when, ARRAYSIZE(when), L"%04u-%02u-%02uT23:59:00", st.wYear, st.wMonth, st.wDay);

        StringCchPrintfW(xml + 0, ARRAYSIZE(xml), L"<TimeTrigger><StartBoundary>%s</StartBoundary>"
                         L"<Enabled>true</Enabled></TimeTrigger>", when);
        {
            WCHAR full[4096];
            make_xml(full, ARRAYSIZE(full), xml, L"/c exit 0");
            hr = register_task(root, time_name, full, &task);
            ok(hr == S_OK, "register time task: 0x%08lx\n", hr);
            if (task) IRegisteredTask_Release(task);
            task = NULL;

            make_xml(full, ARRAYSIZE(full), L"<LogonTrigger><Enabled>true</Enabled></LogonTrigger>", L"/c exit 0");
            hr = register_task(root, logon_name, full, &task);
            ok(hr == S_OK, "register logon task: 0x%08lx\n", hr);
            if (hr == S_OK)
            {
                hr = IRegisteredTask_Run(task, v_empty, &running);
                ok(hr == S_OK, "Run logon task: 0x%08lx\n", hr);
                if (running) IRunningTask_Release(running);
                result = wait_for_result(task, 30000);
                ok(result == 0, "logon task LastTaskResult 0x%08lx\n", result);
                IRegisteredTask_Release(task);
            }
            task = NULL;

            DeleteFileW(boot_marker);
            make_xml(full, ARRAYSIZE(full), L"<BootTrigger><Enabled>true</Enabled></BootTrigger>",
                     L"/c echo boot > C:\\tsk-boot.txt");
            hr = register_task(root, boot_name, full, &task);
            ok(hr == S_OK, "register boot task: 0x%08lx\n", hr);
            if (task) IRegisteredTask_Release(task);
        }
        ok(count_persist_tasks(root) == 3, "expected 3 persist tasks, got %d\n", count_persist_tasks(root));
        ITaskFolder_Release(root);
    }
    if (service) ITaskService_Release(service);
    CoUninitialize();
}

START_TEST(PersistVerify)
{
    ITaskService *service;
    ITaskFolder *root;

    if (connect_root(&service, &root))
    {
        IRegisteredTask *task;
        DATE date;
        LONG result;
        BSTR xml, name;
        HRESULT hr;
        int found = count_persist_tasks(root);

        ok(found == 3, "after reboot: %d of 3 persist tasks listed\n", found);

        task = get_task(root, time_name);
        ok(task != NULL, "time task missing after reboot\n");
        if (task)
        {
            xml = NULL;
            hr = IRegisteredTask_get_Xml(task, &xml);
            ok(hr == S_OK && xml && wcsstr(xml, L"TimeTrigger"), "time task XML lost its trigger\n");
            SysFreeString(xml);
            date = 0;
            hr = IRegisteredTask_get_NextRunTime(task, &date);
            ok(hr == S_OK && date != 0, "time task NextRunTime not recomputed: 0x%08lx\n", hr);
            IRegisteredTask_Release(task);
        }

        task = get_task(root, logon_name);
        ok(task != NULL, "logon task missing after reboot\n");
        if (task)
        {
            xml = NULL;
            hr = IRegisteredTask_get_Xml(task, &xml);
            ok(hr == S_OK && xml && wcsstr(xml, L"LogonTrigger"), "logon task XML lost its trigger\n");
            SysFreeString(xml);
            result = 1;
            hr = IRegisteredTask_get_LastTaskResult(task, &result);
            ok(hr == S_OK && result == 0, "logon task run history lost: 0x%08lx result 0x%08lx\n", hr, result);
            date = 0;
            IRegisteredTask_get_LastRunTime(task, &date);
            ok(date != 0, "logon task LastRunTime lost\n");
            IRegisteredTask_Release(task);
        }

        task = get_task(root, boot_name);
        ok(task != NULL, "boot task missing after reboot\n");
        if (task)
        {
            result = wait_for_result(task, 90000);
            ok(result == 0, "boot trigger did not run the task after reboot: result 0x%08lx\n", result);
            ok(GetFileAttributesW(boot_marker) != INVALID_FILE_ATTRIBUTES, "boot task marker file missing\n");
            IRegisteredTask_Release(task);
        }

        name = SysAllocString(time_name);
        ITaskFolder_DeleteTask(root, name, 0);
        SysFreeString(name);
        name = SysAllocString(logon_name);
        ITaskFolder_DeleteTask(root, name, 0);
        SysFreeString(name);
        name = SysAllocString(boot_name);
        ITaskFolder_DeleteTask(root, name, 0);
        SysFreeString(name);
        ok(count_persist_tasks(root) == 0, "persist tasks remain after delete: %d\n", count_persist_tasks(root));
        DeleteFileW(boot_marker);
        ITaskFolder_Release(root);
    }
    if (service) ITaskService_Release(service);
    CoUninitialize();
}

/* Security descriptor round trip on a plain file: isolates what GetSecurity/SetSecurity rely on. */
START_TEST(SdFile)
{
    static WCHAR path[] = L"C:\\sdfile.tmp";
    PSECURITY_DESCRIPTOR sd = NULL, newsd = NULL;
    PACL dacl = NULL;
    BOOL present, defaulted;
    WCHAR *text = NULL;
    HANDLE file;
    DWORD err;

    file = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    ok(file != INVALID_HANDLE_VALUE, "create: %lu\n", GetLastError());
    if (file == INVALID_HANDLE_VALUE) return;
    CloseHandle(file);

    err = GetNamedSecurityInfoW(path, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, NULL, NULL, NULL, NULL, &sd);
    ok(!err, "baseline GetNamedSecurityInfo DACL: %lu\n", err);
    ok(ConvertSecurityDescriptorToStringSecurityDescriptorW(sd, SDDL_REVISION_1, DACL_SECURITY_INFORMATION, &text, NULL),
       "baseline to string: %lu\n", GetLastError());
    LocalFree(text);
    LocalFree(sd);

    ok(ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(A;;FA;;;SY)(A;;FA;;;BA)", SDDL_REVISION_1, &newsd, NULL),
       "parse sddl: %lu\n", GetLastError());
    GetSecurityDescriptorDacl(newsd, &present, &dacl, &defaulted);
    err = SetNamedSecurityInfoW(path, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, NULL, NULL, dacl, NULL);
    ok(!err, "SetNamedSecurityInfo DACL: %lu\n", err);

    sd = NULL;
    err = GetNamedSecurityInfoW(path, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, NULL, NULL, NULL, NULL, &sd);
    ok(!err, "GetNamedSecurityInfo after set (DACL): %lu\n", err);
    LocalFree(sd);
    sd = NULL;
    err = GetNamedSecurityInfoW(path, SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION,
                                NULL, NULL, NULL, NULL, &sd);
    ok(!err, "GetNamedSecurityInfo after set (OWNER|GROUP|DACL): %lu\n", err);
    if (sd)
    {
        text = NULL;
        ok(ConvertSecurityDescriptorToStringSecurityDescriptorW(sd, SDDL_REVISION_1, DACL_SECURITY_INFORMATION, &text, NULL),
           "string after set: %lu\n", GetLastError());
        LocalFree(text);
        LocalFree(sd);
    }
    LocalFree(newsd);
    DeleteFileW(path);
}
