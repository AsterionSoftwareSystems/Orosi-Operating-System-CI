/*
 * PROJECT:     LiberNT
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Tests for the netsh advfirewall context and netsh command errors
 * COPYRIGHT:   Copyright 2026 Ahmed ARIF <arif.ing@outlook.com>
 */

#include <apitest.h>

#define COBJMACROS
#include <windows.h>
#include <ole2.h>
#include <netfw.h>
#include <stdio.h>
#include <string.h>

#define OUTPUT_SIZE 16384

/* Runs netsh.exe with the given arguments; its stdout and stderr, with CR removed */
static
BOOL
RunNetsh(
    _In_ PCWSTR Arguments,
    _Out_writes_(Size) char *Output,
    _In_ DWORD Size,
    _Out_ DWORD *ExitCode)
{
    SECURITY_ATTRIBUTES Security = { sizeof(Security), NULL, TRUE };
    PROCESS_INFORMATION Process;
    STARTUPINFOW Startup;
    HANDLE Read, Write;
    WCHAR Command[512];
    DWORD Total = 0, Count, i, j;

    Output[0] = 0;
    *ExitCode = 0xFFFFFFFF;
    if (!CreatePipe(&Read, &Write, &Security, 0))
        return FALSE;
    SetHandleInformation(Read, HANDLE_FLAG_INHERIT, 0);

    ZeroMemory(&Startup, sizeof(Startup));
    Startup.cb = sizeof(Startup);
    Startup.dwFlags = STARTF_USESTDHANDLES;
    Startup.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    Startup.hStdOutput = Write;
    Startup.hStdError = Write;
    _snwprintf(Command, ARRAYSIZE(Command) - 1, L"netsh.exe %ls", Arguments);
    Command[ARRAYSIZE(Command) - 1] = UNICODE_NULL;
    if (!CreateProcessW(NULL, Command, NULL, NULL, TRUE, 0, NULL, NULL, &Startup, &Process))
    {
        CloseHandle(Read);
        CloseHandle(Write);
        return FALSE;
    }
    CloseHandle(Write);

    while (Total < Size - 1 && ReadFile(Read, Output + Total, Size - 1 - Total, &Count, NULL) && Count != 0)
        Total += Count;
    Output[Total] = 0;
    CloseHandle(Read);

    ok(WaitForSingleObject(Process.hProcess, 30000) == WAIT_OBJECT_0, "netsh %ls did not end\n", Arguments);
    GetExitCodeProcess(Process.hProcess, ExitCode);
    CloseHandle(Process.hProcess);
    CloseHandle(Process.hThread);

    for (i = 0, j = 0; Output[i] != 0; i++)
    {
        if (Output[i] != '\r')
            Output[j++] = Output[i];
    }
    Output[j] = 0;
    return TRUE;
}

static const struct
{
    NET_FW_PROFILE_TYPE2 Type;
    const char *Name;
} Profiles[] =
{
    { NET_FW_PROFILE2_DOMAIN, "Domain" },
    { NET_FW_PROFILE2_PRIVATE, "Private" },
    { NET_FW_PROFILE2_PUBLIC, "Public" },
};

/* What "show <profiles> state" prints on Windows 11 26100 for these profiles */
static
BOOL
ExpectedState(
    _In_ INetFwPolicy2 *Policy,
    _In_ LONG Mask,
    _Out_writes_(Size) char *Expected,
    _In_ size_t Size)
{
    VARIANT_BOOL Enabled;
    size_t Length;
    ULONG i;
    HRESULT hr;

    Expected[0] = 0;
    for (i = 0; i < ARRAYSIZE(Profiles); i++)
    {
        if (!(Mask & Profiles[i].Type))
            continue;
        hr = INetFwPolicy2_get_FirewallEnabled(Policy, Profiles[i].Type, &Enabled);
        ok_hex(hr, S_OK);
        if (FAILED(hr))
            return FALSE;
        Length = strlen(Expected);
        _snprintf(Expected + Length, Size - Length - 1,
                  "\n%s Profile Settings: \n"
                  "----------------------------------------------------------------------\n"
                  "State                                 %s\n",
                  Profiles[i].Name, Enabled ? "ON" : "OFF");
        Expected[Size - 1] = 0;
    }
    Length = strlen(Expected);
    _snprintf(Expected + Length, Size - Length - 1, "Ok.\n\n");
    Expected[Size - 1] = 0;
    return TRUE;
}

static
VOID
TestShow(
    _In_ INetFwPolicy2 *Policy,
    _In_ PCWSTR Arguments,
    _In_ LONG Mask)
{
    static char Output[OUTPUT_SIZE], Expected[OUTPUT_SIZE];
    DWORD ExitCode;

    if (!ExpectedState(Policy, Mask, Expected, sizeof(Expected)))
        return;
    ok(RunNetsh(Arguments, Output, sizeof(Output), &ExitCode), "netsh %ls did not start: %lu\n", Arguments, GetLastError());
    ok(ExitCode == 0, "netsh %ls: exit %lu\n", Arguments, ExitCode);
    ok(strcmp(Output, Expected) == 0, "netsh %ls printed\n[%s]\nexpected\n[%s]\n", Arguments, Output, Expected);
}

static
VOID
TestSetState(
    _In_ INetFwPolicy2 *Policy)
{
    static char Output[OUTPUT_SIZE];
    VARIANT_BOOL Was = VARIANT_FALSE, Now = VARIANT_FALSE;
    DWORD ExitCode;
    HRESULT hr;

    hr = INetFwPolicy2_get_FirewallEnabled(Policy, NET_FW_PROFILE2_PRIVATE, &Was);
    ok_hex(hr, S_OK);
    if (FAILED(hr))
        return;

    ok(RunNetsh(Was ? L"advfirewall set privateprofile state off" : L"advfirewall set privateprofile state on",
                Output, sizeof(Output), &ExitCode), "netsh did not start\n");
    ok(ExitCode == 0, "set state: exit %lu, printed [%s]\n", ExitCode, Output);
    ok(strcmp(Output, "Ok.\n\n") == 0, "set state printed [%s]\n", Output);
    hr = INetFwPolicy2_get_FirewallEnabled(Policy, NET_FW_PROFILE2_PRIVATE, &Now);
    ok_hex(hr, S_OK);
    ok(Now == (Was ? VARIANT_FALSE : VARIANT_TRUE), "private profile state %d after set, was %d\n", Now, Was);
    TestShow(Policy, L"advfirewall show privateprofile state", NET_FW_PROFILE2_PRIVATE);

    /* put it back */
    ok(RunNetsh(Was ? L"advfirewall set privateprofile state on" : L"advfirewall set privateprofile state off",
                Output, sizeof(Output), &ExitCode), "netsh did not start\n");
    ok(ExitCode == 0, "restore state: exit %lu, printed [%s]\n", ExitCode, Output);
    hr = INetFwPolicy2_get_FirewallEnabled(Policy, NET_FW_PROFILE2_PRIVATE, &Now);
    ok_hex(hr, S_OK);
    ok(Now == Was, "private profile state %d after the restore, was %d\n", Now, Was);
}

static
VOID
TestBadArguments(VOID)
{
    static char Output[OUTPUT_SIZE];
    DWORD ExitCode;

    /* a setting this context does not know: no Ok., a failing exit code */
    ok(RunNetsh(L"advfirewall show allprofiles nosuchsetting", Output, sizeof(Output), &ExitCode), "netsh did not start\n");
    ok(ExitCode != 0, "exit %lu\n", ExitCode);
    ok(strstr(Output, "Ok.") == NULL, "printed [%s]\n", Output);

    ok(RunNetsh(L"advfirewall set allprofiles state maybe", Output, sizeof(Output), &ExitCode), "netsh did not start\n");
    ok(ExitCode != 0, "exit %lu\n", ExitCode);
    ok(strstr(Output, "Ok.") == NULL, "printed [%s]\n", Output);
}

START_TEST(advfirewall)
{
    INetFwPolicy2 *Policy = NULL;
    LONG Current = 0;
    HRESULT hr;

    hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    ok_hex(hr, S_OK);
    hr = CoCreateInstance(&CLSID_NetFwPolicy2, NULL, CLSCTX_INPROC_SERVER, &IID_INetFwPolicy2, (void **)&Policy);
    ok_hex(hr, S_OK);
    if (FAILED(hr))
    {
        CoUninitialize();
        return;
    }

    TestShow(Policy, L"advfirewall show allprofiles state", NET_FW_PROFILE2_ALL);
    TestShow(Policy, L"advfirewall show domainprofile state", NET_FW_PROFILE2_DOMAIN);
    TestShow(Policy, L"advfirewall show privateprofile state", NET_FW_PROFILE2_PRIVATE);
    TestShow(Policy, L"advfirewall show publicprofile state", NET_FW_PROFILE2_PUBLIC);
    hr = INetFwPolicy2_get_CurrentProfileTypes(Policy, &Current);
    ok_hex(hr, S_OK);
    if (SUCCEEDED(hr))
        TestShow(Policy, L"advfirewall show currentprofile state", Current);
    TestSetState(Policy);
    TestBadArguments();

    INetFwPolicy2_Release(Policy);
    CoUninitialize();
}

START_TEST(commands)
{
    static char Output[OUTPUT_SIZE];
    DWORD ExitCode;

    /* a command line netsh cannot run says so (Windows: "The following command was not found: ...") */
    ok(RunNetsh(L"nosuchcontext", Output, sizeof(Output), &ExitCode), "netsh did not start\n");
    ok(ExitCode == 1, "exit %lu\n", ExitCode);
    ok(strstr(Output, "The following command was not found: nosuchcontext.") != NULL, "printed [%s]\n", Output);

    ok(RunNetsh(L"advfirewall nosuchcommand x", Output, sizeof(Output), &ExitCode), "netsh did not start\n");
    ok(ExitCode == 1, "exit %lu\n", ExitCode);
    ok(strstr(Output, "The following command was not found: advfirewall nosuchcommand x.") != NULL, "printed [%s]\n", Output);
}
