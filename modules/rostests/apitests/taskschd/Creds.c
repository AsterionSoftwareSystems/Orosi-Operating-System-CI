/*
 * PROJECT:     LiberNT api tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Task Scheduler 2.0: tasks with stored credentials (TASK_LOGON_PASSWORD)
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 *
 * Needs an elevated administrator: it creates a local account, registers a
 * task that runs as it with its password, and checks the task really runs as
 * that account while nobody is logged on to it. Skipped otherwise.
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

static const WCHAR user_name[] = L"lntskcred";
static const WCHAR user_pass[] = L"LiberNT#Tsk2026pw";
static const WCHAR out_file[] = L"C:\\lntskcred.txt";

static DWORD run_cmd(const WCHAR *cmdline)
{
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    WCHAR buf[512];
    DWORD code = ~0u;

    StringCchCopyW(buf, ARRAYSIZE(buf), cmdline);
    if (!CreateProcessW(NULL, buf, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi))
        return ~0u;
    WaitForSingleObject(pi.hProcess, 60000);
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    return code;
}

static void make_xml(WCHAR *buf, size_t cch)
{
    StringCchPrintfW(buf, cch,
        L"<?xml version=\"1.0\" encoding=\"UTF-16\"?>\n"
        L"<Task version=\"1.2\" xmlns=\"http://schemas.microsoft.com/windows/2004/02/mit/task\">\n"
        L"  <Triggers/>\n"
        L"  <Principals><Principal id=\"Author\"><UserId>%s</UserId><LogonType>Password</LogonType></Principal></Principals>\n"
        L"  <Settings><AllowStartOnDemand>true</AllowStartOnDemand><Enabled>true</Enabled>"
        L"<ExecutionTimeLimit>PT5M</ExecutionTimeLimit></Settings>\n"
        L"  <Actions Context=\"Author\"><Exec><Command>%%SystemRoot%%\\System32\\cmd.exe</Command>"
        L"<Arguments>/c whoami &gt; %s</Arguments></Exec></Actions>\n"
        L"</Task>\n", user_name, out_file);
}

static LONG wait_for_result(IRegisteredTask *task, DWORD timeout_ms)
{
    DWORD start = GetTickCount();
    HRESULT result = SCHED_S_TASK_HAS_NOT_RUN;

    while (GetTickCount() - start < timeout_ms)
    {
        IRegisteredTask_get_LastTaskResult(task, &result);
        if (result != SCHED_S_TASK_HAS_NOT_RUN && result != SCHED_S_TASK_RUNNING) break;
        Sleep(500);
    }
    return result;
}

START_TEST(Creds)
{
    static const WCHAR name[] = L"LiberNT Creds";
    VARIANT v_null, v_user, v_pass, v_bad;
    ITaskService *service = NULL;
    ITaskFolder *root = NULL;
    IRegisteredTask *task = NULL;
    IRunningTask *running = NULL;
    WCHAR xml[2048], cmd[256];
    BSTR bname, bxml;
    HRESULT hr;
    char data[256] = "";
    DWORD got = 0;
    HANDLE file;
    LONG result;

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

    StringCchPrintfW(cmd, ARRAYSIZE(cmd), L"cmd.exe /c net user %s \"%s\" /add", user_name, user_pass);
    run_cmd(cmd);
    StringCchPrintfW(cmd, ARRAYSIZE(cmd), L"cmd.exe /c net user %s \"%s\"", user_name, user_pass);
    if (run_cmd(cmd))
    {
        skip("cannot create the local account\n");
        goto done;
    }

    make_xml(xml, ARRAYSIZE(xml));
    bname = SysAllocString(name);
    bxml = SysAllocString(xml);
    ITaskFolder_DeleteTask(root, bname, 0);
    DeleteFileW(out_file);
    {
        /* the account cannot create files in C:\, so hand it a writable one */
        SECURITY_DESCRIPTOR sd;
        SECURITY_ATTRIBUTES sa = { sizeof(sa), &sd, FALSE };
        HANDLE pre;

        InitializeSecurityDescriptor(&sd, SECURITY_DESCRIPTOR_REVISION);
        SetSecurityDescriptorDacl(&sd, TRUE, NULL, FALSE);
        pre = CreateFileW(out_file, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, CREATE_ALWAYS, 0, NULL);
        ok(pre != INVALID_HANDLE_VALUE, "cannot create the output file: %lu\n", GetLastError());
        if (pre != INVALID_HANDLE_VALUE) CloseHandle(pre);
    }

    VariantInit(&v_user);
    V_VT(&v_user) = VT_BSTR;
    V_BSTR(&v_user) = SysAllocString(user_name);
    VariantInit(&v_bad);
    V_VT(&v_bad) = VT_BSTR;
    V_BSTR(&v_bad) = SysAllocString(L"definitely not the password");
    hr = ITaskFolder_RegisterTask(root, bname, bxml, TASK_CREATE, v_user, v_bad, TASK_LOGON_PASSWORD, v_null, &task);
    ok(FAILED(hr), "a wrong password was accepted: 0x%08lx\n", hr);
    if (task) { IRegisteredTask_Release(task); task = NULL; }
    ITaskFolder_DeleteTask(root, bname, 0);

    VariantInit(&v_pass);
    V_VT(&v_pass) = VT_BSTR;
    V_BSTR(&v_pass) = SysAllocString(user_pass);

    /* a password task needs its password, also under a name that squashes onto another task's secret */
    hr = ITaskFolder_RegisterTask(root, bname, bxml, TASK_CREATE, v_user, v_null, TASK_LOGON_PASSWORD, v_null, &task);
    ok(FAILED(hr), "a password task without a password was accepted: 0x%08lx\n", hr);
    if (task) { IRegisteredTask_Release(task); task = NULL; }
    ITaskFolder_DeleteTask(root, bname, 0);

    hr = ITaskFolder_RegisterTask(root, bname, bxml, TASK_CREATE, v_user, v_pass, TASK_LOGON_PASSWORD, v_null, &task);
    ok(hr == S_OK, "RegisterTask with a password failed: 0x%08lx\n", hr);
    if (task) { IRegisteredTask_Release(task); task = NULL; }
    {
        static const WCHAR other[] = L"LiberNT Creds_other";
        BSTR bother = SysAllocString(other);
        IRegisteredTask *t2 = NULL;

        hr = ITaskFolder_RegisterTask(root, bother, bxml, TASK_CREATE, v_user, v_null, TASK_LOGON_PASSWORD, v_null, &t2);
        ok(FAILED(hr), "a second password task without a password was accepted: 0x%08lx\n", hr);
        if (t2) IRegisteredTask_Release(t2);
        ITaskFolder_DeleteTask(root, bother, 0);
        SysFreeString(bother);
    }
    ITaskFolder_DeleteTask(root, bname, 0);
    hr = ITaskFolder_RegisterTask(root, bname, bxml, TASK_CREATE, v_user, v_pass, TASK_LOGON_PASSWORD, v_null, &task);
    ok(hr == S_OK, "RegisterTask with a password failed: 0x%08lx\n", hr);
    if (hr == S_OK)
    {
        hr = IRegisteredTask_Run(task, v_null, &running);
        ok(hr == S_OK, "Run failed: 0x%08lx\n", hr);
        if (running) IRunningTask_Release(running);
        result = wait_for_result(task, 30000);
        ok(result == 0, "LastTaskResult: 0x%08lx\n", result);

        file = CreateFileW(out_file, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
        ok(file != INVALID_HANDLE_VALUE, "the task wrote no output: %lu\n", GetLastError());
        if (file != INVALID_HANDLE_VALUE)
        {
            ReadFile(file, data, sizeof(data) - 1, &got, NULL);
            CloseHandle(file);
            data[got] = 0;
            ok(strstr(data, "lntskcred") != NULL, "task ran as: %s\n", data);
        }
        IRegisteredTask_Release(task);
    }

    hr = ITaskFolder_DeleteTask(root, bname, 0);
    ok(hr == S_OK, "DeleteTask failed: 0x%08lx\n", hr);
    SysFreeString(bname);
    SysFreeString(bxml);
    VariantClear(&v_user);
    VariantClear(&v_pass);
    VariantClear(&v_bad);
    DeleteFileW(out_file);
    StringCchPrintfW(cmd, ARRAYSIZE(cmd), L"cmd.exe /c net user %s /delete", user_name);
    run_cmd(cmd);

done:
    if (root) ITaskFolder_Release(root);
    ITaskService_Release(service);
    CoUninitialize();
}
