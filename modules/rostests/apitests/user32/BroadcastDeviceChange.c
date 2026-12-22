/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Tests that a WM_DEVICECHANGE volume broadcast reaches a window of another thread
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "precomp.h"
#include <dbt.h>

#define TEST_UNITMASK (1u << 25)

static HANDLE Ready, Received;
static HWND Window;
static WPARAM LastEvent;
static DEV_BROADCAST_VOLUME LastVolume;
static LONG Count;

static LRESULT CALLBACK
WndProc(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    if (Msg == WM_DEVICECHANGE && (wParam == DBT_DEVICEARRIVAL || wParam == DBT_DEVICEREMOVECOMPLETE) && lParam)
    {
        PDEV_BROADCAST_VOLUME Volume = (PDEV_BROADCAST_VOLUME)lParam;

        if (Volume->dbcv_devicetype == DBT_DEVTYP_VOLUME && Volume->dbcv_size >= sizeof(*Volume) &&
            Volume->dbcv_unitmask == TEST_UNITMASK)
        {
            LastEvent = wParam;
            LastVolume = *Volume;
            InterlockedIncrement(&Count);
            SetEvent(Received);
        }
        return TRUE;
    }
    return DefWindowProcW(hWnd, Msg, wParam, lParam);
}

static DWORD WINAPI
WindowThread(PVOID Parameter)
{
    MSG Msg;

    UNREFERENCED_PARAMETER(Parameter);
    Window = CreateWindowExW(0, L"BroadcastDeviceChangeTest", L"", WS_OVERLAPPEDWINDOW,
                             0, 0, 100, 100, NULL, NULL, GetModuleHandleW(NULL), NULL);
    SetEvent(Ready);
    if (!Window)
        return 1;
    while (GetMessageW(&Msg, NULL, 0, 0) > 0)
    {
        TranslateMessage(&Msg);
        DispatchMessageW(&Msg);
    }
    DestroyWindow(Window);
    return 0;
}

static void
Broadcast(DWORD Flags, DWORD Recipients, WPARAM Event, BOOL Expected, PCSTR What)
{
    DEV_BROADCAST_VOLUME Volume;
    DWORD To = Recipients;
    LONG Before = Count;
    LONG Ret;

    ZeroMemory(&Volume, sizeof(Volume));
    Volume.dbcv_size = sizeof(Volume);
    Volume.dbcv_devicetype = DBT_DEVTYP_VOLUME;
    Volume.dbcv_unitmask = TEST_UNITMASK;
    Volume.dbcv_flags = DBTF_MEDIA;
    ResetEvent(Received);

    Ret = BroadcastSystemMessageW(Flags, &To, WM_DEVICECHANGE, Event, (LPARAM)&Volume);
    if (!Expected)
    {
        ok(WaitForSingleObject(Received, 1000) == WAIT_TIMEOUT, "%s: delivered\n", What);
        return;
    }
    ok(Ret > 0, "%s: BroadcastSystemMessageW returned %ld (error %lu)\n", What, Ret, GetLastError());
    ok(WaitForSingleObject(Received, 5000) == WAIT_OBJECT_0, "%s: not delivered\n", What);
    ok(Count == Before + 1, "%s: delivered %ld times\n", What, Count - Before);
    ok(LastEvent == Event, "%s: event 0x%Ix\n", What, LastEvent);
    ok(LastVolume.dbcv_size == sizeof(Volume), "%s: size %lu\n", What, LastVolume.dbcv_size);
    ok(LastVolume.dbcv_flags == DBTF_MEDIA, "%s: flags 0x%x\n", What, LastVolume.dbcv_flags);
}

START_TEST(BroadcastDeviceChange)
{
    WNDCLASSW Class = {0};
    HANDLE Thread;
    DWORD ThreadId;

    Class.lpfnWndProc = WndProc;
    Class.hInstance = GetModuleHandleW(NULL);
    Class.lpszClassName = L"BroadcastDeviceChangeTest";
    ok(RegisterClassW(&Class) != 0, "RegisterClassW failed (%lu)\n", GetLastError());

    Ready = CreateEventW(NULL, FALSE, FALSE, NULL);
    Received = CreateEventW(NULL, TRUE, FALSE, NULL);
    Thread = CreateThread(NULL, 0, WindowThread, NULL, 0, &ThreadId);
    ok(Thread != NULL, "CreateThread failed (%lu)\n", GetLastError());
    if (!Thread)
        return;
    WaitForSingleObject(Ready, 10000);
    ok(Window != NULL, "CreateWindowExW failed\n");
    if (Window)
    {
        Broadcast(BSF_FORCEIFHUNG | BSF_NOHANG, BSM_APPLICATIONS, DBT_DEVICEARRIVAL, TRUE, "sent, applications");
        Broadcast(BSF_FORCEIFHUNG | BSF_NOHANG, BSM_ALLDESKTOPS | BSM_APPLICATIONS, DBT_DEVICEREMOVECOMPLETE, TRUE,
                  "sent, all desktops");
        Broadcast(0, BSM_APPLICATIONS, DBT_DEVICEARRIVAL, TRUE, "no flags");
        Broadcast(BSF_SENDNOTIFYMESSAGE, BSM_APPLICATIONS, DBT_DEVICEREMOVECOMPLETE, TRUE, "send-notify");
        Broadcast(BSF_POSTMESSAGE, BSM_APPLICATIONS, DBT_DEVICEARRIVAL, FALSE, "posted");
    }

    PostThreadMessageW(ThreadId, WM_QUIT, 0, 0);
    WaitForSingleObject(Thread, 10000);
    CloseHandle(Thread);
    CloseHandle(Ready);
    CloseHandle(Received);
    UnregisterClassW(Class.lpszClassName, Class.hInstance);
}
