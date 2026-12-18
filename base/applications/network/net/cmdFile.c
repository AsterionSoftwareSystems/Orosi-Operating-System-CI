/*
 * PROJECT:         ReactOS net command
 * FILE:            base/applications/network/net/cmdFile.c
 * PURPOSE:         NET FILE: the files open on the server
 */

#include "net.h"

INT
cmdFile(
    INT argc,
    WCHAR **argv)
{
    PFILE_INFO_3 pBuffer = NULL;
    PWSTR pszId = NULL;
    BOOL bClose = FALSE;
    DWORD dwRead = 0, dwTotal = 0, i;
    NET_API_STATUS Status;
    INT n;

    for (n = 2; n < argc; n++)
    {
        if (_wcsicmp(argv[n], L"/help") == 0)
        {
            PrintMessageString(4381);
            ConPuts(StdOut, L"\n");
            PrintNetMessage(MSG_FILE_SYNTAX);
            PrintNetMessage(MSG_FILE_HELP);
            return 1;
        }
        else if (_wcsicmp(argv[n], L"/close") == 0)
            bClose = TRUE;
        else if (argv[n][0] == L'/')
            return PrintUnknownOption(argv[n], MSG_FILE_SYNTAX);
        else if (pszId == NULL)
            pszId = argv[n];
        else
        {
            PrintSyntaxToStdErr(MSG_FILE_SYNTAX);
            return 1;
        }
    }

    if (pszId != NULL)
    {
        if (!bClose)
        {
            PrintSyntaxToStdErr(MSG_FILE_SYNTAX);
            return 1;
        }

        Status = NetFileClose(NULL, wcstoul(pszId, NULL, 10));
        if (Status == NERR_Success)
        {
            PrintErrorMessage(ERROR_SUCCESS);
            return 0;
        }

        PrintErrorMessage(Status);
        return 2;
    }

    Status = NetFileEnum(NULL, NULL, NULL, 3, (LPBYTE*)&pBuffer, MAX_PREFERRED_LENGTH, &dwRead, &dwTotal, NULL);
    if (Status != NERR_Success && Status != ERROR_MORE_DATA)
    {
        PrintErrorMessage(Status);
        return 2;
    }

    if (dwTotal == 0)
    {
        PrintMessageString(3683);
        ConPuts(StdOut, L"\n");
    }
    else
    {
        ConPuts(StdOut, L"\n");
        ConPuts(StdOut, L"ID         Path                                    User name            # Locks\n");
        PrintPadding(L'-', 79);
        ConPuts(StdOut, L"\n");
        for (i = 0; i < dwRead; i++)
            ConPrintf(StdOut, L"%-10lu %-39.39s %-20.20s %lu\n", pBuffer[i].fi3_id, pBuffer[i].fi3_pathname,
                      pBuffer[i].fi3_username, pBuffer[i].fi3_num_locks);
        PrintErrorMessage(ERROR_SUCCESS);
    }

    NetApiBufferFree(pBuffer);
    return 0;
}

/* EOF */
