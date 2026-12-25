/*
 * PROJECT:     LiberNT API Tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Tests TreeSetNamedSecurityInfoW/TreeResetNamedSecurityInfoW LABEL propagation on files and dirs
 * COPYRIGHT:   Copyright 2026 Toby
 */

#include "precomp.h"
#include <accctrl.h>
#include <aclapi.h>

static DWORD g_CallbackInvocations = 0;

static VOID WINAPI
ProgressCallback(
    _In_z_ LPWSTR pObjectName,
    _In_ DWORD Status,
    _Inout_ PPROG_INVOKE_SETTING pInvokeSetting,
    _In_opt_ PVOID Args,
    _In_ BOOL SecuritySet)
{
    g_CallbackInvocations++;
}

static BOOLEAN
HasMandatoryLabelAce(PACL pSacl)
{
    ACE_HEADER *pAce;
    ULONG i;

    if (!pSacl)
        return FALSE;

    for (i = 0; i < pSacl->AceCount; i++)
    {
        if (GetAce(pSacl, i, (PVOID*)&pAce))
        {
            if (pAce->AceType == SYSTEM_MANDATORY_LABEL_ACE_TYPE)
                return TRUE;
        }
    }
    return FALSE;
}

static VOID
TestTreeSetNamedSecurityInfoLabelOnFileTree(VOID)
{
    PSID pLabelSid = NULL;
    PSECURITY_DESCRIPTOR pSD = NULL;
    DWORD dwRet;
    PACL pSacl = NULL;
    SID_IDENTIFIER_AUTHORITY NtAuthority = SECURITY_NT_AUTHORITY;
    WCHAR szTestDir[MAX_PATH];
    WCHAR szTestFile[MAX_PATH];
    HANDLE hFile;

    /* Create Low integrity label SID */
    if (!AllocateAndInitializeSid(&NtAuthority, 1, SECURITY_MANDATORY_LOW_RID, 
                                  0, 0, 0, 0, 0, 0, 0, &pLabelSid))
    {
        ok(0, "AllocateAndInitializeSid failed\n");
        return;
    }

    /* Create test directory tree */
    if (!GetTempPathW(MAX_PATH, szTestDir))
    {
        skip("Cannot get temp path\n");
        FreeSid(pLabelSid);
        return;
    }

    StringCchCatW(szTestDir, MAX_PATH, L"TestTreeLabelFiles\\Sub");
    if (!CreateDirectoryW(szTestDir, NULL) && GetLastError() != ERROR_ALREADY_EXISTS)
    {
        skip("Cannot create test directory\n");
        FreeSid(pLabelSid);
        return;
    }

    /* Create test file */
    StringCchCopyW(szTestFile, MAX_PATH, szTestDir);
    StringCchCatW(szTestFile, MAX_PATH, L"\\test.txt");
    
    hFile = CreateFileW(szTestFile, GENERIC_READ, FILE_SHARE_READ, NULL, 
                       CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hFile != INVALID_HANDLE_VALUE)
        CloseHandle(hFile);

    /* Create SACL with Low integrity label */
    PSACL pNewSacl = (PSACL)LocalAlloc(LMEM_FIXED, 1024);
    ok(pNewSacl != NULL, "LocalAlloc SACL failed\n");
    if (!pNewSacl)
        goto cleanup;

    if (!InitializeAcl(pNewSacl, 1024, ACL_REVISION))
    {
        ok(0, "InitializeAcl failed\n");
        goto cleanup;
    }

    if (!AddMandatoryAce(pNewSacl, ACL_REVISION, NO_INHERITANCE, 
                        SYSTEM_MANDATORY_LABEL_NO_WRITE_UP, pLabelSid))
    {
        ok(0, "AddMandatoryAce failed\n");
        goto cleanup;
    }

    /* Apply label to file tree (like icacls /T) */
    g_CallbackInvocations = 0;
    
    /* Get parent directory path */
    WCHAR szParent[MAX_PATH];
    StringCchCopyW(szParent, MAX_PATH, szTestDir);
    
    /* Remove \Sub from path */
    WCHAR *pSlash = wcsrchr(szParent, L'\\');
    if (pSlash)
        *pSlash = L'\0';

    dwRet = TreeSetNamedSecurityInfoW(szParent, 
                                     SE_FILE_OBJECT, 
                                     LABEL_SECURITY_INFORMATION,
                                     NULL, NULL, NULL, pNewSacl, 
                                     TREE_SEC_INFO_SET,
                                     ProgressCallback, 
                                     ProgressInvokeEveryObject, 
                                     NULL);
    
    ok(dwRet == ERROR_SUCCESS, 
       "TreeSetNamedSecurityInfoW(FILE LABEL) failed: %lu\n", dwRet);
    
    if (dwRet == ERROR_SUCCESS)
    {
        ok(g_CallbackInvocations > 0, 
           "Progress callback not invoked for file tree\n");

        /* Verify label on parent directory */
        PSECURITY_DESCRIPTOR pReadSD = NULL;
        PACL pReadSacl = NULL;
        
        dwRet = GetNamedSecurityInfoW(szParent,
                                     SE_FILE_OBJECT,
                                     LABEL_SECURITY_INFORMATION,
                                     NULL, NULL, NULL, &pReadSacl,
                                     &pReadSD);
        
        ok(dwRet == ERROR_SUCCESS, 
           "GetNamedSecurityInfoW(FILE LABEL) on parent failed: %lu\n", dwRet);
        
        if (dwRet == ERROR_SUCCESS)
        {
            ok(HasMandatoryLabelAce(pReadSacl), 
               "No mandatory label ACE on parent directory\n");
            LocalFree(pReadSD);
        }

        /* Verify label on subdirectory */
        pReadSD = NULL;
        pReadSacl = NULL;
        
        dwRet = GetNamedSecurityInfoW(szTestDir,
                                     SE_FILE_OBJECT,
                                     LABEL_SECURITY_INFORMATION,
                                     NULL, NULL, NULL, &pReadSacl,
                                     &pReadSD);
        
        ok(dwRet == ERROR_SUCCESS, 
           "GetNamedSecurityInfoW(FILE LABEL) on subdir failed: %lu\n", dwRet);
        
        if (dwRet == ERROR_SUCCESS)
        {
            ok(HasMandatoryLabelAce(pReadSacl), 
               "No mandatory label ACE on subdirectory (file tree propagation failed)\n");
            LocalFree(pReadSD);
        }

        /* Verify label on file */
        pReadSD = NULL;
        pReadSacl = NULL;
        
        dwRet = GetNamedSecurityInfoW(szTestFile,
                                     SE_FILE_OBJECT,
                                     LABEL_SECURITY_INFORMATION,
                                     NULL, NULL, NULL, &pReadSacl,
                                     &pReadSD);
        
        ok(dwRet == ERROR_SUCCESS, 
           "GetNamedSecurityInfoW(FILE LABEL) on file failed: %lu\n", dwRet);
        
        if (dwRet == ERROR_SUCCESS)
        {
            ok(HasMandatoryLabelAce(pReadSacl), 
               "No mandatory label ACE on file (file tree propagation failed)\n");
            LocalFree(pReadSD);
        }
    }

cleanup:
    if (pNewSacl)
        LocalFree(pNewSacl);
    
    DeleteFileW(szTestFile);
    RemoveDirectoryW(szTestDir);
    
    WCHAR szParent[MAX_PATH];
    GetTempPathW(MAX_PATH, szParent);
    StringCchCatW(szParent, MAX_PATH, L"TestTreeLabelFiles");
    RemoveDirectoryW(szParent);
    
    FreeSid(pLabelSid);
}

START_TEST(TreeNamedSecurityInfo)
{
    TestTreeSetNamedSecurityInfoLabelOnFileTree();
}
