/*
 * ReactOS Control ACLs Program
 * Copyright (C) 2006 Thomas Weidenmueller
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
 */

#include "precomp.h"

typedef enum _ACL_OP_TYPE
{
    AclOpGrant,
    AclOpReplace,
    AclOpDeny,
    AclOpRevoke
} ACL_OP_TYPE;

typedef struct _ACL_OP
{
    ACL_OP_TYPE Type;
    LPCTSTR User;
    TCHAR Perm;
} ACL_OP;

/* command line options */
BOOL OptionT = FALSE, OptionE = FALSE, OptionC = FALSE;
static ACL_OP *AclOps = NULL;
static SIZE_T AclOpCount = 0, AclOpCapacity = 0;

static GENERIC_MAPPING FileGenericMapping =
{
    FILE_GENERIC_READ,
    FILE_GENERIC_WRITE,
    FILE_GENERIC_EXECUTE,
    FILE_ALL_ACCESS
};


static VOID
PrintError(DWORD dwError)
{
    if (dwError == ERROR_SUCCESS)
        return;

    ConMsgPuts(StdErr, FORMAT_MESSAGE_FROM_SYSTEM,
               NULL, dwError, LANG_USER_DEFAULT);
}

static BOOL
AddAclOp(ACL_OP_TYPE Type, LPCTSTR User, TCHAR Perm)
{
    if (AclOpCount == AclOpCapacity)
    {
        SIZE_T NewCapacity = (AclOpCapacity == 0 ? 8 : AclOpCapacity * 2);
        ACL_OP *NewOps;

        if (AclOps != NULL)
            NewOps = (ACL_OP *)HeapReAlloc(GetProcessHeap(), 0, AclOps, NewCapacity * sizeof(*NewOps));
        else
            NewOps = (ACL_OP *)HeapAlloc(GetProcessHeap(), 0, NewCapacity * sizeof(*NewOps));
        if (NewOps == NULL)
            return FALSE;

        AclOps = NewOps;
        AclOpCapacity = NewCapacity;
    }

    AclOps[AclOpCount].Type = Type;
    AclOps[AclOpCount].User = User;
    AclOps[AclOpCount].Perm = Perm;
    AclOpCount++;
    return TRUE;
}

static LPCTSTR
DupUserAndPerm(LPCTSTR Arg, PTCHAR Perm)
{
    LPCTSTR Colon = _tcschr(Arg, _T(':'));
    SIZE_T Length;
    LPTSTR Copy;

    if (Colon == NULL || Colon == Arg || Colon[1] == _T('\0') || Colon[2] != _T('\0'))
        return NULL;

    Length = (SIZE_T)(Colon - Arg);
    Copy = (LPTSTR)HeapAlloc(GetProcessHeap(), 0, (Length + 1) * sizeof(TCHAR));
    if (Copy == NULL)
        return NULL;

    CopyMemory(Copy, Arg, Length * sizeof(TCHAR));
    Copy[Length] = _T('\0');
    *Perm = Colon[1];
    return Copy;
}

static BOOL
ParsePermission(TCHAR Perm, BOOL AllowNone, PDWORD AccessMask)
{
    switch (_totupper(Perm))
    {
        case _T('R'):
            *AccessMask = FILE_GENERIC_READ | FILE_EXECUTE;
            return TRUE;
        case _T('W'):
            *AccessMask = FILE_GENERIC_WRITE;
            return TRUE;
        case _T('C'):
            *AccessMask = FILE_GENERIC_READ | FILE_GENERIC_WRITE | FILE_EXECUTE | DELETE;
            return TRUE;
        case _T('F'):
            *AccessMask = FILE_ALL_ACCESS;
            return TRUE;
        case _T('N'):
            if (AllowNone)
            {
                *AccessMask = 0;
                return TRUE;
            }
            break;
    }
    return FALSE;
}

static BOOL
ConfirmReplaceDacl(VOID)
{
    TCHAR Buffer[16];

    if (!ConResPuts(StdOut, IDS_CONFIRM_REPLACE))
        ConPuts(StdOut, L"Are you sure (Y/N)?");
    ConPuts(StdOut, L" ");

    if (!fgetws(Buffer, ARRAYSIZE(Buffer), stdin))
        return FALSE;

    return (Buffer[0] == _T('Y') || Buffer[0] == _T('y') ||
            Buffer[0] == _T('S') || Buffer[0] == _T('s'));
}

static BOOL
LookupUserSid(LPCTSTR User, PSID *pSid)
{
    SID_NAME_USE Use;
    TCHAR DummyDomain[2];
    DWORD SidSize = 0, DomainSize = 0;
    LPTSTR Domain = NULL;
    PSID Sid;
    BOOL Ok;

    if (!LookupAccountName(NULL, User, NULL, &SidSize, DummyDomain, &DomainSize, &Use) &&
        GetLastError() != ERROR_INSUFFICIENT_BUFFER)
    {
        return FALSE;
    }

    Domain = (LPTSTR)HeapAlloc(GetProcessHeap(), 0, max(1, DomainSize) * sizeof(TCHAR));
    Sid = (PSID)HeapAlloc(GetProcessHeap(), 0, max(1, SidSize));
    if (Domain == NULL || Sid == NULL)
    {
        if (Domain != NULL)
            HeapFree(GetProcessHeap(), 0, Domain);
        if (Sid != NULL)
            HeapFree(GetProcessHeap(), 0, Sid);
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return FALSE;
    }

    Ok = LookupAccountName(NULL, User, Sid, &SidSize, Domain, &DomainSize, &Use);
    HeapFree(GetProcessHeap(), 0, Domain);
    if (!Ok)
    {
        DWORD Error = GetLastError();
        HeapFree(GetProcessHeap(), 0, Sid);
        SetLastError(Error);
        return FALSE;
    }

    *pSid = Sid;
    return TRUE;
}

static BOOL
PrintDaclOfPath(IN LPTSTR FullFileName)
{
    PSECURITY_DESCRIPTOR SecurityDescriptor;
    DWORD SDSize = 0;
    TCHAR DisplayName[MAX_PATH + 1];
    BOOL Error = FALSE, Ret = FALSE;

    StringCchCopy(DisplayName, ARRAYSIZE(DisplayName), FullFileName);

    /* find out how much memory we need */
    if (!GetFileSecurity(FullFileName,
                         DACL_SECURITY_INFORMATION,
                         NULL,
                         0,
                         &SDSize) &&
        GetLastError() != ERROR_INSUFFICIENT_BUFFER)
    {
        return FALSE;
    }

    SecurityDescriptor = (PSECURITY_DESCRIPTOR)HeapAlloc(GetProcessHeap(),
                                                         0,
                                                         SDSize);
    if (SecurityDescriptor != NULL)
    {
        if (GetFileSecurity(FullFileName,
                            DACL_SECURITY_INFORMATION,
                            SecurityDescriptor,
                            SDSize,
                            &SDSize))
        {
            PACL Dacl;
            BOOL DaclPresent;
            BOOL DaclDefaulted;

            if (GetSecurityDescriptorDacl(SecurityDescriptor,
                                          &DaclPresent,
                                          &Dacl,
                                          &DaclDefaulted))
            {
                if (DaclPresent && Dacl != NULL)
                {
                    PACCESS_ALLOWED_ACE Ace;
                    DWORD AceIndex = 0;

                    /* dump the ACL */
                    while (GetAce(Dacl,
                                  AceIndex,
                                  (PVOID*)&Ace))
                    {
                        SID_NAME_USE Use;
                        DWORD NameSize = 0;
                        DWORD DomainSize = 0;
                        LPTSTR Name = NULL;
                        LPTSTR Domain = NULL;
                        LPTSTR SidString = NULL;
                        size_t IndentAccess;
                        DWORD AccessMask = Ace->Mask;
                        PSID Sid = (PSID)&Ace->SidStart;

                        /* attempt to translate the SID into a readable string */
                        if (!LookupAccountSid(NULL,
                                              Sid,
                                              Name,
                                              &NameSize,
                                              Domain,
                                              &DomainSize,
                                              &Use))
                        {
                            if (GetLastError() == ERROR_NONE_MAPPED || NameSize == 0)
                            {
                                goto BuildSidString;
                            }
                            else
                            {
                                if (GetLastError() != ERROR_INSUFFICIENT_BUFFER)
                                {
                                    Error = TRUE;
                                    break;
                                }

                                Name = (LPTSTR)HeapAlloc(GetProcessHeap(),
                                                         0,
                                                         (NameSize + DomainSize) * sizeof(TCHAR));
                                if (Name == NULL)
                                {
                                    SetLastError(ERROR_NOT_ENOUGH_MEMORY);
                                    Error = TRUE;
                                    break;
                                }

                                Domain = Name + NameSize;
                                Name[0] = _T('\0');
                                if (DomainSize != 0)
                                    Domain[0] = _T('\0');
                                if (!LookupAccountSid(NULL,
                                                      Sid,
                                                      Name,
                                                      &NameSize,
                                                      Domain,
                                                      &DomainSize,
                                                      &Use))
                                {
                                    HeapFree(GetProcessHeap(),
                                             0,
                                             Name);
                                    Name = NULL;
                                    goto BuildSidString;
                                }
                            }
                        }
                        else
                        {
BuildSidString:
                            if (!ConvertSidToStringSid(Sid,
                                                       &SidString))
                            {
                                Error = TRUE;
                                break;
                            }
                        }

                        /* print the file name or space */
                        ConPrintf(StdOut, L"%s ", DisplayName);

                        /* attempt to map the SID to a user name */
                        if (AceIndex == 0)
                        {
                            size_t i = 0;

                            /* overwrite the full file name with spaces so we
                               only print the file name once */
                            while (DisplayName[i] != _T('\0'))
                                DisplayName[i++] = _T(' ');
                        }

                        /* print the domain and/or user if possible, or the SID string */
                        if (Name != NULL && Domain[0] != _T('\0'))
                        {
                            ConPrintf(StdOut, L"%s\\%s:", Domain, Name);
                            IndentAccess = _tcslen(Domain) + _tcslen(Name);
                        }
                        else
                        {
                            LPTSTR DisplayString = (Name != NULL ? Name : SidString);

                            ConPrintf(StdOut, L"%s:", DisplayString);
                            IndentAccess = _tcslen(DisplayString);
                        }

                        /* print the ACE Flags */
                        if (Ace->Header.AceFlags & OBJECT_INHERIT_ACE)
                        {
                            IndentAccess += (size_t)ConResPuts(StdOut, IDS_ABBR_OI);
                        }
                        if (Ace->Header.AceFlags & CONTAINER_INHERIT_ACE)
                        {
                            IndentAccess += (size_t)ConResPuts(StdOut, IDS_ABBR_CI);
                        }
                        if (Ace->Header.AceFlags & INHERIT_ONLY_ACE)
                        {
                            IndentAccess += (size_t)ConResPuts(StdOut, IDS_ABBR_IO);
                        }

                        IndentAccess += 2;

                        /* print the access rights */
                        MapGenericMask(&AccessMask,
                                       &FileGenericMapping);
                        if (Ace->Header.AceType == ACCESS_DENIED_ACE_TYPE)
                        {
                            if (AccessMask == FILE_ALL_ACCESS)
                            {
                                ConResPuts(StdOut, IDS_ABBR_NONE);
                            }
                            else
                            {
                                ConResPuts(StdOut, IDS_DENY);
                                goto PrintSpecialAccess;
                            }
                        }
                        else
                        {
                            if (AccessMask == 0)
                            {
                                ConResPuts(StdOut, IDS_ABBR_NONE);
                            }
                            else if (AccessMask == FILE_ALL_ACCESS)
                            {
                                ConResPuts(StdOut, IDS_ABBR_FULL);
                            }
                            else if (!(Ace->Mask & (GENERIC_READ | GENERIC_EXECUTE)) &&
                                     AccessMask == (FILE_GENERIC_READ | FILE_EXECUTE))
                            {
                                ConResPuts(StdOut, IDS_ABBR_READ);
                            }
                            else if (AccessMask == (FILE_GENERIC_READ | FILE_GENERIC_WRITE | FILE_EXECUTE | DELETE))
                            {
                                ConResPuts(StdOut, IDS_ABBR_CHANGE);
                            }
                            else if (AccessMask == FILE_GENERIC_WRITE)
                            {
                                ConResPuts(StdOut, IDS_ABBR_WRITE);
                            }
                            else
                            {
                                DWORD x;
                                static const struct
                                {
                                    DWORD Access;
                                    UINT uID;
                                }
                                AccessRights[] =
                                {
                                    {FILE_WRITE_ATTRIBUTES, IDS_FILE_WRITE_ATTRIBUTES},
                                    {FILE_READ_ATTRIBUTES, IDS_FILE_READ_ATTRIBUTES},
                                    {FILE_DELETE_CHILD, IDS_FILE_DELETE_CHILD},
                                    {FILE_EXECUTE, IDS_FILE_EXECUTE},
                                    {FILE_WRITE_EA, IDS_FILE_WRITE_EA},
                                    {FILE_READ_EA, IDS_FILE_READ_EA},
                                    {FILE_APPEND_DATA, IDS_FILE_APPEND_DATA},
                                    {FILE_WRITE_DATA, IDS_FILE_WRITE_DATA},
                                    {FILE_READ_DATA, IDS_FILE_READ_DATA},
                                    {FILE_GENERIC_EXECUTE, IDS_FILE_GENERIC_EXECUTE},
                                    {FILE_GENERIC_WRITE, IDS_FILE_GENERIC_WRITE},
                                    {FILE_GENERIC_READ, IDS_FILE_GENERIC_READ},
                                    {GENERIC_ALL, IDS_GENERIC_ALL},
                                    {GENERIC_EXECUTE, IDS_GENERIC_EXECUTE},
                                    {GENERIC_WRITE, IDS_GENERIC_WRITE},
                                    {GENERIC_READ, IDS_GENERIC_READ},
                                    {MAXIMUM_ALLOWED, IDS_MAXIMUM_ALLOWED},
                                    {ACCESS_SYSTEM_SECURITY, IDS_ACCESS_SYSTEM_SECURITY},
                                    {SPECIFIC_RIGHTS_ALL, IDS_SPECIFIC_RIGHTS_ALL},
                                    {STANDARD_RIGHTS_REQUIRED, IDS_STANDARD_RIGHTS_REQUIRED},
                                    {SYNCHRONIZE, IDS_SYNCHRONIZE},
                                    {WRITE_OWNER, IDS_WRITE_OWNER},
                                    {WRITE_DAC, IDS_WRITE_DAC},
                                    {READ_CONTROL, IDS_READ_CONTROL},
                                    {DELETE, IDS_DELETE},
                                    {STANDARD_RIGHTS_ALL, IDS_STANDARD_RIGHTS_ALL},
                                };

                                ConResPuts(StdOut, IDS_ALLOW);

PrintSpecialAccess:
                                ConResPuts(StdOut, IDS_SPECIAL_ACCESS);

                                /* print the special access rights */
                                x = ARRAYSIZE(AccessRights);
                                while (x-- != 0)
                                {
                                    if ((Ace->Mask & AccessRights[x].Access) == AccessRights[x].Access)
                                    {
                                        ConPrintf(StdOut, L"\n%s ", DisplayName);
                                        ConPrintf(StdOut, L"%*s", IndentAccess, L"");
                                        ConResPuts(StdOut, AccessRights[x].uID);
                                    }
                                }

                                ConPuts(StdOut, L"\n");
                            }
                        }

                        ConPuts(StdOut, L"\n");

                        /* free up all resources */
                        if (Name != NULL)
                        {
                            HeapFree(GetProcessHeap(),
                                     0,
                                     Name);
                        }

                        if (SidString != NULL)
                        {
                            LocalFree((HLOCAL)SidString);
                        }

                        AceIndex++;
                    }

                    if (!Error)
                        Ret = TRUE;
                }
                else if (!DaclPresent)
                {
                    SetLastError(ERROR_NO_SECURITY_ON_OBJECT);
                }
                else
                {
                    Ret = TRUE;
                }
            }
        }

        HeapFree(GetProcessHeap(),
                 0,
                 SecurityDescriptor);
    }
    else
    {
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
    }

    return Ret;
}

static BOOL
PrintFileDacl(IN LPTSTR FilePath,
              IN LPTSTR FileName)
{
    SIZE_T Length;
    TCHAR FullFileName[MAX_PATH + 1];

    Length = _tcslen(FilePath) + _tcslen(FileName);
    if (Length > MAX_PATH)
    {
        /* file name too long */
        SetLastError(ERROR_FILE_NOT_FOUND);
        return FALSE;
    }

    StringCchCopy(FullFileName, ARRAYSIZE(FullFileName), FilePath);
    StringCchCat(FullFileName, ARRAYSIZE(FullFileName), FileName);
    return PrintDaclOfPath(FullFileName);
}

/* Add a backslash at the end of a path string if necessary.
 * Returns FALSE if the separator does not fit (the path was left as is). */
static BOOL
AddBackslash(LPTSTR FilePath, SIZE_T cchPath)
{
    /* Find the last backslash. If there is none, or if it doesn't
     * terminate the string, then append a backslash. */
    LPTSTR pch = _tcsrchr(FilePath, _T('\\'));
    if (!pch || *(pch+1))
        return SUCCEEDED(StringCchCat(FilePath, cchPath, _T("\\")));
    return TRUE;
}

static BOOL
GetPathOfFile(LPTSTR FilePath, LPCTSTR pszFiles)
{
    TCHAR FullPath[MAX_PATH];
    LPTSTR pch;
    DWORD attrs;

    _tcsncpy(FilePath, pszFiles, MAX_PATH);
    pch = _tcsrchr(FilePath, _T('\\'));
    if (pch != NULL)
    {
        *pch = 0;
        if (pch == FilePath + 2 && FilePath[1] == _T(':'))
        {
            /* a bare drive letter names the volume root; asking
             * GetFullPathName for it would return the drive's current
             * directory instead */
            StringCchCat(FilePath, MAX_PATH, _T("\\"));
        }
        else
        {
            if (!GetFullPathName(FilePath, MAX_PATH, FullPath, NULL))
            {
                PrintError(GetLastError());
                return FALSE;
            }
            _tcsncpy(FilePath, FullPath, MAX_PATH);
        }

        attrs = GetFileAttributes(FilePath);
        if (attrs == 0xFFFFFFFF || !(attrs & FILE_ATTRIBUTE_DIRECTORY))
        {
            PrintError(ERROR_DIRECTORY);
            return FALSE;
        }
    }
    else if (!GetCurrentDirectory(MAX_PATH, FilePath))
    {
        PrintError(GetLastError());
        return FALSE;
    }

    if (!AddBackslash(FilePath, MAX_PATH))
    {
        PrintError(ERROR_FILENAME_EXCED_RANGE);
        return FALSE;
    }
    return TRUE;
}

static BOOL
PrintDaclsRecursive(LPCTSTR pszDir)
{
    TCHAR SearchPath[MAX_PATH];
    WIN32_FIND_DATA FindData;
    HANDLE hFind;
    DWORD LastError;
    BOOL Ret = TRUE;

    if (_tcslen(pszDir) + 3 > MAX_PATH)
    {
        SetLastError(ERROR_FILENAME_EXCED_RANGE);
        return FALSE;
    }
    StringCchCopy(SearchPath, ARRAYSIZE(SearchPath), pszDir);
    if (!AddBackslash(SearchPath, ARRAYSIZE(SearchPath)))
    {
        SetLastError(ERROR_FILENAME_EXCED_RANGE);
        return FALSE;
    }
    StringCchCat(SearchPath, ARRAYSIZE(SearchPath), _T("*"));

    hFind = FindFirstFile(SearchPath, &FindData);
    if (hFind == INVALID_HANDLE_VALUE)
    {
        PrintError(GetLastError());
        return FALSE;
    }

    do
    {
        TCHAR ChildPath[MAX_PATH];

        if (_tcscmp(FindData.cFileName, _T(".")) == 0 ||
            _tcscmp(FindData.cFileName, _T("..")) == 0)
            continue;

        if (_tcslen(pszDir) + _tcslen(FindData.cFileName) + 2 > MAX_PATH)
            continue;
        StringCchCopy(ChildPath, ARRAYSIZE(ChildPath), pszDir);
        if (!AddBackslash(ChildPath, ARRAYSIZE(ChildPath)))
            continue;
        StringCchCat(ChildPath, ARRAYSIZE(ChildPath), FindData.cFileName);

        if (!PrintDaclOfPath(ChildPath))
        {
            LastError = GetLastError();
            PrintError(LastError);
            if (LastError != ERROR_ACCESS_DENIED || !OptionC)
            {
                SetLastError(LastError);
                Ret = FALSE;
                break;
            }
        }
        else
        {
            ConPuts(StdOut, L"\n");
        }

        if ((FindData.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) &&
            !PrintDaclsRecursive(ChildPath))
        {
            Ret = FALSE;
            break;
        }
    } while (FindNextFile(hFind, &FindData));
    FindClose(hFind);
    return Ret;
}

static BOOL
PrintDaclsOfFiles(LPCTSTR pszFiles)
{
    TCHAR FilePath[MAX_PATH];
    TCHAR FullPath[MAX_PATH];
    WIN32_FIND_DATA FindData;
    HANDLE hFind;
    DWORD LastError, attrs;

    attrs = GetFileAttributes(pszFiles);
    if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) &&
        _tcschr(pszFiles, _T('*')) == NULL && _tcschr(pszFiles, _T('?')) == NULL)
    {
        if (!GetFullPathName(pszFiles, MAX_PATH, FullPath, NULL))
        {
            PrintError(GetLastError());
            return FALSE;
        }
        if (!PrintDaclOfPath(FullPath))
        {
            LastError = GetLastError();
            PrintError(LastError);
            if (LastError != ERROR_ACCESS_DENIED || !OptionC)
            {
                SetLastError(LastError);
                return FALSE;
            }
        }
        else
        {
            ConPuts(StdOut, L"\n");
        }
        if (OptionT)
            return PrintDaclsRecursive(FullPath);
        return TRUE;
    }

    /*
     * get the file path
     */
    if (!GetPathOfFile(FilePath, pszFiles))
        return FALSE;

    /*
     * search for the files
     */
    hFind = FindFirstFile(pszFiles, &FindData);
    if (hFind == INVALID_HANDLE_VALUE)
    {
        PrintError(GetLastError());
        return FALSE;
    }
    do
    {
        if (FindData.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
            continue;

        if (!PrintFileDacl(FilePath, FindData.cFileName))
        {
            LastError = GetLastError();
            PrintError(LastError);
            if (LastError != ERROR_ACCESS_DENIED || !OptionC)
            {
                FindClose(hFind);
                SetLastError(LastError);
                return FALSE;
            }
        }
        else
        {
            ConPuts(StdOut, L"\n");
        }
    } while (FindNextFile(hFind, &FindData));
    LastError = GetLastError();
    FindClose(hFind);

    if (LastError != ERROR_NO_MORE_FILES)
    {
        PrintError(LastError);
        return FALSE;
    }

    if (OptionT)
    {
        hFind = FindFirstFile(_T("*"), &FindData);
        if (hFind == INVALID_HANDLE_VALUE)
            return TRUE;
        do
        {
            TCHAR ChildPath[MAX_PATH];

            if (_tcscmp(FindData.cFileName, _T(".")) == 0 ||
                _tcscmp(FindData.cFileName, _T("..")) == 0 ||
                !(FindData.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
                continue;

            if (_tcslen(FilePath) + _tcslen(FindData.cFileName) + 1 > MAX_PATH)
                continue;
            StringCchCopy(ChildPath, ARRAYSIZE(ChildPath), FilePath);
            StringCchCat(ChildPath, ARRAYSIZE(ChildPath), FindData.cFileName);
            if (!PrintDaclsRecursive(ChildPath))
                return FALSE;
        } while (FindNextFile(hFind, &FindData));
        FindClose(hFind);
    }

    return TRUE;
}

static BOOL
IsDeniedAceType(BYTE AceType)
{
    return AceType == ACCESS_DENIED_ACE_TYPE ||
           AceType == ACCESS_DENIED_OBJECT_ACE_TYPE ||
           AceType == ACCESS_DENIED_CALLBACK_ACE_TYPE ||
           AceType == ACCESS_DENIED_CALLBACK_OBJECT_ACE_TYPE;
}

static BOOL
IsAllowedAceType(BYTE AceType)
{
    return AceType == ACCESS_ALLOWED_ACE_TYPE ||
           AceType == ACCESS_ALLOWED_OBJECT_ACE_TYPE ||
           AceType == ACCESS_ALLOWED_CALLBACK_ACE_TYPE ||
           AceType == ACCESS_ALLOWED_CALLBACK_OBJECT_ACE_TYPE;
}

static DWORD
ModifyPathDacl(LPCTSTR FullPath, BOOL IsDirectory)
{
    PSECURITY_DESCRIPTOR Sd = NULL;
    DWORD SdSize = 0;
    PACL OldDacl = NULL, NewDacl = NULL;
    BOOL DaclPresent = FALSE, DaclDefaulted = FALSE;
    BOOL *KeepAce = NULL;
    PSID *OpSids = NULL;
    PDWORD OpMasks = NULL;
    DWORD AceCount = 0, NewSize = sizeof(ACL), Revision = ACL_REVISION;
    DWORD InheritFlags = (IsDirectory ? (CONTAINER_INHERIT_ACE | OBJECT_INHERIT_ACE) : 0);
    DWORD Err = ERROR_SUCCESS;
    SIZE_T i, j;

    if (AclOpCount == 0)
        return ERROR_SUCCESS;

    OpSids = (PSID *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, AclOpCount * sizeof(PSID));
    OpMasks = (PDWORD)HeapAlloc(GetProcessHeap(), 0, AclOpCount * sizeof(DWORD));
    if (OpSids == NULL || OpMasks == NULL)
    {
        Err = ERROR_NOT_ENOUGH_MEMORY;
        goto Cleanup;
    }

    for (i = 0; i < AclOpCount; i++)
    {
        if (!LookupUserSid(AclOps[i].User, &OpSids[i]))
        {
            Err = GetLastError();
            goto Cleanup;
        }
        if (AclOps[i].Type == AclOpDeny)
            OpMasks[i] = FILE_ALL_ACCESS;
        else if (AclOps[i].Type == AclOpRevoke)
            OpMasks[i] = 0;
        else if (!ParsePermission(AclOps[i].Perm, AclOps[i].Type == AclOpReplace, &OpMasks[i]))
        {
            Err = ERROR_INVALID_PARAMETER;
            goto Cleanup;
        }
    }

    if (!GetFileSecurity(FullPath,
                         DACL_SECURITY_INFORMATION | OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION,
                         NULL, 0, &SdSize) &&
        GetLastError() != ERROR_INSUFFICIENT_BUFFER)
    {
        Err = GetLastError();
        goto Cleanup;
    }

    Sd = (PSECURITY_DESCRIPTOR)HeapAlloc(GetProcessHeap(), 0, SdSize);
    if (Sd == NULL)
    {
        Err = ERROR_NOT_ENOUGH_MEMORY;
        goto Cleanup;
    }

    if (!GetFileSecurity(FullPath,
                         DACL_SECURITY_INFORMATION | OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION,
                         Sd, SdSize, &SdSize) ||
        !GetSecurityDescriptorDacl(Sd, &DaclPresent, &OldDacl, &DaclDefaulted))
    {
        Err = GetLastError();
        goto Cleanup;
    }

    if (DaclPresent && OldDacl != NULL)
    {
        ACL_SIZE_INFORMATION Info;
        if (!GetAclInformation(OldDacl, &Info, sizeof(Info), AclSizeInformation))
        {
            Err = GetLastError();
            goto Cleanup;
        }
        AceCount = Info.AceCount;
        Revision = max(Revision, OldDacl->AclRevision);
        if (OptionE)
            NewSize = Info.AclBytesInUse;
        KeepAce = (BOOL *)HeapAlloc(GetProcessHeap(), 0, max(1, AceCount) * sizeof(BOOL));
        if (KeepAce == NULL)
        {
            Err = ERROR_NOT_ENOUGH_MEMORY;
            goto Cleanup;
        }
        for (j = 0; j < AceCount; j++)
            KeepAce[j] = OptionE;
    }

    for (i = 0; i < AclOpCount; i++)
    {
        if (OptionE)
        {
            for (j = 0; j < AceCount; j++)
            {
                PACE_HEADER Ace;
                PSID AceSid;

                if (!KeepAce[j] || !GetAce(OldDacl, j, (PVOID *)&Ace))
                    continue;
                if (Ace->AceType != ACCESS_ALLOWED_ACE_TYPE && Ace->AceType != ACCESS_DENIED_ACE_TYPE)
                    continue;
                if (AclOps[i].Type == AclOpGrant && Ace->AceType != ACCESS_ALLOWED_ACE_TYPE)
                    continue;
                if (AclOps[i].Type == AclOpDeny && Ace->AceType != ACCESS_DENIED_ACE_TYPE)
                    continue;

                AceSid = (PSID)&((PACCESS_ALLOWED_ACE)Ace)->SidStart;
                if (EqualSid(OpSids[i], AceSid))
                {
                    KeepAce[j] = FALSE;
                    NewSize -= Ace->AceSize;
                }
            }
        }

        if (AclOps[i].Type != AclOpRevoke)
            NewSize += sizeof(ACCESS_ALLOWED_ACE) - sizeof(DWORD) + GetLengthSid(OpSids[i]);
    }

    NewSize = (NewSize + 3) & ~3;
    NewDacl = (PACL)HeapAlloc(GetProcessHeap(), 0, NewSize);
    if (NewDacl == NULL)
    {
        Err = ERROR_NOT_ENOUGH_MEMORY;
        goto Cleanup;
    }
    if (!InitializeAcl(NewDacl, NewSize, Revision))
    {
        Err = GetLastError();
        goto Cleanup;
    }

    for (i = 0; i < AclOpCount; i++)
    {
        if (AclOps[i].Type == AclOpDeny &&
            !AddAccessDeniedAceEx(NewDacl, Revision, InheritFlags, OpMasks[i], OpSids[i]))
        {
            Err = GetLastError();
            goto Cleanup;
        }
    }
    for (j = 0; j < AceCount; j++)
    {
        PACE_HEADER Ace;
        if (KeepAce[j] && GetAce(OldDacl, j, (PVOID *)&Ace) &&
            IsDeniedAceType(Ace->AceType) && !(Ace->AceFlags & INHERITED_ACE) &&
            !AddAce(NewDacl, Revision, MAXDWORD, Ace, Ace->AceSize))
        {
            Err = GetLastError();
            goto Cleanup;
        }
    }

    for (i = 0; i < AclOpCount; i++)
    {
        if ((AclOps[i].Type == AclOpGrant || AclOps[i].Type == AclOpReplace) &&
            !AddAccessAllowedAceEx(NewDacl, Revision, InheritFlags, OpMasks[i], OpSids[i]))
        {
            Err = GetLastError();
            goto Cleanup;
        }
    }
    for (j = 0; j < AceCount; j++)
    {
        PACE_HEADER Ace;
        if (KeepAce[j] && GetAce(OldDacl, j, (PVOID *)&Ace) &&
            IsAllowedAceType(Ace->AceType) && !(Ace->AceFlags & INHERITED_ACE) &&
            !AddAce(NewDacl, Revision, MAXDWORD, Ace, Ace->AceSize))
        {
            Err = GetLastError();
            goto Cleanup;
        }
    }
    for (j = 0; j < AceCount; j++)
    {
        PACE_HEADER Ace;
        if (KeepAce[j] && GetAce(OldDacl, j, (PVOID *)&Ace) &&
            !(Ace->AceFlags & INHERITED_ACE) &&
            !IsDeniedAceType(Ace->AceType) && !IsAllowedAceType(Ace->AceType) &&
            !AddAce(NewDacl, Revision, MAXDWORD, Ace, Ace->AceSize))
        {
            Err = GetLastError();
            goto Cleanup;
        }
    }
    for (j = 0; j < AceCount; j++)
    {
        PACE_HEADER Ace;
        if (KeepAce[j] && GetAce(OldDacl, j, (PVOID *)&Ace) &&
            (Ace->AceFlags & INHERITED_ACE) &&
            !AddAce(NewDacl, Revision, MAXDWORD, Ace, Ace->AceSize))
        {
            Err = GetLastError();
            goto Cleanup;
        }
    }

    {
        SECURITY_DESCRIPTOR AbsSd;
        PSID Owner = NULL, Group = NULL;
        BOOL OwnerDefaulted = FALSE, GroupDefaulted = FALSE;
        WORD Control = 0;
        DWORD ControlSize = sizeof(Control), RelSdSize = 0;
        PSECURITY_DESCRIPTOR RelSd;

        if (!InitializeSecurityDescriptor(&AbsSd, SECURITY_DESCRIPTOR_REVISION) ||
            !GetSecurityDescriptorOwner(Sd, &Owner, &OwnerDefaulted) ||
            !GetSecurityDescriptorGroup(Sd, &Group, &GroupDefaulted) ||
            !GetSecurityDescriptorControl(Sd, &Control, &ControlSize))
        {
            Err = GetLastError();
            goto Cleanup;
        }
        if (Owner != NULL && !SetSecurityDescriptorOwner(&AbsSd, Owner, OwnerDefaulted))
        {
            Err = GetLastError();
            goto Cleanup;
        }
        if (Group != NULL && !SetSecurityDescriptorGroup(&AbsSd, Group, GroupDefaulted))
        {
            Err = GetLastError();
            goto Cleanup;
        }
        SetSecurityDescriptorControl(&AbsSd,
                                      SE_DACL_PROTECTED | SE_DACL_AUTO_INHERITED | SE_DACL_AUTO_INHERIT_REQ,
                                      Control & (SE_DACL_PROTECTED | SE_DACL_AUTO_INHERITED | SE_DACL_AUTO_INHERIT_REQ));
        if (!SetSecurityDescriptorDacl(&AbsSd, TRUE, NewDacl, FALSE))
        {
            Err = GetLastError();
            goto Cleanup;
        }
        if (!MakeSelfRelativeSD(&AbsSd, NULL, &RelSdSize) &&
            GetLastError() != ERROR_INSUFFICIENT_BUFFER)
        {
            Err = GetLastError();
            goto Cleanup;
        }
        RelSd = (PSECURITY_DESCRIPTOR)HeapAlloc(GetProcessHeap(), 0, RelSdSize);
        if (RelSd == NULL)
        {
            Err = ERROR_NOT_ENOUGH_MEMORY;
            goto Cleanup;
        }
        if (!MakeSelfRelativeSD(&AbsSd, RelSd, &RelSdSize))
            Err = GetLastError();
        else if (!SetFileSecurity(FullPath, DACL_SECURITY_INFORMATION, RelSd))
            Err = GetLastError();
        HeapFree(GetProcessHeap(), 0, RelSd);
    }

Cleanup:
    if (NewDacl != NULL)
        HeapFree(GetProcessHeap(), 0, NewDacl);
    if (KeepAce != NULL)
        HeapFree(GetProcessHeap(), 0, KeepAce);
    if (Sd != NULL)
        HeapFree(GetProcessHeap(), 0, Sd);
    if (OpSids != NULL)
    {
        for (i = 0; i < AclOpCount; i++)
        {
            if (OpSids[i] != NULL)
                HeapFree(GetProcessHeap(), 0, OpSids[i]);
        }
        HeapFree(GetProcessHeap(), 0, OpSids);
    }
    if (OpMasks != NULL)
        HeapFree(GetProcessHeap(), 0, OpMasks);
    return Err;
}

static DWORD
ChangeDaclsInDir(LPCTSTR pszDir, LPCTSTR pszPattern)
{
    TCHAR SearchPath[MAX_PATH];
    WIN32_FIND_DATA FindData;
    HANDLE hFind;
    DWORD Error, Result = ERROR_SUCCESS;
    BOOL bAll = (_tcscmp(pszPattern, _T("*")) == 0 || _tcscmp(pszPattern, _T("*.*")) == 0);

    if (_tcslen(pszDir) + _tcslen(pszPattern) + 2 > MAX_PATH)
        return ERROR_FILENAME_EXCED_RANGE;
    StringCchCopy(SearchPath, ARRAYSIZE(SearchPath), pszDir);
    if (!AddBackslash(SearchPath, ARRAYSIZE(SearchPath)))
        return ERROR_FILENAME_EXCED_RANGE;
    StringCchCat(SearchPath, ARRAYSIZE(SearchPath), pszPattern);

    hFind = FindFirstFile(SearchPath, &FindData);
    if (hFind == INVALID_HANDLE_VALUE)
        return GetLastError();

    do
    {
        TCHAR ChildPath[MAX_PATH];

        if (_tcscmp(FindData.cFileName, _T(".")) == 0 ||
            _tcscmp(FindData.cFileName, _T("..")) == 0)
            continue;

        if (_tcslen(pszDir) + _tcslen(FindData.cFileName) + 2 > MAX_PATH)
            continue;
        StringCchCopy(ChildPath, ARRAYSIZE(ChildPath), pszDir);
        if (!AddBackslash(ChildPath, ARRAYSIZE(ChildPath)))
            continue;
        StringCchCat(ChildPath, ARRAYSIZE(ChildPath), FindData.cFileName);

        if (FindData.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
        {
            if (!OptionT)
                continue;
            if (bAll)
            {
                Error = ModifyPathDacl(ChildPath, TRUE);
                if (Error != ERROR_SUCCESS)
                {
                    PrintError(Error);
                    Result = Error;
                    if (!OptionC)
                        break;
                }
            }
            Error = ChangeDaclsInDir(ChildPath, pszPattern);
            if (Error != ERROR_SUCCESS)
            {
                Result = Error;
                if (!OptionC)
                    break;
            }
        }
        else
        {
            Error = ModifyPathDacl(ChildPath, FALSE);
            if (Error != ERROR_SUCCESS)
            {
                PrintError(Error);
                Result = Error;
                if (!OptionC)
                    break;
            }
        }
    } while (FindNextFile(hFind, &FindData));
    FindClose(hFind);
    return Result;
}

static DWORD
ChangeACLsOfFiles(LPCTSTR pszFiles)
{
    TCHAR FilePath[MAX_PATH];
    TCHAR FullPath[MAX_PATH];
    LPCTSTR Pattern;
    DWORD attrs, Error;

    attrs = GetFileAttributes(pszFiles);
    if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) &&
        _tcschr(pszFiles, _T('*')) == NULL && _tcschr(pszFiles, _T('?')) == NULL)
    {
        if (!GetFullPathName(pszFiles, MAX_PATH, FullPath, NULL))
            return GetLastError();
        Error = ModifyPathDacl(FullPath, TRUE);
        if (Error != ERROR_SUCCESS)
        {
            PrintError(Error);
            if (!OptionC)
                return Error;
        }
        if (OptionT)
            return ChangeDaclsInDir(FullPath, _T("*"));
        return Error;
    }

    if (!GetPathOfFile(FilePath, pszFiles))
        return GetLastError();

    Pattern = _tcsrchr(pszFiles, _T('\\'));
    Pattern = (Pattern != NULL ? Pattern + 1 : pszFiles);
    return ChangeDaclsInDir(FilePath, Pattern);
}

int _tmain(int argc, const TCHAR *argv[])
{
    INT i;
    DWORD Error = ERROR_SUCCESS;
    BOOL InvalidParameter = FALSE, HasRevoke = FALSE;

    /* Initialize the Console Standard Streams */
    ConInitStdStreams();

    if (argc <= 1)
    {
        ConResPuts(StdOut, IDS_HELP);
        return 0;
    }

    // FIXME: Convert to proper parsing, with support for /?

    /*
     * parse command line options
     */
    for (i = 2; i < argc; i++)
    {
        if (_tcsicmp(argv[i], _T("/T")) == 0)
        {
            OptionT = TRUE;
        }
        else if (_tcsicmp(argv[i], _T("/E")) == 0)
        {
            OptionE = TRUE;
        }
        else if (_tcsicmp(argv[i], _T("/C")) == 0)
        {
            OptionC = TRUE;
        }
        else if (_tcsicmp(argv[i], _T("/G")) == 0 ||
                 _tcsicmp(argv[i], _T("/P")) == 0)
        {
            ACL_OP_TYPE Type = (_tcsicmp(argv[i], _T("/G")) == 0 ? AclOpGrant : AclOpReplace);
            INT First = i + 1;

            while (i + 1 < argc && argv[i + 1][0] != _T('/'))
            {
                LPCTSTR User;
                TCHAR Perm;
                DWORD Mask;

                User = DupUserAndPerm(argv[++i], &Perm);
                if (User == NULL || !ParsePermission(Perm, Type == AclOpReplace, &Mask))
                {
                    if (User != NULL)
                        HeapFree(GetProcessHeap(), 0, (LPVOID)User);
                    InvalidParameter = TRUE;
                    break;
                }
                if (!AddAclOp(Type, User, Perm))
                {
                    HeapFree(GetProcessHeap(), 0, (LPVOID)User);
                    PrintError(ERROR_NOT_ENOUGH_MEMORY);
                    Error = ERROR_NOT_ENOUGH_MEMORY;
                    goto Exit;
                }
            }
            if (InvalidParameter || i == First - 1)
            {
                InvalidParameter = TRUE;
                break;
            }
        }
        else if (_tcsicmp(argv[i], _T("/R")) == 0 ||
                 _tcsicmp(argv[i], _T("/D")) == 0)
        {
            ACL_OP_TYPE Type = (_tcsicmp(argv[i], _T("/R")) == 0 ? AclOpRevoke : AclOpDeny);
            INT First = i + 1;

            if (Type == AclOpRevoke)
                HasRevoke = TRUE;
            while (i + 1 < argc && argv[i + 1][0] != _T('/'))
            {
                LPCTSTR User = argv[++i];
                if (_tcslen(User) == 0)
                {
                    InvalidParameter = TRUE;
                    break;
                }
                if (!AddAclOp(Type, User, 0))
                {
                    PrintError(ERROR_NOT_ENOUGH_MEMORY);
                    Error = ERROR_NOT_ENOUGH_MEMORY;
                    goto Exit;
                }
            }
            if (InvalidParameter || i == First - 1)
            {
                InvalidParameter = TRUE;
                break;
            }
        }
        else
        {
            InvalidParameter = TRUE;
            break;
        }
    }

    /* /R is only valid with /E */
    if (HasRevoke && !OptionE)
        InvalidParameter = TRUE;

    if (InvalidParameter)
    {
        PrintError(ERROR_INVALID_PARAMETER);
        ConResPuts(StdOut, IDS_HELP);
        Error = ERROR_INVALID_PARAMETER;
        goto Exit;
    }

    if (!PrintDaclsOfFiles(argv[1]))
    {
        Error = GetLastError();
        goto Exit;
    }

    if (AclOpCount > 0)
    {
        if (!OptionE && !ConfirmReplaceDacl())
        {
            Error = ERROR_SUCCESS;
            goto Exit;
        }
        Error = ChangeACLsOfFiles(argv[1]);
    }

Exit:
    for (i = 0; i < (INT)AclOpCount; i++)
    {
        if (AclOps[i].Type == AclOpGrant || AclOps[i].Type == AclOpReplace)
            HeapFree(GetProcessHeap(), 0, (LPVOID)AclOps[i].User);
    }
    if (AclOps != NULL)
        HeapFree(GetProcessHeap(), 0, AclOps);

    return (INT)Error;
}
