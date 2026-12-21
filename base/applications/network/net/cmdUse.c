/*
 * PROJECT:     net command
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     net use: list, show, add and delete network connections
 *
 * Follows Windows 11 net.exe: the table and the "no entries" notice come from the workstation service
 * (NetUseEnum), every failure is exit code 2 and a syntax error is exit code 1.
 */

#include "net.h"

#define USE_ERROR_EXIT  2
#define USE_SYNTAX_EXIT 1

typedef struct _USE_ARGS
{
    BOOL Delete;
    BOOL Home;
    BOOL HavePersistent;
    PCWSTR User;
    PCWSTR Positional[3];
    INT PositionalCount;
} USE_ARGS;

static
BOOL
IsDriveName(PCWSTR psz)
{
    return psz[0] != L'\0' && psz[0] < 0x80 && iswalpha(psz[0]) && psz[1] == L':' && psz[2] == L'\0';
}

static
BOOL
IsUncName(PCWSTR psz)
{
    return psz[0] == L'\\' && psz[1] == L'\\' && psz[2] != L'\0';
}

static
VOID
PrintStatusName(DWORD dwStatus)
{
    DWORD dwMsg;

    switch (dwStatus)
    {
        case 0:  dwMsg = 4715; break;   /* OK */
        case 1:  dwMsg = 4717; break;   /* Paused */
        case 2:  dwMsg = 4718; break;   /* Disconnected */
        case 5:  dwMsg = 4721; break;   /* Reconnecting */
        default: dwMsg = 4719; break;   /* Error */
    }
    PrintPaddedMessageString(dwMsg, 13);
}

/* The connections the workstation service knows; *ppInfo is NULL when there are none. */
static
DWORD
EnumerateUses(
    USE_INFO_1 **ppInfo,
    PDWORD pdwCount)
{
    DWORD dwTotal = 0, dwResume = 0, dwError;

    *ppInfo = NULL;
    *pdwCount = 0;
    dwError = NetUseEnum(NULL, 1, (LPBYTE *)ppInfo, MAX_PREFERRED_LENGTH, pdwCount, &dwTotal, &dwResume);
    if (dwError == NERR_Success || dwError == ERROR_MORE_DATA)
        return NERR_Success;
    *ppInfo = NULL;
    return dwError;
}

static
INT
ListUses(VOID)
{
    USE_INFO_1 *pInfo;
    DWORD dwCount, dwError, i;

    dwError = EnumerateUses(&pInfo, &dwCount);
    if (dwError != NERR_Success)
    {
        PrintErrorMessage(dwError);
        return USE_ERROR_EXIT;
    }

    PrintMessageString(3676);       /* New connections will be remembered. */
    ConPuts(StdOut, L"\n");

    if (dwCount == 0)
    {
        PrintMessageString(3683);   /* There are no entries in the list. */
        ConPuts(StdOut, L"\n");
        if (pInfo)
            NetApiBufferFree(pInfo);
        return 0;
    }

    PrintMessageString(4714);       /* Status       Local     Remote                    Network */
    ConPuts(StdOut, L"\n");
    PrintPadding(L'-', 79);
    ConPuts(StdOut, L"\n");

    for (i = 0; i < dwCount; i++)
    {
        PrintStatusName(pInfo[i].ui1_status);
        ConPrintf(StdOut, L"%-10s%-26s", pInfo[i].ui1_local ? pInfo[i].ui1_local : L"",
                  pInfo[i].ui1_remote ? pInfo[i].ui1_remote : L"");
        ConPuts(StdOut, L"Microsoft Windows Network\n");
    }
    NetApiBufferFree(pInfo);

    PrintErrorMessage(ERROR_SUCCESS);
    return 0;
}

static
INT
ShowUse(PCWSTR pszName)
{
    USE_INFO_1 *pInfo = NULL;
    DWORD dwError;

    dwError = NetUseGetInfo(NULL, (LPWSTR)pszName, 1, (LPBYTE *)&pInfo);
    if (dwError != NERR_Success)
    {
        PrintErrorMessage(dwError);
        return USE_ERROR_EXIT;
    }

    PrintPaddedMessageString(4723, 18);     /* Local name */
    ConPrintf(StdOut, L"%s\n", pInfo->ui1_local ? pInfo->ui1_local : L"");
    PrintPaddedMessageString(4724, 18);     /* Remote name */
    ConPrintf(StdOut, L"%s\n", pInfo->ui1_remote ? pInfo->ui1_remote : L"");
    PrintPaddedMessageString(4725, 18);     /* Resource type */
    PrintMessageString(4710);               /* Disk */
    PrintPaddedMessageString(4722, 18);     /* Status */
    PrintStatusName(pInfo->ui1_status);
    ConPuts(StdOut, L"\n");
    PrintPaddedMessageString(4726, 18);     /* # Opens */
    ConPrintf(StdOut, L"%lu\n", pInfo->ui1_usecount);
    PrintPaddedMessageString(4727, 18);     /* # Connections */
    ConPrintf(StdOut, L"%lu\n", pInfo->ui1_refcount);
    NetApiBufferFree(pInfo);

    PrintErrorMessage(ERROR_SUCCESS);
    return 0;
}

static
INT
DeleteUse(PCWSTR pszName)
{
    DWORD dwError = NetUseDel(NULL, (LPWSTR)pszName, USE_LOTS_OF_FORCE);

    if (dwError != NERR_Success)
    {
        PrintErrorMessage(dwError);
        return USE_ERROR_EXIT;
    }

    PrintErrorMessage(ERROR_SUCCESS);
    return 0;
}

static
INT
DeleteAllUses(VOID)
{
    USE_INFO_1 *pInfo;
    DWORD dwCount, dwError, i;
    INT nResult = 0;

    dwError = EnumerateUses(&pInfo, &dwCount);
    if (dwError != NERR_Success)
    {
        PrintErrorMessage(dwError);
        return USE_ERROR_EXIT;
    }

    if (dwCount == 0)
    {
        PrintMessageString(3683);   /* There are no entries in the list. */
        ConPuts(StdOut, L"\n");
        if (pInfo)
            NetApiBufferFree(pInfo);
        return 0;
    }

    for (i = 0; i < dwCount; i++)
    {
        /* Deviceless connections have no local name; the workstation service keys them by the remote one */
        PCWSTR pszName = (pInfo[i].ui1_local && pInfo[i].ui1_local[0]) ? pInfo[i].ui1_local : pInfo[i].ui1_remote;
        dwError = NetUseDel(NULL, (LPWSTR)pszName, USE_LOTS_OF_FORCE);
        if (dwError != NERR_Success)
        {
            PrintErrorMessage(dwError);
            nResult = USE_ERROR_EXIT;
        }
    }
    NetApiBufferFree(pInfo);

    if (nResult == 0)
        PrintErrorMessage(ERROR_SUCCESS);
    return nResult;
}

/* Read a password without echo, the way "net use ... *" prompts on Windows 11. */
static
BOOL
PromptForPassword(PCWSTR pszRemote, PWSTR pszBuffer, DWORD cchBuffer)
{
    HANDLE hIn = GetStdHandle(STD_INPUT_HANDLE);
    DWORD dwMode = 0;

    if (!GetConsoleMode(hIn, &dwMode))
        return FALSE;           /* no console to prompt on; the caller falls back to an empty password */
    ConPrintf(StdOut, L"Type the password for %s:", pszRemote);
    SetConsoleMode(hIn, dwMode & ~ENABLE_ECHO_INPUT);
    {
        DWORD dwRead = 0;
        BOOL bOk = ReadConsoleW(hIn, pszBuffer, cchBuffer - 1, &dwRead, NULL);
        SetConsoleMode(hIn, dwMode);
        ConPuts(StdOut, L"\n");
        if (!bOk || dwRead == 0)
            return FALSE;
        while (dwRead && (pszBuffer[dwRead - 1] == L'\r' || pszBuffer[dwRead - 1] == L'\n'))
            pszBuffer[--dwRead] = L'\0';
        return TRUE;
    }
}

static
INT
AddUse(
    PCWSTR pszLocal,
    PCWSTR pszRemote,
    PCWSTR pszPassword,
    PCWSTR pszUser,
    BOOL bPersist)
{
    NETRESOURCEW Net = { 0 };
    WCHAR szAccess[MAX_PATH];
    WCHAR szPrompted[MAX_PATH];
    DWORD dwSize = ARRAYSIZE(szAccess), dwFlags = 0, dwError;

    Net.dwType = RESOURCETYPE_DISK;
    Net.lpLocalName = (pszLocal && pszLocal[0] != L'*') ? (LPWSTR)pszLocal : NULL;
    Net.lpRemoteName = (LPWSTR)pszRemote;
    Net.lpComment = L"";

    if (pszPassword && pszPassword[0] == L'*' && pszPassword[1] == L'\0')
    {
        if (!PromptForPassword(pszRemote, szPrompted, ARRAYSIZE(szPrompted)))
            szPrompted[0] = L'\0';
        pszPassword = szPrompted;
    }

    dwError = WNetUseConnectionW(NULL, &Net, (LPWSTR)pszPassword, (LPWSTR)pszUser,
                                 CONNECT_REDIRECT | (bPersist ? CONNECT_UPDATE_PROFILE : 0),
                                 szAccess, &dwSize, &dwFlags);
    if (dwError != NO_ERROR)
    {
        PrintErrorMessage(dwError);
        return USE_ERROR_EXIT;
    }

    if (pszLocal && pszLocal[0] == L'*' && dwFlags == CONNECT_LOCALDRIVE)
        PrintMessageStringV(3919, pszRemote, szAccess);     /* Drive Z: is now connected to \\server\share. */
    else
        PrintErrorMessage(ERROR_SUCCESS);
    return 0;
}

/* Split the command line: options are matched by name, whatever the case, and may come anywhere. */
static
INT
ParseUseArgs(
    INT argc,
    WCHAR **argv,
    USE_ARGS *pArgs,
    PBOOL pbPersist)
{
    INT i;

    ZeroMemory(pArgs, sizeof(*pArgs));
    *pbPersist = FALSE;

    for (i = 2; i < argc; i++)
    {
        PCWSTR psz = argv[i];

        if (psz[0] != L'/')
        {
            if (pArgs->PositionalCount >= ARRAYSIZE(pArgs->Positional))
                return PrintUnknownOption(psz, MSG_USE_SYNTAX);
            pArgs->Positional[pArgs->PositionalCount++] = psz;
        }
        else if (_wcsicmp(psz, L"/DELETE") == 0 || _wcsicmp(psz, L"/D") == 0)
        {
            pArgs->Delete = TRUE;
        }
        else if (_wcsicmp(psz, L"/HOME") == 0)
        {
            pArgs->Home = TRUE;
        }
        else if (_wcsnicmp(psz, L"/PERSISTENT:", 12) == 0)
        {
            pArgs->HavePersistent = TRUE;
            if (_wcsicmp(psz + 12, L"YES") == 0)
            {
                *pbPersist = TRUE;
            }
            else if (_wcsicmp(psz + 12, L"NO") != 0)
            {
                PrintNetErrorV(3952, L"/PERSISTENT");
                return USE_ERROR_EXIT;
            }
        }
        else if (_wcsnicmp(psz, L"/USER:", 6) == 0)
        {
            /* Kept and handed to the provider as the connection's user name */
            pArgs->User = psz + 6;
        }
        else if (_wcsicmp(psz, L"/Y") == 0 || _wcsicmp(psz, L"/N") == 0 || _wcsicmp(psz, L"/GLOBAL") == 0 ||
                 _wcsicmp(psz, L"/SMARTCARD") == 0 || _wcsicmp(psz, L"/SAVECRED") == 0 ||
                 _wcsicmp(psz, L"/REQUIREINTEGRITY") == 0 || _wcsicmp(psz, L"/REQUIREPRIVACY") == 0 ||
                 _wcsicmp(psz, L"/WRITETHROUGH") == 0 || _wcsicmp(psz, L"/BLOCKNTLM") == 0 ||
                 _wcsicmp(psz, L"/SKIPCERTCHECK") == 0 ||
                 _wcsnicmp(psz, L"/TCPPORT:", 9) == 0 || _wcsnicmp(psz, L"/QUICPORT:", 10) == 0 ||
                 _wcsnicmp(psz, L"/RDMAPORT:", 10) == 0 || _wcsnicmp(psz, L"/TRANSPORT:", 11) == 0 ||
                 _wcsnicmp(psz, L"/REQUESTCOMPRESSION:", 20) == 0)
        {
            /* Accepted; the SMB2 redirector has no use for them yet */
        }
        else
        {
            return PrintUnknownOption(psz, MSG_USE_SYNTAX);
        }
    }

    return -1;
}

INT
cmdUse(
    INT argc,
    WCHAR **argv)
{
    USE_ARGS Args;
    BOOL bPersist;
    INT nResult;
    PCWSTR pszFirst;

    nResult = ParseUseArgs(argc, argv, &Args, &bPersist);
    if (nResult >= 0)
        return nResult;

    if (Args.PositionalCount == 0)
    {
        if (Args.Delete || Args.Home)
        {
            PrintCommandSyntax(MSG_USE_SYNTAX);
            return USE_SYNTAX_EXIT;
        }
        return ListUses();
    }

    pszFirst = Args.Positional[0];

    if (Args.Delete)
    {
        if (Args.PositionalCount != 1)
        {
            PrintCommandSyntax(MSG_USE_SYNTAX);
            return USE_SYNTAX_EXIT;
        }
        if (_wcsicmp(pszFirst, L"*") == 0)
            return DeleteAllUses();
        if (!IsDriveName(pszFirst) && !IsUncName(pszFirst))
        {
            PrintErrorMessage(ERROR_BAD_NET_NAME);
            return USE_ERROR_EXIT;
        }
        return DeleteUse(pszFirst);
    }

    if (Args.PositionalCount == 1)
    {
        if (IsDriveName(pszFirst))
            return ShowUse(pszFirst);
        if (IsUncName(pszFirst))
            return AddUse(NULL, pszFirst, NULL, Args.User, bPersist);
        PrintErrorMessage(ERROR_BAD_NET_NAME);
        return USE_ERROR_EXIT;
    }

    /* device remote [password] */
    if (!IsDriveName(pszFirst) && _wcsicmp(pszFirst, L"*") != 0)
    {
        PrintNetErrorV(3952, L"DeviceName");
        return USE_ERROR_EXIT;
    }
    if (!IsUncName(Args.Positional[1]))
    {
        PrintErrorMessage(ERROR_BAD_NET_NAME);
        return USE_ERROR_EXIT;
    }

    return AddUse(pszFirst, Args.Positional[1], Args.PositionalCount > 2 ? Args.Positional[2] : NULL, Args.User, bPersist);
}
