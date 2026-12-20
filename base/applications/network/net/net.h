/*
 * COPYRIGHT:       See COPYING in the top level directory
 * PROJECT:         ReactOS net command
 * PROGRAMMERS:     Magnus Olsen (greatlord@reactos.org)
 */

#pragma once

#include <stdio.h>
#include <stdlib.h>
#include <limits.h>
#include <stdarg.h>

#define WIN32_NO_STATUS
#include <windef.h>
#include <winbase.h>
#include <winnls.h>
#include <wincon.h>
#include <winsvc.h>
#include <winnetwk.h>
#include <lm.h>
#include <ndk/rtlfuncs.h>

#include <strsafe.h>

#include <conutils.h>

#include <net_msg.h>

extern HMODULE hModuleNetMsg;

VOID
PrintPaddedResourceString(
    UINT uID,
    DWORD nPaddedLength);

VOID
PrintPadding(
    WCHAR chr,
    DWORD nPaddedLength);

VOID
PrintMessageString(
    DWORD dwMessage);

VOID
PrintMessageStringV(
    DWORD dwMessage,
    ...);

VOID
PrintPaddedMessageString(
    DWORD dwMessage,
    DWORD nPaddedLength);

VOID
PrintErrorMessage(
    DWORD dwError);

VOID
PrintHelpMsgHint(
    DWORD dwMessage);

VOID
PrintCommandSyntax(
    DWORD dwSyntaxMessage);

INT
PrintUnknownOption(
    PCWSTR pszOption,
    DWORD dwSyntaxMessage);

VOID
PrintNetErrorV(
    DWORD dwMessage,
    ...);

SC_HANDLE
OpenServiceByAnyName(
    SC_HANDLE hManager,
    LPCWSTR lpName,
    DWORD dwDesiredAccess);

VOID
NetSvcDisplayName(SC_HANDLE hService, PCWSTR pszFallback, PWSTR pszOut, DWORD cchOut);

INT
NetSvcError(DWORD dwError, PCWSTR pszDisplay);

BOOL
NetSvcWaitState(SC_HANDLE hService, DWORD dwWanted, DWORD dwMsg, PCWSTR pszDisplay, PDWORD pdwError);

VOID
PrintNetMessage(
    DWORD dwMessage);

VOID
ReadFromConsole(
    LPWSTR lpInput,
    DWORD dwLength,
    BOOL bEcho);

VOID help(VOID);
INT unimplemented(INT argc, WCHAR **argv);

INT cmdAccounts(INT argc, WCHAR **argv);
INT cmdComputer(INT argc, WCHAR **argv);
INT cmdConfig(INT argc, WCHAR **argv);
INT cmdContinue(INT argc, WCHAR **argv);
INT cmdGroup(INT argc, WCHAR **argv);
INT cmdHelp(INT argc, WCHAR **argv);
INT cmdHelpMsg(INT argc, WCHAR **argv);
INT cmdLocalGroup(INT argc, WCHAR **argv);
INT cmdPause(INT argc, WCHAR **argv);
INT cmdSession(INT argc, WCHAR **argv);
INT cmdFile(INT argc, WCHAR **argv);
INT cmdShare(INT argc, WCHAR **argv);
INT cmdStart(INT argc, WCHAR **argv);
INT cmdStatistics(INT argc, WCHAR **argv);
INT cmdStop(INT argc, WCHAR **argv);
INT cmdTime(INT argc, WCHAR **argv);
INT cmdSyntax(INT argc, WCHAR **argv);
INT cmdUse(INT argc, WCHAR **argv);
INT cmdUser(INT argc, WCHAR **argv);
