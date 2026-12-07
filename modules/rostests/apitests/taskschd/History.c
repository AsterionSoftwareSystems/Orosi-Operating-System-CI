/*
 * PROJECT:     LiberNT api tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Task Scheduler 2.0: the bounded run history the service keeps per task
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#define COBJMACROS
#include <apitest.h>
#include <objbase.h>
#include <oleauto.h>
#include <initguid.h>
#include <taskschd.h>
#include <strsafe.h>

#ifndef SCHED_S_TASK_RUNNING
#define SCHED_S_TASK_RUNNING        ((HRESULT)0x00041301)
#endif
#ifndef SCHED_S_TASK_HAS_NOT_RUN
#define SCHED_S_TASK_HAS_NOT_RUN    ((HRESULT)0x00041303)
#endif

struct history_entry
{
    ULONGLONG start;
    ULONGLONG end;
    DWORD result;
    DWORD reserved;
};

static const WCHAR state_key[] =
    L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Schedule\\TaskState\\LiberNT History";

static const WCHAR task_xml[] =
    L"<?xml version=\"1.0\" encoding=\"UTF-16\"?>\n"
    L"<Task version=\"1.2\" xmlns=\"http://schemas.microsoft.com/windows/2004/02/mit/task\">\n"
    L"  <Triggers/>\n"
    L"  <Principals><Principal id=\"Author\"><UserId>S-1-5-18</UserId><LogonType>ServiceAccount</LogonType></Principal></Principals>\n"
    L"  <Settings><AllowStartOnDemand>true</AllowStartOnDemand><Enabled>true</Enabled></Settings>\n"
    L"  <Actions Context=\"Author\"><Exec><Command>%SystemRoot%\\System32\\cmd.exe</Command>"
    L"<Arguments>/c exit 3</Arguments></Exec></Actions>\n"
    L"</Task>\n";

static DWORD read_history(struct history_entry *list, DWORD max)
{
    DWORD size = max * sizeof(*list), type = 0;
    HKEY key;
    LONG ret;

    ret = RegOpenKeyExW(HKEY_LOCAL_MACHINE, state_key, 0, KEY_READ, &key);
    if (ret) return 0;
    ret = RegQueryValueExW(key, L"History", NULL, &type, (BYTE *)list, &size);
    RegCloseKey(key);
    if (ret || type != REG_BINARY) return 0;
    return size / sizeof(*list);
}

static void run_and_wait(IRegisteredTask *task)
{
    IRunningTask *running = NULL;
    VARIANT v_null;
    HRESULT hr, result = SCHED_S_TASK_RUNNING;
    DWORD start = GetTickCount();

    VariantInit(&v_null);
    V_VT(&v_null) = VT_NULL;
    hr = IRegisteredTask_Run(task, v_null, &running);
    ok(hr == S_OK, "Run failed: 0x%08lx\n", hr);
    if (running) IRunningTask_Release(running);
    while (GetTickCount() - start < 20000)
    {
        IRegisteredTask_get_LastTaskResult(task, &result);
        if (result != SCHED_S_TASK_RUNNING && result != SCHED_S_TASK_HAS_NOT_RUN) break;
        Sleep(300);
    }
    ok(result == 3, "LastTaskResult: 0x%08lx\n", result);
}

static DWORD run_schtasks(const WCHAR *args)
{
    WCHAR cmd[MAX_PATH + 64];
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    DWORD code = 0xdeadbeef;

    StringCchPrintfW(cmd, ARRAYSIZE(cmd), L"schtasks.exe %s", args);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    if (!CreateProcessW(NULL, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi))
        return 0xfffffffe;
    WaitForSingleObject(pi.hProcess, 20000);
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return code;
}

START_TEST(History)
{
    static const WCHAR name[] = L"LiberNT History";
    struct history_entry list[20];
    ITaskService *service = NULL;
    ITaskFolder *root = NULL;
    IRegisteredTask *task = NULL;
    VARIANT v_null;
    BSTR bname, bxml;
    DWORD count, i;
    HRESULT hr;

    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    hr = CoCreateInstance(&CLSID_TaskScheduler, NULL, CLSCTX_INPROC_SERVER, &IID_ITaskService, (void **)&service);
    if (hr != S_OK)
    {
        skip("Task Scheduler is not available: 0x%08lx\n", hr);
        return;
    }
    VariantInit(&v_null);
    V_VT(&v_null) = VT_NULL;
    hr = ITaskService_Connect(service, v_null, v_null, v_null, v_null);
    ok(hr == S_OK, "Connect failed: 0x%08lx\n", hr);
    hr = ITaskService_GetFolder(service, NULL, &root);
    ok(hr == S_OK, "GetFolder failed: 0x%08lx\n", hr);
    if (hr != S_OK) goto done;

    bname = SysAllocString(name);
    bxml = SysAllocString(task_xml);
    ITaskFolder_DeleteTask(root, bname, 0);
    hr = ITaskFolder_RegisterTask(root, bname, bxml, TASK_CREATE, v_null, v_null, TASK_LOGON_SERVICE_ACCOUNT, v_null, &task);
    ok(hr == S_OK, "RegisterTask failed: 0x%08lx\n", hr);
    if (hr == S_OK)
    {
        run_and_wait(task);
        run_and_wait(task);

        /* schtasks /run starts the task through the same service path */
        ok(run_schtasks(L"/run /tn \"LiberNT History\"") == 0, "schtasks /run failed\n");
        {
            HRESULT result = SCHED_S_TASK_RUNNING;
            DWORD start = GetTickCount();

            while (GetTickCount() - start < 20000)
            {
                Sleep(300);
                if (read_history(list, ARRAYSIZE(list)) == 3 && list[2].end != ~0ULL) break;
            }
            IRegisteredTask_get_LastTaskResult(task, &result);
            ok(result == 3, "LastTaskResult after schtasks /run: 0x%08lx\n", result);
        }
        ok(run_schtasks(L"/run /tn \"LiberNT History missing\"") == 1, "schtasks /run of a missing task succeeded\n");
        ok(run_schtasks(L"/end /tn \"LiberNT History\"") != 0xfffffffe, "schtasks /end did not start\n");
        Sleep(500);

        ok(run_schtasks(L"/query /tn \"LiberNT History\"") == 0, "schtasks /query of the task failed\n");
        ok(run_schtasks(L"/query /fo LIST /v /tn \"LiberNT History\"") == 0, "schtasks /query /fo LIST /v failed\n");
        ok(run_schtasks(L"/query /fo CSV /nh") == 0, "schtasks /query /fo CSV /nh failed\n");
        ok(run_schtasks(L"/query /xml /tn \"LiberNT History\"") == 0, "schtasks /query /xml failed\n");
        ok(run_schtasks(L"/query /tn \"LiberNT History missing\"") == 1, "schtasks /query of a missing task succeeded\n");
        ok(run_schtasks(L"/query /fo BOGUS") == 1, "schtasks /query accepted a bad /fo\n");

        count =read_history(list, ARRAYSIZE(list));
        ok(count == 3, "history has %lu entries\n", count);
        for (i = 0; i < count; i++)
        {
            ok(list[i].result == 3, "entry %lu result 0x%08lx\n", i, list[i].result);
            ok(list[i].start && list[i].end >= list[i].start, "entry %lu times %I64u %I64u\n", i, list[i].start, list[i].end);
        }
        if (count == 3) ok(list[2].start >= list[1].start && list[1].start >= list[0].start, "history is not oldest first\n");
        IRegisteredTask_Release(task);
    }

    hr = ITaskFolder_DeleteTask(root, bname, 0);
    ok(hr == S_OK, "DeleteTask failed: 0x%08lx\n", hr);
    ok(read_history(list, ARRAYSIZE(list)) == 0, "history survived the task\n");
    SysFreeString(bname);
    SysFreeString(bxml);

done:
    if (root) ITaskFolder_Release(root);
    ITaskService_Release(service);
    CoUninitialize();
}
