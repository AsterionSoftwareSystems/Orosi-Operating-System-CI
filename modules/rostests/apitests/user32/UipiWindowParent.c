/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     UIPI across integrity levels for parent and owner changes, messages and hooks:
 *              a caller may adopt a lower window under its own; a lower caller reaches nothing above it
 */
#include "precomp.h"
#include <winreg.h>
#include <sddl.h>

#define UIPI_PRIVATE_MSG (WM_USER + 0x55)

static LONG PrivateSeen;

static LRESULT CALLBACK
HighProc(HWND Window, UINT Message, WPARAM WParam, LPARAM LParam)
{
    if (Message == UIPI_PRIVATE_MSG)
    {
        InterlockedIncrement(&PrivateSeen);
        return 0x1234;
    }
    return DefWindowProcW(Window, Message, WParam, LParam);
}

static LRESULT CALLBACK
ChildHookProc(int Code, WPARAM WParam, LPARAM LParam)
{
    return CallNextHookEx(NULL, Code, WParam, LParam);
}

static void
PumpFor(DWORD Milliseconds)
{
    DWORD Start = GetTickCount();
    MSG Msg;

    while (GetTickCount() - Start < Milliseconds)
    {
        while (PeekMessageW(&Msg, NULL, 0, 0, PM_REMOVE))
            DispatchMessageW(&Msg);
        Sleep(10);
    }
}

static HWND
CreateTopLevel(LPCWSTR ClassName, WNDPROC Proc)
{
    WNDCLASSW Class = { 0 };

    Class.lpfnWndProc = Proc;
    Class.hInstance = GetModuleHandleW(NULL);
    Class.lpszClassName = ClassName;
    RegisterClassW(&Class);
    return CreateWindowExW(0, ClassName, ClassName, WS_OVERLAPPEDWINDOW, 0, 0, 200, 100,
                           NULL, NULL, Class.hInstance, NULL);
}

/* Runs at low integrity: exit code 1 when the operation went through, 0 when refused, plus the
   last error in bits 8..23 */
static int
UipiChild(const char *Role, HWND High, HWND Other)
{
    DWORD Error = 0;
    int Done = 0;

    if (!strcmp(Role, "host"))
    {
        HWND Low = CreateTopLevel(L"UipiTestLow", DefWindowProcW);
        PumpFor(5000);
        return Low && (GetParent(Low) == High || GetWindow(Low, GW_OWNER) == High);
    }
    if (!strcmp(Role, "selfparent"))
    {
        HWND Low = CreateTopLevel(L"UipiTestLow", DefWindowProcW);
        SetLastError(0);
        SetParent(Low, High);
        Done = GetParent(Low) == High;
        Error = GetLastError();
    }
    else if (!strcmp(Role, "selfowner"))
    {
        HWND Low = CreateTopLevel(L"UipiTestLow", DefWindowProcW);
        SetLastError(0);
        SetWindowLongPtrW(Low, GWLP_HWNDPARENT, (LONG_PTR)High);
        Done = GetWindow(Low, GW_OWNER) == High;
        Error = GetLastError();
    }
    else if (!strcmp(Role, "movehigh"))
    {
        HWND Low = CreateTopLevel(L"UipiTestLow", DefWindowProcW);
        SetLastError(0);
        SetParent(Other, Low);
        Done = GetParent(Other) == Low;
        Error = GetLastError();
    }
    else if (!strcmp(Role, "send"))
    {
        DWORD_PTR Result = 0;
        SetLastError(0);
        Done = SendMessageTimeoutW(High, UIPI_PRIVATE_MSG, 0, 0, SMTO_ABORTIFHUNG, 2000, &Result) &&
               Result == 0x1234;
        Error = GetLastError();
    }
    else if (!strcmp(Role, "post"))
    {
        SetLastError(0);
        Done = PostMessageW(High, UIPI_PRIVATE_MSG, 0, 0);
        Error = GetLastError();
    }
    else if (!strcmp(Role, "hook"))
    {
        HHOOK Hook;
        SetLastError(0);
        Hook = SetWindowsHookExW(WH_GETMESSAGE, ChildHookProc, GetModuleHandleW(NULL),
                                 GetWindowThreadProcessId(High, NULL));
        Done = Hook != NULL;
        Error = GetLastError();
        if (Hook)
            UnhookWindowsHookEx(Hook);
    }
    return Done | (int)((Error & 0xffff) << 8);
}

static BOOL
UipiPolicyOn(void)
{
    DWORD Value = 1, Size = sizeof(Value);

    if (RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Policies\\System",
                     L"EnableLUA", RRF_RT_REG_DWORD, NULL, &Value, &Size) != ERROR_SUCCESS)
        return TRUE;
    return Value != 0;
}

static DWORD
CurrentIntegrity(void)
{
    BYTE Buffer[64];
    DWORD Length, Rid = 0;
    HANDLE Token;
    TOKEN_MANDATORY_LABEL *Label = (TOKEN_MANDATORY_LABEL *)Buffer;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Token))
        return 0;
    if (GetTokenInformation(Token, TokenIntegrityLevel, Buffer, sizeof(Buffer), &Length))
        Rid = *GetSidSubAuthority(Label->Label.Sid, *GetSidSubAuthorityCount(Label->Label.Sid) - 1);
    CloseHandle(Token);
    return Rid;
}

static BOOL
StartLowChild(const char *Role, HWND High, HWND Other, PROCESS_INFORMATION *Process)
{
    char Exe[MAX_PATH], Command[MAX_PATH + 96];
    STARTUPINFOA Startup = { sizeof(Startup) };
    HANDLE Self = NULL, Token = NULL;
    PSID Low = NULL;
    TOKEN_MANDATORY_LABEL Label = { { 0 } };
    BOOL Ok = FALSE;

    GetModuleFileNameA(NULL, Exe, sizeof(Exe));
    sprintf(Command, "\"%s\" UipiWindowParent child %s %p %p", Exe, Role, High, Other);
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_ALL_ACCESS, &Self) &&
        DuplicateTokenEx(Self, TOKEN_ALL_ACCESS, NULL, SecurityImpersonation, TokenPrimary, &Token) &&
        ConvertStringSidToSidW(L"S-1-16-4096", &Low))
    {
        Label.Label.Attributes = SE_GROUP_INTEGRITY;
        Label.Label.Sid = Low;
        Ok = SetTokenInformation(Token, TokenIntegrityLevel, &Label, sizeof(Label) + GetLengthSid(Low)) &&
             CreateProcessAsUserA(Token, NULL, Command, NULL, NULL, FALSE, 0, NULL, NULL, &Startup, Process);
    }
    if (Low)
        LocalFree(Low);
    if (Token)
        CloseHandle(Token);
    if (Self)
        CloseHandle(Self);
    return Ok;
}

static DWORD
WaitChild(PROCESS_INFORMATION *Process)
{
    DWORD Code = 0xffffffff;

    while (WaitForSingleObject(Process->hProcess, 10) == WAIT_TIMEOUT)
        PumpFor(10);
    GetExitCodeProcess(Process->hProcess, &Code);
    CloseHandle(Process->hThread);
    CloseHandle(Process->hProcess);
    return Code;
}

/* The higher caller adopts (Parent) or owns (!Parent) a window of a lower process: Chrome's browser
   does this with the output window of its low integrity GPU process */
static void
TestAdoptLowerWindow(HWND High, HWND Other, BOOL Parent)
{
    PROCESS_INFORMATION Process;
    HWND Low = NULL;
    DWORD Start;

    if (!StartLowChild("host", High, Other, &Process))
    {
        skip("cannot start a low integrity child (%lu)\n", GetLastError());
        return;
    }
    for (Start = GetTickCount(); !Low && GetTickCount() - Start < 3000; )
    {
        PumpFor(50);
        Low = FindWindowW(L"UipiTestLow", NULL);
    }
    ok(Low != NULL, "low window not found\n");
    if (Low && Parent)
    {
        SetWindowLongPtrW(Low, GWL_STYLE, (GetWindowLongPtrW(Low, GWL_STYLE) & ~WS_POPUP) | WS_CHILD);
        ok(SetParent(Low, High) != NULL, "SetParent(low window, own window) failed with %lu\n", GetLastError());
        ok(GetParent(Low) == High, "parent is %p, expected %p\n", GetParent(Low), High);
    }
    else if (Low)
    {
        SetWindowLongPtrW(Low, GWLP_HWNDPARENT, (LONG_PTR)High);
        ok(GetWindow(Low, GW_OWNER) == High, "owner is %p, expected %p (error %lu)\n",
           GetWindow(Low, GW_OWNER), High, GetLastError());
    }
    ok(WaitChild(&Process) == 1, "the low child did not see the adoption\n");
}

static void
TestLowerCallerRefused(HWND High, HWND Other, const char *Role, DWORD ExpectedError)
{
    PROCESS_INFORMATION Process;
    LONG Seen = PrivateSeen;
    DWORD Code;

    if (!StartLowChild(Role, High, Other, &Process))
    {
        skip("cannot start a low integrity child (%lu)\n", GetLastError());
        return;
    }
    Code = WaitChild(&Process);
    PumpFor(300);
    ok((Code & 1) == 0, "%s: a low integrity caller reached the higher window\n", Role);
    ok(((Code >> 8) & 0xffff) == ExpectedError, "%s: error %lu, expected %lu\n",
       Role, (Code >> 8) & 0xffff, ExpectedError);
    ok(PrivateSeen == Seen, "%s: the higher window received %ld private message(s)\n", Role, PrivateSeen - Seen);
}

START_TEST(UipiWindowParent)
{
    /* Windows 11 26100 answers an owner above the caller with ERROR_INVALID_PARAMETER, the rest with
       ERROR_ACCESS_DENIED */
    static const struct { const char *Role; DWORD Error; } Refused[] =
    {
        { "selfparent", ERROR_ACCESS_DENIED },
        { "selfowner", ERROR_INVALID_PARAMETER },
        { "movehigh", ERROR_ACCESS_DENIED },
        { "send", ERROR_ACCESS_DENIED },
        { "post", ERROR_ACCESS_DENIED },
        { "hook", ERROR_ACCESS_DENIED },
    };
    char **Argv;
    HWND High, Other;
    int Argc, i;

    Argc = winetest_get_mainargs(&Argv);
    if (Argc == 6 && !strcmp(Argv[2], "child"))
    {
        HWND HighArg = NULL, OtherArg = NULL;
        if (sscanf(Argv[4], "%p", &HighArg) != 1 || sscanf(Argv[5], "%p", &OtherArg) != 1)
            ExitProcess(0xff);
        ExitProcess(UipiChild(Argv[3], HighArg, OtherArg));
    }

    if (CurrentIntegrity() <= SECURITY_MANDATORY_LOW_RID)
    {
        skip("the test already runs at low integrity\n");
        return;
    }
    High = CreateTopLevel(L"UipiTestHigh", HighProc);
    Other = CreateTopLevel(L"UipiTestOther", DefWindowProcW);
    ok(High && Other, "cannot create the test windows\n");
    if (!High || !Other)
        return;

    TestAdoptLowerWindow(High, Other, TRUE);
    TestAdoptLowerWindow(High, Other, FALSE);

    if (!UipiPolicyOn())
        skip("UIPI is off (EnableLUA is 0): a lower caller is not refused\n");
    else
        for (i = 0; i < (int)ARRAYSIZE(Refused); i++)
            TestLowerCallerRefused(High, Other, Refused[i].Role, Refused[i].Error);

    DestroyWindow(Other);
    DestroyWindow(High);
}
