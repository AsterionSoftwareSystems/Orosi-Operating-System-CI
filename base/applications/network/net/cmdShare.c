/*
 * COPYRIGHT:       See COPYING in the top level directory
 * PROJECT:         ReactOS net command
 * FILE:            base/applications/network/net/cmdShare.c
 * PROGRAMMERS:     Eric Kohl <eric.kohl@reactos.org>
 */

#include "net.h"

/* SHARE_INFO_1005 as lmshare.h has it on Windows; this SDK header lacks it */
typedef struct _NET_SHARE_INFO_1005
{
    DWORD shi1005_flags;
} NET_SHARE_INFO_1005, *PNET_SHARE_INFO_1005;

#ifndef CSC_MASK
#define CSC_MASK                    0x30
#endif
#ifndef CSC_CACHE_MANUAL_REINT
#define CSC_CACHE_MANUAL_REINT      0x00
#endif
#ifndef CSC_CACHE_AUTO_REINT
#define CSC_CACHE_AUTO_REINT        0x10
#endif
#ifndef CSC_CACHE_VDO
#define CSC_CACHE_VDO               0x20
#endif
#ifndef CSC_CACHE_NONE
#define CSC_CACHE_NONE              0x30
#endif
#ifndef SHI1005_FLAGS_ENABLE_HASH
#define SHI1005_FLAGS_ENABLE_HASH   0x2000
#endif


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
        {
            /* A resource too long for its column puts the remark on the next line */
            if (wcslen(pBuffer[i].shi2_path) > 31)
                ConPrintf(StdOut, L"%-12s %s\n%45s%-34s\n", pBuffer[i].shi2_netname, pBuffer[i].shi2_path, L"", pBuffer[i].shi2_remark);
            else
                ConPrintf(StdOut, L"%-12s %-31s %-34s\n", pBuffer[i].shi2_netname, pBuffer[i].shi2_path, pBuffer[i].shi2_remark);
        }
        }

        NetApiBufferFree(pBuffer);
        pBuffer = NULL;
    }
    while (Status == ERROR_MORE_DATA);

    return NERR_Success;
}


static
VOID
DisplayCaching(
    PWSTR pShareName,
    DWORD nPaddedLength)
{
    PNET_SHARE_INFO_1005 pInfo = NULL;
    PCWSTR pszText;

    if (NetShareGetInfo(NULL, pShareName, 1005, (LPBYTE*)&pInfo) != NERR_Success)
        return;

    if (pInfo->shi1005_flags & SHI1005_FLAGS_ENABLE_HASH)
        pszText = L"Manual caching of documents with BranchCache";
    else switch (pInfo->shi1005_flags & CSC_MASK)
    {
        case CSC_CACHE_AUTO_REINT:
            pszText = L"Automatic caching of documents";
            break;
        case CSC_CACHE_VDO:
            pszText = L"Automatic caching of programs and documents";
            break;
        case CSC_CACHE_NONE:
            pszText = L"No caching";
            break;
        default:
            pszText = L"Manual caching of documents";
            break;
    }

    ConPuts(StdOut, L"Caching");
    PrintPadding(L' ', nPaddedLength - 7);
    ConPrintf(StdOut, L"%s\n", pszText);
    NetApiBufferFree(pInfo);
}

static
VOID
DisplayPermission(
    PWSTR pShareName,
    DWORD nPaddedLength)
{
    PSHARE_INFO_502 pInfo = NULL;
    PACL pAcl = NULL;
    BOOL bPresent = FALSE, bDefaulted = FALSE, bFirst = TRUE;
    DWORD i;

    if (NetShareGetInfo(NULL, pShareName, 502, (LPBYTE*)&pInfo) != NERR_Success)
        return;

    ConPuts(StdOut, L"Permission");
    PrintPadding(L' ', nPaddedLength - 10);

    if (pInfo->shi502_security_descriptor == NULL ||
        !GetSecurityDescriptorDacl(pInfo->shi502_security_descriptor, &bPresent, &pAcl, &bDefaulted) ||
        !bPresent || pAcl == NULL)
    {
        /* No descriptor: the share is open to Everyone for reading */
        ConPuts(StdOut, L"Everyone, READ\n");
    }
    else
    {
        for (i = 0; i < pAcl->AceCount; i++)
        {
            PACCESS_ALLOWED_ACE pAce;
            WCHAR szName[256], szDomain[256];
            DWORD cchName = ARRAYSIZE(szName), cchDomain = ARRAYSIZE(szDomain);
            SID_NAME_USE Use;
            PCWSTR pszRight;

            if (!GetAce(pAcl, i, (PVOID*)&pAce) || pAce->Header.AceType != ACCESS_ALLOWED_ACE_TYPE)
                continue;

            if (!LookupAccountSidW(NULL, (PSID)&pAce->SidStart, szName, &cchName, szDomain, &cchDomain, &Use))
                StringCchCopyW(szName, ARRAYSIZE(szName), L"?");

            if ((pAce->Mask & 0x1F01FF) == 0x1F01FF)
                pszRight = L"FULL";
            else if ((pAce->Mask & 0x1301BF) == 0x1301BF)
                pszRight = L"CHANGE";
            else
                pszRight = L"READ";

            if (!bFirst)
                PrintPadding(L' ', nPaddedLength);
            ConPrintf(StdOut, L"%s, %s\n", szName, pszRight);
            bFirst = FALSE;
        }

        if (bFirst)
            ConPuts(StdOut, L"\n");
    }

    NetApiBufferFree(pInfo);
}

NET_API_STATUS
DisplayShare(
    PWSTR pShareName)
{
    PSHARE_INFO_2 pBuffer = NULL;
    const DWORD nPaddedLength = 18;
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

    DisplayCaching(pShareName, nPaddedLength);
    DisplayPermission(pShareName, nPaddedLength);
    ConPuts(StdOut, L"\n");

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
    if (Status == 3952)
    {
        PrintMessageStringV(3952, L"/GRANT");
        return 2;
    }

    if (Status != NERR_Success)
    {
        PrintErrorMessage(Status);
        return 2;
    }

    return 0;
}

#define MAX_GRANTS 32

#define SHARE_MASK_READ     0x001200A9
#define SHARE_MASK_CHANGE   0x001301BF
#define SHARE_MASK_FULL     0x001F01FF

/* A /grant:account,permission value; the permission is READ, CHANGE or FULL */
static
BOOL
ParseGrant(
    PCWSTR pszGrant,
    PWSTR pszAccount,
    DWORD cchAccount,
    PDWORD pdwMask)
{
    PCWSTR pComma = wcsrchr(pszGrant, L',');
    SIZE_T cch;

    if (pComma == NULL || pComma == pszGrant)
        return FALSE;

    cch = (SIZE_T)(pComma - pszGrant);
    if (cch >= cchAccount)
        return FALSE;

    if (_wcsicmp(pComma + 1, L"READ") == 0)
        *pdwMask = SHARE_MASK_READ;
    else if (_wcsicmp(pComma + 1, L"CHANGE") == 0)
        *pdwMask = SHARE_MASK_CHANGE;
    else if (_wcsicmp(pComma + 1, L"FULL") == 0)
        *pdwMask = SHARE_MASK_FULL;
    else
        return FALSE;

    CopyMemory(pszAccount, pszGrant, cch * sizeof(WCHAR));
    pszAccount[cch] = UNICODE_NULL;
    return TRUE;
}

/*
 * Builds the share's security descriptor from the /grant values. Returns NERR_Success, 3952 for a
 * malformed value, or the error of the account lookup (1332 for an unknown account).
 */
static
DWORD
BuildShareSd(
    PCWSTR *ppszGrants,
    DWORD cGrants,
    PSECURITY_DESCRIPTOR *ppSd,
    PACL *ppAcl,
    PSID *ppSids)
{
    PSECURITY_DESCRIPTOR pSd;
    PACL pAcl = NULL;
    DWORD i, dwMask, cbAcl = sizeof(ACL), cbSid, cbDomain, dwError = NERR_Success;
    WCHAR szAccount[256], szDomain[256];
    SID_NAME_USE Use;
    DWORD adwMask[MAX_GRANTS];

    *ppSd = NULL;
    *ppAcl = NULL;

    for (i = 0; i < cGrants; i++)
    {
        ppSids[i] = NULL;
        if (!ParseGrant(ppszGrants[i], szAccount, ARRAYSIZE(szAccount), &dwMask))
            dwError = 3952;
        else
            adwMask[i] = dwMask;
        if (dwError != NERR_Success)
            goto fail;
    }

    for (i = 0; i < cGrants; i++)
    {
        ParseGrant(ppszGrants[i], szAccount, ARRAYSIZE(szAccount), &dwMask);
        cbSid = 0;
        cbDomain = ARRAYSIZE(szDomain);
        LookupAccountNameW(NULL, szAccount, NULL, &cbSid, szDomain, &cbDomain, &Use);
        if (cbSid == 0)
        {
            dwError = GetLastError();
            goto fail;
        }

        ppSids[i] = HeapAlloc(GetProcessHeap(), 0, cbSid);
        if (ppSids[i] == NULL)
        {
            dwError = ERROR_NOT_ENOUGH_MEMORY;
            goto fail;
        }

        cbDomain = ARRAYSIZE(szDomain);
        if (!LookupAccountNameW(NULL, szAccount, ppSids[i], &cbSid, szDomain, &cbDomain, &Use))
        {
            dwError = GetLastError();
            goto fail;
        }

        cbAcl += sizeof(ACCESS_ALLOWED_ACE) - sizeof(DWORD) + GetLengthSid(ppSids[i]);
    }

    pSd = HeapAlloc(GetProcessHeap(), 0, SECURITY_DESCRIPTOR_MIN_LENGTH);
    pAcl = HeapAlloc(GetProcessHeap(), 0, (cbAcl + 3) & ~3);
    if (pSd == NULL || pAcl == NULL)
    {
        if (pSd != NULL)
            HeapFree(GetProcessHeap(), 0, pSd);
        dwError = ERROR_NOT_ENOUGH_MEMORY;
        goto fail;
    }

    if (!InitializeSecurityDescriptor(pSd, SECURITY_DESCRIPTOR_REVISION) ||
        !InitializeAcl(pAcl, (cbAcl + 3) & ~3, ACL_REVISION))
    {
        dwError = GetLastError();
        HeapFree(GetProcessHeap(), 0, pSd);
        goto fail;
    }

    for (i = 0; i < cGrants; i++)
    {
        if (!AddAccessAllowedAce(pAcl, ACL_REVISION, adwMask[i], ppSids[i]))
        {
            dwError = GetLastError();
            HeapFree(GetProcessHeap(), 0, pSd);
            goto fail;
        }
    }

    if (!SetSecurityDescriptorDacl(pSd, TRUE, pAcl, FALSE))
    {
        dwError = GetLastError();
        HeapFree(GetProcessHeap(), 0, pSd);
        goto fail;
    }

    *ppSd = pSd;
    *ppAcl = pAcl;
    return NERR_Success;

fail:
    if (pAcl != NULL)
        HeapFree(GetProcessHeap(), 0, pAcl);
    for (i = 0; i < cGrants; i++)
    {
        if (ppSids[i] != NULL)
        {
            HeapFree(GetProcessHeap(), 0, ppSids[i]);
            ppSids[i] = NULL;
        }
    }
    return dwError;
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
    BOOL bDelete = FALSE, bUsers = FALSE, bRemark = FALSE;
    DWORD dwCache = (DWORD)-1;
    PCWSTR apszGrants[MAX_GRANTS];
    DWORD cGrants = 0;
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
            result = 1;
            goto done;
        }
        else if (_wcsicmp(argv[i], L"/delete") == 0 || _wcsicmp(argv[i], L"/d") == 0)
        {
            bDelete = TRUE;
        }
        else if (_wcsnicmp(argv[i], L"/remark:", 8) == 0)
        {
            pszRemark = &argv[i][8];
            bRemark = TRUE;
        }
        else if (_wcsnicmp(argv[i], L"/users:", 7) == 0)
        {
            dwMaxUses = wcstoul(&argv[i][7], NULL, 10);
            bUsers = TRUE;
        }
        else if (_wcsicmp(argv[i], L"/unlimited") == 0)
        {
            dwMaxUses = (DWORD)-1;
            bUsers = TRUE;
        }
        else if (_wcsnicmp(argv[i], L"/grant:", 7) == 0)
        {
            if (cGrants < MAX_GRANTS)
                apszGrants[cGrants++] = &argv[i][7];
        }
        else if (_wcsnicmp(argv[i], L"/cache:", 7) == 0)
        {
            if (_wcsicmp(&argv[i][7], L"manual") == 0)
                dwCache = CSC_CACHE_MANUAL_REINT;
            else if (_wcsicmp(&argv[i][7], L"documents") == 0)
                dwCache = CSC_CACHE_AUTO_REINT;
            else if (_wcsicmp(&argv[i][7], L"programs") == 0)
                dwCache = CSC_CACHE_VDO;
            else if (_wcsicmp(&argv[i][7], L"none") == 0)
                dwCache = CSC_CACHE_NONE;
            else if (_wcsicmp(&argv[i][7], L"branchcache") == 0)
                dwCache = SHI1005_FLAGS_ENABLE_HASH;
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
        else if (bUsers || bRemark || dwCache != (DWORD)-1)
        {
            Status = NERR_Success;
            if (bRemark)
            {
                SHARE_INFO_1004 Info = { pszRemark };
                Status = NetShareSetInfo(NULL, pszShareName, 1004, (LPBYTE)&Info, NULL);
            }
            if (Status == NERR_Success && bUsers)
            {
                SHARE_INFO_1006 Info = { dwMaxUses };
                Status = NetShareSetInfo(NULL, pszShareName, 1006, (LPBYTE)&Info, NULL);
            }
            if (Status == NERR_Success && dwCache != (DWORD)-1)
            {
                NET_SHARE_INFO_1005 Info = { dwCache };
                Status = NetShareSetInfo(NULL, pszShareName, 1005, (LPBYTE)&Info, NULL);
            }
            if (Status == NERR_Success)
            {
                PrintMessageString(3500);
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
        if (cGrants != 0)
        {
            PSECURITY_DESCRIPTOR pSd = NULL;
            PACL pAcl = NULL;
            PSID apSids[MAX_GRANTS];
            SHARE_INFO_502 Info502;
            DWORD k;

            ZeroMemory(apSids, sizeof(apSids));
            Status = BuildShareSd(apszGrants, cGrants, &pSd, &pAcl, apSids);
            if (Status == NERR_Success)
            {
                ZeroMemory(&Info502, sizeof(Info502));
                Info502.shi502_netname = pszShareName;
                Info502.shi502_type = STYPE_DISKTREE;
                Info502.shi502_remark = pszRemark;
                Info502.shi502_max_uses = dwMaxUses;
                Info502.shi502_path = pszSharePath;
                Info502.shi502_security_descriptor = pSd;

                Status = NetShareAdd(NULL, 502, (LPBYTE)&Info502, NULL);

                for (k = 0; k < cGrants; k++)
                    HeapFree(GetProcessHeap(), 0, apSids[k]);
                HeapFree(GetProcessHeap(), 0, pAcl);
                HeapFree(GetProcessHeap(), 0, pSd);
            }
        }
        else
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
        }
        if (Status == NERR_Success && dwCache != (DWORD)-1)
        {
            NET_SHARE_INFO_1005 Info = { dwCache };
            Status = NetShareSetInfo(NULL, pszShareName, 1005, (LPBYTE)&Info, NULL);
        }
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
