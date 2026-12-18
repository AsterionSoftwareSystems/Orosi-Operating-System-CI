/*
 * COPYRIGHT:       See COPYING in the top level directory
 * PROJECT:         ReactOS net command
 * FILE:            base/applications/network/net/cmdShare.c
 * PROGRAMMERS:     Eric Kohl <eric.kohl@reactos.org>
 */

#include "net.h"


NET_API_STATUS
EnumerateShares(VOID)
{
    PSHARE_INFO_2 pBuffer = NULL;
    DWORD dwRead = 0, dwTotal = 0;
    DWORD ResumeHandle = 0, i;
    NET_API_STATUS Status;

    ConPuts(StdOut, L"\n");
    PrintMessageString(4730);
    ConPuts(StdOut, L"\n");
    PrintPadding(L'-', 79);
    ConPuts(StdOut, L"\n");

    do
    {
        Status = NetShareEnum(NULL,
                              2,
                              (LPBYTE*)&pBuffer,
                              MAX_PREFERRED_LENGTH,
                              &dwRead,
                              &dwTotal,
                              &ResumeHandle);
        if ((Status != NERR_Success) && (Status != ERROR_MORE_DATA))
            return Status;

        for (i = 0; i < dwRead; i++)
        {
            ConPrintf(StdOut, L"%-12s %-31s %s\n", pBuffer[i].shi2_netname, pBuffer[i].shi2_path, pBuffer[i].shi2_remark);
        }

        NetApiBufferFree(pBuffer);
        pBuffer = NULL;
    }
    while (Status == ERROR_MORE_DATA);

    return NERR_Success;
}


NET_API_STATUS
DisplayShare(
    PWSTR pShareName)
{
    PSHARE_INFO_2 pBuffer = NULL;
    const DWORD nPaddedLength = 22;
    NET_API_STATUS Status;

    Status = NetShareGetInfo(NULL,
                             pShareName,
                             2,
                             (LPBYTE*)&pBuffer);
    if (Status != NERR_Success)
        return Status;

    PrintPaddedMessageString(4731, nPaddedLength);
    ConPrintf(StdOut, L"%s\n", pBuffer->shi2_netname);

    PrintPaddedMessageString(4339, nPaddedLength);
    ConPrintf(StdOut, L"%s\n", pBuffer->shi2_path);

    PrintPaddedMessageString(4334, nPaddedLength);
    ConPrintf(StdOut, L"%s\n", pBuffer->shi2_remark);

    PrintPaddedMessageString(4735, nPaddedLength);
    if (pBuffer->shi2_max_uses == (DWORD)-1)
        PrintMessageString(4736);
    else
        ConPrintf(StdOut, L"%lu", pBuffer->shi2_max_uses);
    ConPrintf(StdOut, L"\n");

    PrintPaddedMessageString(4737, nPaddedLength);
    if (pBuffer->shi2_current_uses > 0)
        ConPrintf(StdOut, L"%lu", pBuffer->shi2_current_uses);
    ConPrintf(StdOut, L"\n");

    NetApiBufferFree(pBuffer);

    return NERR_Success;
}


/* A share name or path out of "name=path"; the caller frees the result */
static
PWSTR
DuplicateRange(
    PCWSTR pStart,
    size_t len)
{
    PWSTR pResult;

    pResult = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, (len + 1) * sizeof(WCHAR));
    if (pResult != NULL)
        wcsncpy(pResult, pStart, len);

    return pResult;
}

/* Reported as Windows does (see PrintErrorMessage); any failure exits with 2 */
static
INT
ReportStatus(
    NET_API_STATUS Status)
{
    if (Status != NERR_Success)
    {
        PrintErrorMessage(Status);
        return 2;
    }

    return 0;
}

INT
cmdShare(
    INT argc,
    WCHAR **argv)
{
    SHARE_INFO_2 ShareInfo;
    PWSTR pszShareName = NULL;
    PWSTR pszSharePath = NULL;
    PWSTR pszRemark = NULL;
    DWORD dwMaxUses = (DWORD)-1;
    PWSTR ptr;
    BOOL bDelete = FALSE;
    INT i, result = 0;
    NET_API_STATUS Status;

    i = 2;
    if (argc > 2 && argv[i][0] != L'/')
    {
        ptr = wcschr(argv[i], L'=');
        if (ptr != NULL)
        {
            if (ptr[1] != UNICODE_NULL)
                pszSharePath = DuplicateRange(&ptr[1], wcslen(&ptr[1]));

            pszShareName = DuplicateRange(argv[i], (size_t)(ptr - argv[i]));
        }
        else
        {
            pszShareName = DuplicateRange(argv[i], wcslen(argv[i]));
        }

        if (pszShareName == NULL || (ptr != NULL && ptr[1] != UNICODE_NULL && pszSharePath == NULL))
        {
            result = 2;
            goto done;
        }

        i++;
    }

    for (; i < argc; i++)
    {
        if (_wcsicmp(argv[i], L"/help") == 0)
        {
            /* Print full help text*/
            PrintMessageString(4381);
            ConPuts(StdOut, L"\n");
            PrintNetMessage(MSG_SHARE_SYNTAX);
            PrintNetMessage(MSG_SHARE_HELP);
            goto done;
        }
        else if (_wcsicmp(argv[i], L"/delete") == 0 || _wcsicmp(argv[i], L"/d") == 0)
        {
            bDelete = TRUE;
        }
        else if (_wcsnicmp(argv[i], L"/remark:", 8) == 0)
        {
            pszRemark = &argv[i][8];
        }
        else if (_wcsnicmp(argv[i], L"/users:", 7) == 0)
        {
            dwMaxUses = wcstoul(&argv[i][7], NULL, 10);
        }
        else if (_wcsicmp(argv[i], L"/unlimited") == 0)
        {
            dwMaxUses = (DWORD)-1;
        }
    }

    if (pszShareName == NULL && pszSharePath == NULL)
    {
        Status = EnumerateShares();
        if (Status == NERR_Success)
        {
            PrintMessageString(3500);
            ConPuts(StdOut, L"\n");
        }
        result = ReportStatus(Status);
    }
    else if (pszShareName != NULL && pszSharePath == NULL)
    {
        if (bDelete == TRUE)
        {
            Status = NetShareDel(NULL,
                                 pszShareName,
                                 0);
            if (Status == NERR_Success)
            {
                PrintMessageStringV(4650, pszShareName);
                ConPuts(StdOut, L"\n");
            }
        }
        else
        {
            Status = DisplayShare(pszShareName);
            if (Status == NERR_Success)
            {
                PrintMessageString(3500);
                ConPuts(StdOut, L"\n");
            }
        }

        result = ReportStatus(Status);
    }
    else if (pszShareName != NULL && pszSharePath != NULL)
    {
        ZeroMemory(&ShareInfo, sizeof(SHARE_INFO_2));
        ShareInfo.shi2_netname = pszShareName;
        ShareInfo.shi2_path = pszSharePath;
        ShareInfo.shi2_remark = pszRemark;
        ShareInfo.shi2_max_uses = dwMaxUses;

        Status = NetShareAdd(NULL,
                             2,
                             (LPBYTE)&ShareInfo,
                             NULL);
        if (Status == NERR_Success)
        {
            PrintMessageStringV(4656, pszShareName);
            ConPuts(StdOut, L"\n");
        }

        result = ReportStatus(Status);
    }

done:
    if (pszSharePath != NULL)
        HeapFree(GetProcessHeap(), 0, pszSharePath);

    if (pszShareName != NULL)
        HeapFree(GetProcessHeap(), 0, pszShareName);

    return result;
}

/* EOF */
