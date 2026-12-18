/*
 * COPYRIGHT:       See COPYING in the top level directory
 * PROJECT:         ReactOS net command
 * FILE:            base/applications/network/net/main.c
 * PURPOSE:
 *
 * PROGRAMMERS:     Magnus Olsen (greatlord@reactos.org)
 */

#include "net.h"

#define MAX_BUFFER_SIZE 4096

typedef struct _COMMAND
{
    WCHAR *name;
    INT (*func)(INT, WCHAR**);
//    VOID (*help)(INT, WCHAR**);
} COMMAND, *PCOMMAND;

COMMAND cmds[] =
{
    {L"accounts",   cmdAccounts},
    {L"computer",   cmdComputer},
    {L"config",     cmdConfig},
    {L"continue",   cmdContinue},
    {L"file",       cmdFile},
    {L"group",      cmdGroup},
    {L"help",       cmdHelp},
    {L"helpmsg",    cmdHelpMsg},
    {L"localgroup", cmdLocalGroup},
    {L"pause",      cmdPause},
    {L"session",    cmdSession},
    {L"share",      cmdShare},
    {L"start",      cmdStart},
    {L"statistics", cmdStatistics},
    {L"stop",       cmdStop},
    {L"syntax",     cmdSyntax},
    {L"time",       cmdTime},
    {L"use",        cmdUse},
    {L"user",       cmdUser},
    {L"view",       unimplemented},
    {NULL,          NULL}
};

HMODULE hModuleNetMsg = NULL;


VOID
PrintPaddedResourceString(
    UINT uID,
    DWORD nPaddedLength)
{
    DWORD dwLength;

    dwLength = (DWORD)ConResPuts(StdOut, uID);
    if (dwLength < nPaddedLength)
        PrintPadding(L' ', nPaddedLength - dwLength);
}


VOID
PrintPadding(
    WCHAR chr,
    DWORD nPaddedLength)
{
    DWORD i;
    WCHAR szMsgBuffer[MAX_BUFFER_SIZE];

    for (i = 0; i < nPaddedLength; i++)
         szMsgBuffer[i] = chr;
    szMsgBuffer[nPaddedLength] = UNICODE_NULL;

    ConPuts(StdOut, szMsgBuffer);
}


VOID
PrintMessageStringV(
    DWORD dwMessage,
    ...)
{
    va_list args;

    va_start(args, dwMessage);
    ConMsgPrintfV(StdOut,
                  FORMAT_MESSAGE_FROM_HMODULE,
                  hModuleNetMsg,
                  dwMessage,
                  LANG_USER_DEFAULT,
                  &args);
    va_end(args);
}

VOID
PrintMessageString(
    DWORD dwMessage)
{
    ConMsgPuts(StdOut,
               FORMAT_MESSAGE_FROM_HMODULE,
               hModuleNetMsg,
               dwMessage,
               LANG_USER_DEFAULT);
}


VOID
PrintPaddedMessageString(
    DWORD dwMessage,
    DWORD nPaddedLength)
{
    DWORD dwLength;

    dwLength = (DWORD)ConMsgPuts(StdOut,
                                 FORMAT_MESSAGE_FROM_HMODULE,
                                 hModuleNetMsg,
                                 dwMessage,
                                 LANG_USER_DEFAULT);

    if (dwLength < nPaddedLength)
        PrintPadding(L' ', nPaddedLength - dwLength);
}


/* The line Windows ends a net error with: "More help is available by typing NET HELPMSG n." */
VOID
PrintHelpMsgHint(
    DWORD dwMessage)
{
    WCHAR szNumber[16];

    _swprintf(szNumber, L"%lu", dwMessage);
    ConMsgPrintf(StdErr, FORMAT_MESSAGE_FROM_HMODULE, hModuleNetMsg, 3514, LANG_USER_DEFAULT, szNumber);
    ConPuts(StdErr, L"\n");
}

/* "The syntax of this command is:" and the command's syntax message, on stderr */
VOID
PrintSyntaxToStdErr(
    DWORD dwSyntaxMessage)
{
    ConMsgPuts(StdErr, FORMAT_MESSAGE_FROM_HMODULE, hModuleNetMsg, 4381, LANG_USER_DEFAULT);
    ConPuts(StdErr, L"\n");
    ConMsgPuts(StdErr, FORMAT_MESSAGE_FROM_HMODULE, GetModuleHandleW(NULL), dwSyntaxMessage, LANG_USER_DEFAULT);
    ConPuts(StdErr, L"\n");
}

/* An option a command does not know: 3506 with the option in capitals, the syntax and the hint; exit code 1 */
INT
PrintUnknownOption(
    PCWSTR pszOption,
    DWORD dwSyntaxMessage)
{
    WCHAR szUpper[64];

    StringCchCopyW(szUpper, ARRAYSIZE(szUpper), pszOption);
    _wcsupr(szUpper);
    ConMsgPrintf(StdErr, FORMAT_MESSAGE_FROM_HMODULE, hModuleNetMsg, 3506, LANG_USER_DEFAULT, szUpper);
    ConPuts(StdErr, L"\n");
    PrintSyntaxToStdErr(dwSyntaxMessage);
    PrintHelpMsgHint(3506);
    return 1;
}

/* A net message with its inserts, then its hint, on stderr */
VOID
PrintNetErrorV(
    DWORD dwMessage,
    ...)
{
    va_list args;

    va_start(args, dwMessage);
    ConMsgPrintfV(StdErr, FORMAT_MESSAGE_FROM_HMODULE, hModuleNetMsg, dwMessage, LANG_USER_DEFAULT, &args);
    va_end(args);
    ConPuts(StdErr, L"\n");
    PrintHelpMsgHint(dwMessage);
}

/*
 * As Windows 11 net.exe reports an outcome: success is 3500 on stdout; a net error is its text and the
 * HELPMSG hint on stderr; any other error is "System error N has occurred." and the system text on stderr,
 * with no hint.
 */
VOID
PrintErrorMessage(
    DWORD dwError)
{
    WCHAR szNumber[16];

    if (dwError == ERROR_SUCCESS)
    {
        ConMsgPuts(StdOut, FORMAT_MESSAGE_FROM_HMODULE, hModuleNetMsg, 3500, LANG_USER_DEFAULT);
        ConPuts(StdOut, L"\n");
        return;
    }

    if (dwError >= MIN_LANMAN_MESSAGE_ID && dwError <= MAX_LANMAN_MESSAGE_ID)
    {
        ConMsgPuts(StdErr, FORMAT_MESSAGE_FROM_HMODULE, hModuleNetMsg, dwError, LANG_USER_DEFAULT);
        ConPuts(StdErr, L"\n");
        PrintHelpMsgHint(dwError);
        return;
    }

    _swprintf(szNumber, L"%lu", dwError);
    ConMsgPrintf(StdErr, FORMAT_MESSAGE_FROM_HMODULE, hModuleNetMsg, 3502, LANG_USER_DEFAULT, szNumber);
    ConPuts(StdErr, L"\n");
    ConMsgPuts(StdErr, FORMAT_MESSAGE_FROM_SYSTEM, NULL, dwError, LANG_USER_DEFAULT);
    ConPuts(StdErr, L"\n");
}


VOID
PrintNetMessage(
    DWORD dwMessage)
{
    PWSTR pBuffer;

    FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER |
                   FORMAT_MESSAGE_FROM_HMODULE |
                   FORMAT_MESSAGE_IGNORE_INSERTS,
                   GetModuleHandleW(NULL),
                   dwMessage,
                   LANG_USER_DEFAULT,
                   (LPWSTR)&pBuffer,
                   0,
                   NULL);
    if (pBuffer)
    {
        ConPuts(StdOut, pBuffer);
        ConPuts(StdOut, L"\n");
        LocalFree(pBuffer);
        pBuffer = NULL;
    }
}


VOID
ReadFromConsole(
    LPWSTR lpInput,
    DWORD dwLength,
    BOOL bEcho)
{
    DWORD dwOldMode;
    DWORD dwRead = 0;
    HANDLE hFile;
    LPWSTR p;
    PCHAR pBuf;

    pBuf = HeapAlloc(GetProcessHeap(), 0, dwLength - 1);
    ZeroMemory(lpInput, dwLength * sizeof(WCHAR));
    hFile = GetStdHandle(STD_INPUT_HANDLE);
    GetConsoleMode(hFile, &dwOldMode);

    SetConsoleMode(hFile, ENABLE_LINE_INPUT | (bEcho ? ENABLE_ECHO_INPUT : 0));

    ReadFile(hFile, (PVOID)pBuf, dwLength - 1, &dwRead, NULL);

    MultiByteToWideChar(CP_OEMCP, 0, pBuf, dwRead, lpInput, dwLength - 1);
    HeapFree(GetProcessHeap(), 0, pBuf);

    for (p = lpInput; *p; p++)
    {
        if (*p == L'\x0d')
        {
            *p = L'\0';
            break;
        }
    }

    SetConsoleMode(hFile, dwOldMode);
}


int wmain(int argc, WCHAR **argv)
{
    WCHAR szDllBuffer[MAX_PATH];
    PCOMMAND cmdptr;
    int nResult = 0;
    BOOL bRun = FALSE;

    /* Initialize the Console Standard Streams */
    ConInitStdStreams();

    /* Load netmsg.dll */
    GetSystemDirectoryW(szDllBuffer, ARRAYSIZE(szDllBuffer));
    wcscat(szDllBuffer, L"\\netmsg.dll");

    hModuleNetMsg = LoadLibrary(szDllBuffer);
    if (hModuleNetMsg == NULL)
    {
        ConPrintf(StdErr, L"Failed to load netmsg.dll\n");
        return 1;
    }

    if (argc < 2)
    {
        nResult = 1;
        goto done;
    }

    /* Scan the command table */
    for (cmdptr = cmds; cmdptr->name; cmdptr++)
    {
        if (_wcsicmp(argv[1], cmdptr->name) == 0)
        {
            nResult = cmdptr->func(argc, argv);
            bRun = TRUE;
            break;
        }
    }

done:
    if (bRun == FALSE)
    {
        PrintMessageString(4381);
        ConPuts(StdOut, L"\n");
        PrintNetMessage(MSG_NET_SYNTAX);
    }

    if (hModuleNetMsg != NULL)
        FreeLibrary(hModuleNetMsg);

    return nResult;
}

/*
 * Open a service by its key name, falling back to its display name
 * ("net start server" names the display name of LanmanServer).
 * On failure returns NULL; the error is that of the display-name attempt when the name
 * resolved, otherwise that of the key-name attempt.
 */
SC_HANDLE
OpenServiceByAnyName(
    SC_HANDLE hManager,
    LPCWSTR lpName,
    DWORD dwDesiredAccess)
{
    WCHAR szKeyName[256];
    DWORD cchKeyName = ARRAYSIZE(szKeyName);
    SC_HANDLE hService;
    DWORD dwError;

    hService = OpenServiceW(hManager, lpName, dwDesiredAccess);
    if (hService != NULL)
        return hService;

    dwError = GetLastError();
    if (dwError == ERROR_SERVICE_DOES_NOT_EXIST &&
        GetServiceKeyNameW(hManager, lpName, szKeyName, &cchKeyName))
    {
        /* The name resolved: report the error of the second attempt (e.g. access denied). */
        hService = OpenServiceW(hManager, szKeyName, dwDesiredAccess);
        if (hService != NULL)
            return hService;

        return NULL;
    }

    SetLastError(dwError);
    return NULL;
}

INT unimplemented(INT argc, WCHAR **argv)
{
    ConPuts(StdOut, L"This command is not implemented yet\n");
    return 1;
}
