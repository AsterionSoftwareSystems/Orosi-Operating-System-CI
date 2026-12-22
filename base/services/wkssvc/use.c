/*
 * PROJECT:     Workstation service
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     NetrUse* use table: the drive letter connections of the smb2rdr redirector
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 *
 * There is no table to keep: a connection is a DOS device whose target is
 *   \Device\smb2rdr\;X:\server\share
 * (see dll/np/smb2), so enumeration reads the caller's drive letters and add/delete go through the
 * network providers. Deviceless connections have no name to enumerate and are not listed.
 */

#include "precomp.h"

#include <winnetwk.h>
#include <wchar.h>

/* lmuse.h declares the same structures as the generated header, so only its values are repeated */
#define USE_REMOTE_PARMNUM  2
#define USE_ASGTYPE_PARMNUM 4
#define USE_OK              0
#define USE_DISKDEV         0
#define USE_WILDCARD        ((DWORD)-1)
#define USE_NOFORCE         0
#define USE_LOTS_OF_FORCE   2

#define USE_DEVICE_PREFIX   L"\\Device\\smb2rdr\\;"
#define USE_PREFIX_LEN      (ARRAYSIZE(USE_DEVICE_PREFIX) - 1)

typedef struct _USE_ENTRY
{
    WCHAR szLocal[3];
    WCHAR szRemote[MAX_PATH];
} USE_ENTRY;

static
BOOL
ParseUseName(
    LPCWSTR pszName,
    WCHAR szDrive[3])
{
    if (pszName == NULL || !iswalpha(pszName[0]) || pszName[0] > 0x7f || pszName[1] != L':' || pszName[2] != L'\0')
        return FALSE;

    szDrive[0] = towupper(pszName[0]);
    szDrive[1] = L':';
    szDrive[2] = L'\0';
    return TRUE;
}

/* The connection behind a drive letter, or FALSE when it is not an smb2rdr one */
static
BOOL
QueryUseEntry(
    const WCHAR szDrive[3],
    USE_ENTRY *pEntry)
{
    WCHAR szTarget[MAX_PATH + 8];
    PCWSTR p;

    if (!QueryDosDeviceW(szDrive, szTarget, ARRAYSIZE(szTarget)))
        return FALSE;
    if (_wcsnicmp(szTarget, USE_DEVICE_PREFIX, USE_PREFIX_LEN) != 0)
        return FALSE;

    /* "X:\server\share" */
    p = szTarget + USE_PREFIX_LEN;
    if (_wcsnicmp(p, szDrive, 2) != 0 || p[2] != L'\\' || wcslen(p + 2) + 2 > MAX_PATH)
        return FALSE;

    wcscpy(pEntry->szLocal, szDrive);
    pEntry->szRemote[0] = L'\\';
    wcscpy(pEntry->szRemote + 1, p + 2);
    return TRUE;
}

static
DWORD
CollectUseEntries(
    USE_ENTRY *pEntries)
{
    WCHAR szDrive[3] = L"A:";
    DWORD n = 0, i;

    for (i = 0; i < 26; i++)
    {
        szDrive[0] = (WCHAR)(L'A' + i);
        if (QueryUseEntry(szDrive, &pEntries[n]))
            n++;
    }
    return n;
}

static
PWSTR
DupString(
    PCWSTR psz)
{
    PWSTR p = midl_user_allocate((wcslen(psz) + 1) * sizeof(WCHAR));

    if (p != NULL)
        wcscpy(p, psz);
    return p;
}

static
BOOL
FillUseInfo(
    DWORD Level,
    const USE_ENTRY *pEntry,
    PVOID pInfo)
{
    PUSE_INFO_0 p0 = pInfo;
    PUSE_INFO_1 p1 = pInfo;
    PUSE_INFO_2 p2 = pInfo;

    if (Level == 2)
        p1 = &p2->ui2_useinfo;

    p0->ui0_local = DupString(pEntry->szLocal);
    p0->ui0_remote = DupString(pEntry->szRemote);
    if (p0->ui0_local == NULL || p0->ui0_remote == NULL)
        return FALSE;

    if (Level >= 1)
    {
        p1->ui1_status = USE_OK;
        p1->ui1_asg_type = USE_DISKDEV;
        p1->ui1_refcount = 1;
        p1->ui1_usecount = 1;
    }

    return TRUE;
}

static
VOID
FreeUseInfo(
    DWORD Level,
    PVOID pInfo)
{
    PUSE_INFO_0 p0 = pInfo;
    PUSE_INFO_2 p2 = pInfo;

    if (p0->ui0_local != NULL)
        midl_user_free(p0->ui0_local);
    if (p0->ui0_remote != NULL)
        midl_user_free(p0->ui0_remote);
    if (Level == 2)
    {
        if (p2->ui2_username != NULL)
            midl_user_free(p2->ui2_username);
        if (p2->ui2_domainname != NULL)
            midl_user_free(p2->ui2_domainname);
    }
}

static
DWORD
UseEntrySize(
    DWORD Level)
{
    switch (Level)
    {
        case 0: return sizeof(USE_INFO_0);
        case 1: return sizeof(USE_INFO_1);
        default: return sizeof(USE_INFO_2);
    }
}

DWORD
UseEnum(
    LPUSE_ENUM_STRUCT InfoStruct,
    DWORD PreferredMaximumLength,
    PDWORD pTotalEntries,
    PDWORD pResumeHandle)
{
    USE_ENTRY aEntries[26];
    DWORD Level, cTotal, iFirst = 0, cReturn, cbEntry, i, dwError;
    PBYTE pBuffer;
    PDWORD pRead;
    PVOID *ppBuffer;

    if (InfoStruct == NULL)
        return ERROR_INVALID_PARAMETER;

    Level = InfoStruct->Level;
    if (Level > 2)
        return ERROR_INVALID_LEVEL;

    switch (Level)
    {
        case 0:
            pRead = &InfoStruct->UseInfo.Level0->EntriesRead;
            ppBuffer = (PVOID *)&InfoStruct->UseInfo.Level0->Buffer;
            break;
        case 1:
            pRead = &InfoStruct->UseInfo.Level1->EntriesRead;
            ppBuffer = (PVOID *)&InfoStruct->UseInfo.Level1->Buffer;
            break;
        default:
            pRead = &InfoStruct->UseInfo.Level2->EntriesRead;
            ppBuffer = (PVOID *)&InfoStruct->UseInfo.Level2->Buffer;
            break;
    }

    *pRead = 0;
    *ppBuffer = NULL;

    cTotal = CollectUseEntries(aEntries);
    *pTotalEntries = cTotal;
    cbEntry = UseEntrySize(Level);

    if (pResumeHandle != NULL)
        iFirst = *pResumeHandle;
    if (iFirst > cTotal)
        iFirst = cTotal;

    cReturn = cTotal - iFirst;
    if (PreferredMaximumLength != MAX_PREFERRED_LENGTH && cReturn != 0)
    {
        DWORD cFit = PreferredMaximumLength / cbEntry;

        if (cFit == 0)
            cFit = 1;
        if (cFit < cReturn)
            cReturn = cFit;
    }

    if (cReturn != 0)
    {
        pBuffer = midl_user_allocate(cReturn * cbEntry);
        if (pBuffer == NULL)
            return ERROR_NOT_ENOUGH_MEMORY;

        for (i = 0; i < cReturn; i++)
        {
            if (!FillUseInfo(Level, &aEntries[iFirst + i], pBuffer + i * cbEntry))
            {
                while (i-- > 0)
                    FreeUseInfo(Level, pBuffer + i * cbEntry);
                midl_user_free(pBuffer);
                return ERROR_NOT_ENOUGH_MEMORY;
            }
        }

        *ppBuffer = pBuffer;
        *pRead = cReturn;
    }

    dwError = NERR_Success;
    if (iFirst + cReturn < cTotal)
    {
        dwError = ERROR_MORE_DATA;
        if (pResumeHandle != NULL)
            *pResumeHandle = iFirst + cReturn;
    }
    else if (pResumeHandle != NULL)
    {
        *pResumeHandle = 0;
    }

    return dwError;
}

DWORD
UseGetInfo(
    PCWSTR pszUseName,
    DWORD Level,
    LPUSE_INFO InfoStruct)
{
    WCHAR szDrive[3];
    USE_ENTRY Entry;
    PVOID pInfo;

    if (Level > 2)
        return ERROR_INVALID_LEVEL;

    if (!ParseUseName(pszUseName, szDrive))
        return NERR_UseNotFound;

    if (!QueryUseEntry(szDrive, &Entry))
        return NERR_UseNotFound;

    pInfo = midl_user_allocate(UseEntrySize(Level));
    if (pInfo == NULL)
        return ERROR_NOT_ENOUGH_MEMORY;

    if (!FillUseInfo(Level, &Entry, pInfo))
    {
        FreeUseInfo(Level, pInfo);
        midl_user_free(pInfo);
        return ERROR_NOT_ENOUGH_MEMORY;
    }

    switch (Level)
    {
        case 0: InfoStruct->UseInfo0 = pInfo; break;
        case 1: InfoStruct->UseInfo1 = pInfo; break;
        default: InfoStruct->UseInfo2 = pInfo; break;
    }
    return NERR_Success;
}

DWORD
UseDel(
    PCWSTR pszUseName,
    DWORD ForceLevel)
{
    WCHAR szDrive[3];
    USE_ENTRY Entry;
    DWORD dwError;

    if (ForceLevel > USE_LOTS_OF_FORCE)
        return ERROR_INVALID_PARAMETER;

    if (!ParseUseName(pszUseName, szDrive) || !QueryUseEntry(szDrive, &Entry))
        return NERR_UseNotFound;

    dwError = WNetCancelConnection2W(szDrive, 0, ForceLevel != USE_NOFORCE);
    if (dwError == WN_NOT_CONNECTED)
        dwError = NERR_UseNotFound;
    return dwError;
}

DWORD
UseAdd(
    DWORD Level,
    LPUSE_INFO InfoStruct,
    PDWORD pParmError)
{
    PUSE_INFO_1 p1;
    PUSE_INFO_2 p2;
    NETRESOURCEW Res;
    PCWSTR pszUser = NULL;

    if (pParmError != NULL)
        *pParmError = 0;

    if (Level != 1 && Level != 2)
        return ERROR_INVALID_LEVEL;
    if (InfoStruct == NULL || InfoStruct->UseInfo1 == NULL)
        return ERROR_INVALID_PARAMETER;

    if (Level == 2)
    {
        p2 = InfoStruct->UseInfo2;
        p1 = &p2->ui2_useinfo;
        pszUser = p2->ui2_username;
    }
    else
    {
        p1 = InfoStruct->UseInfo1;
    }

    if (p1->ui1_remote == NULL || p1->ui1_remote[0] == UNICODE_NULL)
    {
        if (pParmError != NULL)
            *pParmError = USE_REMOTE_PARMNUM;
        return ERROR_INVALID_PARAMETER;
    }
    if (p1->ui1_asg_type != USE_DISKDEV && p1->ui1_asg_type != USE_WILDCARD)
    {
        if (pParmError != NULL)
            *pParmError = USE_ASGTYPE_PARMNUM;
        return ERROR_INVALID_PARAMETER;
    }

    ZeroMemory(&Res, sizeof(Res));
    Res.dwType = RESOURCETYPE_DISK;
    Res.lpLocalName = (p1->ui1_local != NULL && p1->ui1_local[0] != UNICODE_NULL) ? p1->ui1_local : NULL;
    Res.lpRemoteName = p1->ui1_remote;

    /* The provider reports a missing server or a refused logon as it happens; nothing is faked */
    return WNetAddConnection2W(&Res, p1->ui1_password, pszUser, 0);
}
