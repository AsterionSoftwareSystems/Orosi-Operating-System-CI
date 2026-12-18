/*
 * PROJECT:     ReactOS Services
 * LICENSE:     GPL-2.0+ (https://spdx.org/licenses/GPL-2.0+)
 * FILE:        base/applications/sc/print.c
 * PURPOSE:     print service info
 * COPYRIGHT:   Copyright 2005 - 2006 Ged Murphy <gedmurphy@gmail.com>
 *              Copyright 2016 Eric Kohl <eric.kohl@reactos.org>
 */

#include "sc.h"

/* Win11 sc layout: a blank line before each service, a trailing space after a lone service's name */
VOID
PrintService(LPCTSTR lpServiceName,
             LPCTSTR lpDisplayName,
             LPSERVICE_STATUS_PROCESS pStatus,
             BOOL bExtended)
{
    if (lpDisplayName)
        _tprintf(_T("\nSERVICE_NAME: %s\nDISPLAY_NAME: %s\n"), lpServiceName, lpDisplayName);
    else
        _tprintf(_T("\nSERVICE_NAME: %s \n"), lpServiceName);

    // Re-use PrintServiceStatus(), as SERVICE_STATUS_PROCESS is in fact an extension of SERVICE_STATUS.
    PrintServiceStatus((LPSERVICE_STATUS)pStatus);

    if (bExtended)
    {
        _tprintf(_T("        PID                : %lu\n"), pStatus->dwProcessId);
        _tprintf(_T("        FLAGS              : %s\n"),
                 (pStatus->dwServiceFlags & SERVICE_RUNS_IN_SYSTEM_PROCESS) ? _T("RUNS_IN_SYSTEM_PROCESS") : _T(""));
    }
}


static LPCTSTR
ServiceTypeName(DWORD dwType)
{
    switch (dwType)
    {
        case SERVICE_KERNEL_DRIVER:                 return _T("KERNEL_DRIVER");
        case SERVICE_FILE_SYSTEM_DRIVER:            return _T("FILE_SYSTEM_DRIVER");
        case SERVICE_WIN32_OWN_PROCESS:             return _T("WIN32_OWN_PROCESS");
        case SERVICE_WIN32_SHARE_PROCESS:           return _T("WIN32_SHARE_PROCESS");
        case SERVICE_WIN32:                         return _T("WIN32");
        case SERVICE_WIN32_OWN_PROCESS | SERVICE_INTERACTIVE_PROCESS:   return _T("WIN32_OWN_PROCESS  (interactive)");
        case SERVICE_WIN32_SHARE_PROCESS | SERVICE_INTERACTIVE_PROCESS: return _T("WIN32_SHARE_PROCESS  (interactive)");
        case 0x50:                                  return _T("USER_OWN_PROCESS");
        case 0x60:                                  return _T("USER_SHARE_PROCESS");
        case 0xd0:                                  return _T("USER_OWN_PROCESS INSTANCE");
        case 0xe0:                                  return _T("USER_SHARE_PROCESS INSTANCE");
        default:                                    return _T(" ERROR");
    }
}


static LPCTSTR
ServiceStateName(DWORD dwState)
{
    switch (dwState)
    {
        case SERVICE_STOPPED:          return _T("STOPPED");
        case SERVICE_START_PENDING:    return _T("START_PENDING");
        case SERVICE_STOP_PENDING:     return _T("STOP_PENDING");
        case SERVICE_RUNNING:          return _T("RUNNING");
        case SERVICE_CONTINUE_PENDING: return _T("CONTINUE_PENDING");
        case SERVICE_PAUSE_PENDING:    return _T("PAUSE_PENDING");
        case SERVICE_PAUSED:           return _T("PAUSED");
        default:                       return _T("");
    }
}


VOID
PrintServiceStatus(
    LPSERVICE_STATUS pStatus)
{
    _tprintf(_T("        TYPE               : %x  %s  \n"),
             (unsigned int)pStatus->dwServiceType, ServiceTypeName(pStatus->dwServiceType));
    _tprintf(_T("        STATE              : %x  %s \n"),
             (unsigned int)pStatus->dwCurrentState, ServiceStateName(pStatus->dwCurrentState));

    /* Win11 shows the accepted controls only for a service that is not stopped */
    if (pStatus->dwCurrentState != SERVICE_STOPPED)
    {
        _tprintf(_T("                                (%s, %s, %s)\n"),
                 (pStatus->dwControlsAccepted & SERVICE_ACCEPT_STOP) ? _T("STOPPABLE") : _T("NOT_STOPPABLE"),
                 (pStatus->dwControlsAccepted & SERVICE_ACCEPT_PAUSE_CONTINUE) ? _T("PAUSABLE") : _T("NOT_PAUSABLE"),
                 (pStatus->dwControlsAccepted & SERVICE_ACCEPT_PRESHUTDOWN) ? _T("ACCEPTS_PRESHUTDOWN") :
                 (pStatus->dwControlsAccepted & SERVICE_ACCEPT_SHUTDOWN) ? _T("ACCEPTS_SHUTDOWN") : _T("IGNORES_SHUTDOWN"));
    }

    _tprintf(_T("        WIN32_EXIT_CODE    : %u  (0x%x)\n"),
             (unsigned int)pStatus->dwWin32ExitCode, (unsigned int)pStatus->dwWin32ExitCode);
    _tprintf(_T("        SERVICE_EXIT_CODE  : %u  (0x%x)\n"),
             (unsigned int)pStatus->dwServiceSpecificExitCode, (unsigned int)pStatus->dwServiceSpecificExitCode);
    _tprintf(_T("        CHECKPOINT         : 0x%x\n"), (unsigned int)pStatus->dwCheckPoint);
    _tprintf(_T("        WAIT_HINT          : 0x%x\n"), (unsigned int)pStatus->dwWaitHint);
}
