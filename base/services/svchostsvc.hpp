/*
 * PROJECT:     LiberNT svchost-hosted service skeleton
 * LICENSE:     GPL-2.0+ (https://spdx.org/licenses/GPL-2.0+)
 * PURPOSE:     Control handler, status reporting and stop wait shared by the SENS and EventSystem DLLs
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */
#pragma once

#include <windows.h>

class SvchostService
{
public:
    constexpr SvchostService() {}

    /* Runs the service until the SCM asks it to stop. OnStart returns an error code; 0 means running. */
    VOID Run(PCWSTR Name, DWORD (*OnStart)(VOID *), VOID (*OnStop)(VOID *), VOID *Context)
    {
        m_OnStop = OnStop;
        m_Context = Context;

        m_Status = RegisterServiceCtrlHandlerExW(Name, CtrlHandler, this);
        if (m_Status == NULL)
            return;

        m_Stop = CreateEventW(NULL, TRUE, FALSE, NULL);
        if (m_Stop == NULL)
        {
            Report(SERVICE_STOPPED, GetLastError(), 0);
            return;
        }

        Report(SERVICE_START_PENDING, NO_ERROR, 0);
        DWORD Err = OnStart ? OnStart(Context) : NO_ERROR;
        if (Err != NO_ERROR)
        {
            CloseHandle(m_Stop);
            Report(SERVICE_STOPPED, Err, 0);
            return;
        }

        Report(SERVICE_RUNNING, NO_ERROR, SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN);
        WaitForSingleObject(m_Stop, INFINITE);

        Report(SERVICE_STOP_PENDING, NO_ERROR, 0);
        if (m_OnStop)
            m_OnStop(m_Context);
        CloseHandle(m_Stop);
        Report(SERVICE_STOPPED, NO_ERROR, 0);
    }

private:
    static DWORD WINAPI CtrlHandler(DWORD Control, DWORD, LPVOID, LPVOID Context)
    {
        SvchostService *Self = static_cast<SvchostService *>(Context);

        switch (Control)
        {
            case SERVICE_CONTROL_STOP:
            case SERVICE_CONTROL_SHUTDOWN:
                SetEvent(Self->m_Stop);
                return NO_ERROR;
            case SERVICE_CONTROL_INTERROGATE:
                return NO_ERROR;
        }
        return ERROR_CALL_NOT_IMPLEMENTED;
    }

    VOID Report(DWORD State, DWORD Win32Exit, DWORD Accepted)
    {
        SERVICE_STATUS Status = {};

        Status.dwServiceType = SERVICE_WIN32_SHARE_PROCESS;
        Status.dwCurrentState = State;
        Status.dwControlsAccepted = Accepted;
        Status.dwWin32ExitCode = Win32Exit;
        if (State == SERVICE_START_PENDING || State == SERVICE_STOP_PENDING)
        {
            Status.dwCheckPoint = ++m_Checkpoint;
            Status.dwWaitHint = 10000;
        }
        SetServiceStatus(m_Status, &Status);
    }

    SERVICE_STATUS_HANDLE m_Status = NULL;
    HANDLE m_Stop = NULL;
    DWORD m_Checkpoint = 0;
    VOID (*m_OnStop)(VOID *) = NULL;
    VOID *m_Context = NULL;
};
