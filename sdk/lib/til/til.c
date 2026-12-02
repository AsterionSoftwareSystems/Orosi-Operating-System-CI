/*
 * PROJECT:     LiberNT trusted image list
 * LICENSE:     GPL-2.0+ (https://spdx.org/licenses/GPL-2.0+)
 * PURPOSE:     The protected list of system images that may be trusted without a prompt
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include <stdarg.h>
#include <string.h>
#include <wchar.h>

#define WIN32_NO_STATUS
#define _INC_WINDOWS
#define COM_NO_WINDOWS_H
#include <windef.h>
#include <winbase.h>
#include <winreg.h>
#include <winver.h>
#include <aclapi.h>
#include <sddl.h>
#include <bcrypt.h>
#include <strsafe.h>

#define NTOS_MODE_USER
#include <ndk/rtlfuncs.h>

#define NDEBUG
#include <debug.h>

#include "til.h"
#include "tildeny.h"

/* Owned by SYSTEM, written by SYSTEM only; administrators may read it */
#define TIL_SDDL L"O:SYG:SYD:P(A;CI;KA;;;SY)(A;CI;KR;;;BA)"

#define TIL_WRITE_RIGHTS (KEY_SET_VALUE | KEY_CREATE_SUB_KEY | KEY_CREATE_LINK | DELETE | WRITE_DAC | \
                          WRITE_OWNER | GENERIC_WRITE | GENERIC_ALL)

#define TIL_READ_CHUNK      (64 * 1024)
#define TIL_MAX_IMAGE_SIZE  (512 * 1024 * 1024)

/* Anything but SYSTEM-owned, protected and SYSTEM-only for writes makes the whole list untrusted */
static
BOOL
IsProtectedKey(
    _In_ HKEY hKey)
{
    PSECURITY_DESCRIPTOR Descriptor = NULL;
    SECURITY_DESCRIPTOR_CONTROL Control;
    ACL_SIZE_INFORMATION AclInfo;
    PACCESS_ALLOWED_ACE Ace;
    PSID Owner = NULL;
    PACL Dacl = NULL;
    DWORD Revision, i;
    BOOL Protected = FALSE;

    if (GetSecurityInfo(hKey, SE_REGISTRY_KEY, OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION,
                        &Owner, NULL, &Dacl, NULL, &Descriptor) != ERROR_SUCCESS)
    {
        return FALSE;
    }
    if (Owner == NULL || !IsWellKnownSid(Owner, WinLocalSystemSid) || Dacl == NULL ||
        !GetSecurityDescriptorControl(Descriptor, &Control, &Revision) || !(Control & SE_DACL_PROTECTED) ||
        !GetAclInformation(Dacl, &AclInfo, sizeof(AclInfo), AclSizeInformation))
    {
        goto done;
    }
    for (i = 0; i < AclInfo.AceCount; i++)
    {
        if (!GetAce(Dacl, i, (PVOID *)&Ace))
            goto done;
        if (Ace->Header.AceType == ACCESS_DENIED_ACE_TYPE)
            continue;
        if (Ace->Header.AceType != ACCESS_ALLOWED_ACE_TYPE)
            goto done;
        if ((Ace->Mask & TIL_WRITE_RIGHTS) && !IsWellKnownSid((PSID)&Ace->SidStart, WinLocalSystemSid))
            goto done;
    }
    Protected = TRUE;

done:
    LocalFree(Descriptor);
    return Protected;
}

/* Opened without following links; a link key is never part of the list */
static
DWORD
OpenListKey(
    _In_ HKEY hParent,
    _In_ PCWSTR SubKey,
    _In_ REGSAM Access,
    _Out_ PHKEY phKey)
{
    DWORD dwError, Type, Size = 0;

    dwError = RegOpenKeyExW(hParent, SubKey, REG_OPTION_OPEN_LINK, Access, phKey);
    if (dwError != ERROR_SUCCESS)
        return dwError;
    if (RegQueryValueExW(*phKey, L"SymbolicLinkValue", NULL, &Type, NULL, &Size) == ERROR_SUCCESS)
    {
        RegCloseKey(*phKey);
        *phKey = NULL;
        return ERROR_INVALID_SECURITY_DESCR;
    }
    return ERROR_SUCCESS;
}

static
BOOL
IsValidName(
    _In_ PCWSTR Name)
{
    SIZE_T Length = wcslen(Name), i;

    if (Length == 0 || Length > TIL_MAX_NAME)
        return FALSE;
    for (i = 0; i < Length; i++)
    {
        if (!((Name[i] >= L'A' && Name[i] <= L'Z') || (Name[i] >= L'a' && Name[i] <= L'z') ||
              (Name[i] >= L'0' && Name[i] <= L'9') || Name[i] == L'.' || Name[i] == L'_' || Name[i] == L'-'))
        {
            return FALSE;
        }
    }
    return TRUE;
}

static
BOOL
ExpandListedPath(
    _In_ PCWSTR Path,
    _Out_writes_(Chars) PWSTR Expanded,
    _In_ DWORD Chars)
{
    DWORD Length = ExpandEnvironmentStringsW(Path, Expanded, Chars);

    /* Only an absolute path on a drive letter; nothing left unexpanded */
    return Length != 0 && Length <= Chars && Expanded[0] != UNICODE_NULL && Expanded[1] == L':' &&
           Expanded[2] == L'\\' && wcschr(Expanded, L'%') == NULL;
}

static
BOOL
ReadDword(
    _In_ HKEY hKey,
    _In_ PCWSTR Name,
    _Out_ PDWORD Value)
{
    DWORD Size = sizeof(*Value), Type;

    *Value = 0;
    return RegQueryValueExW(hKey, Name, NULL, &Type, (LPBYTE)Value, &Size) == ERROR_SUCCESS &&
           Type == REG_DWORD && Size == sizeof(*Value);
}

static
BOOL
ArgumentsAllowed(
    _In_ HKEY hEntry,
    _In_ DWORD Rule,
    _In_opt_ PCWSTR Arguments)
{
    WCHAR Allowed[1024];
    DWORD Size = sizeof(Allowed) - 2 * sizeof(WCHAR), Type;
    SIZE_T Length;
    PCWSTR Item;

    if (Arguments == NULL)
        Arguments = L"";
    while (*Arguments == L' ' || *Arguments == L'\t')
        Arguments++;
    Length = wcslen(Arguments);
    while (Length > 0 && (Arguments[Length - 1] == L' ' || Arguments[Length - 1] == L'\t'))
        Length--;

    switch (Rule)
    {
        case TIL_ARGS_NONE:
            return Length == 0;

        case TIL_ARGS_ANY:
            /* Only with the reference of the audit that allows it */
            Size = 0;
            return RegQueryValueExW(hEntry, L"Audit", NULL, &Type, NULL, &Size) == ERROR_SUCCESS &&
                   Type == REG_SZ && Size > sizeof(WCHAR);

        case TIL_ARGS_LISTED:
            ZeroMemory(Allowed, sizeof(Allowed));
            if (RegQueryValueExW(hEntry, L"Arguments", NULL, &Type, (LPBYTE)Allowed, &Size) != ERROR_SUCCESS ||
                Type != REG_MULTI_SZ)
            {
                return FALSE;
            }
            for (Item = Allowed; *Item != UNICODE_NULL; Item += wcslen(Item) + 1)
            {
                if (wcslen(Item) == Length && wcsncmp(Item, Arguments, Length) == 0)
                    return TRUE;
            }
            return FALSE;
    }
    return FALSE;
}

/* The content of the file behind this handle; the caller holds it without write sharing */
DWORD
TilHashFile(
    _In_ HANDLE hFile,
    _Out_writes_bytes_(TIL_HASH_SIZE) PBYTE Hash)
{
    BCRYPT_ALG_HANDLE hAlgorithm = NULL;
    BCRYPT_HASH_HANDLE hHash = NULL;
    OVERLAPPED Overlapped;
    LARGE_INTEGER Size, Offset;
    NTSTATUS Status;
    PBYTE Buffer;
    DWORD Read = 0, dwError = ERROR_SUCCESS;

    if (!GetFileSizeEx(hFile, &Size))
        return GetLastError();
    if (Size.QuadPart > TIL_MAX_IMAGE_SIZE)
        return ERROR_FILE_TOO_LARGE;
    Buffer = HeapAlloc(GetProcessHeap(), 0, TIL_READ_CHUNK);
    if (Buffer == NULL)
        return ERROR_NOT_ENOUGH_MEMORY;

    Status = BCryptOpenAlgorithmProvider(&hAlgorithm, BCRYPT_SHA256_ALGORITHM, NULL, 0);
    if (BCRYPT_SUCCESS(Status))
        Status = BCryptCreateHash(hAlgorithm, &hHash, NULL, 0, NULL, 0, 0);
    for (Offset.QuadPart = 0; BCRYPT_SUCCESS(Status) && Offset.QuadPart < Size.QuadPart; Offset.QuadPart += Read)
    {
        ZeroMemory(&Overlapped, sizeof(Overlapped));
        Overlapped.Offset = Offset.LowPart;
        Overlapped.OffsetHigh = (DWORD)Offset.HighPart;
        if (!ReadFile(hFile, Buffer, TIL_READ_CHUNK, &Read, &Overlapped))
        {
            dwError = GetLastError();
            break;
        }
        if (Read == 0)
        {
            dwError = ERROR_HANDLE_EOF;
            break;
        }
        Status = BCryptHashData(hHash, Buffer, Read, 0);
    }
    if (dwError == ERROR_SUCCESS && BCRYPT_SUCCESS(Status))
        Status = BCryptFinishHash(hHash, Hash, TIL_HASH_SIZE, 0);
    if (dwError == ERROR_SUCCESS && !BCRYPT_SUCCESS(Status))
        dwError = RtlNtStatusToDosError(Status);

    if (hHash != NULL)
        BCryptDestroyHash(hHash);
    if (hAlgorithm != NULL)
        BCryptCloseAlgorithmProvider(hAlgorithm, 0);
    HeapFree(GetProcessHeap(), 0, Buffer);
    return dwError;
}

static
BOOL
IsDeniedByVersionNames(
    _In_ PCWSTR Path);

static
VOID
RemoveApprovalsOf(
    _In_ PCWSTR Component,
    _In_ PCWSTR Owner);

/* One entry: listed path, role, argument rule, then the content hash, in that order */
static
BOOL
EntryMatches(
    _In_ HKEY hEntry,
    _In_ HANDLE hFile,
    _In_ PCWSTR FinalPath,
    _In_opt_ PCWSTR Arguments,
    _In_ DWORD Role,
    _Inout_updates_bytes_(TIL_HASH_SIZE) PBYTE FileHash,
    _Inout_ PBOOL Hashed)
{
    WCHAR Path[MAX_PATH + 1], Expanded[MAX_PATH];
    BYTE ListedHash[TIL_HASH_SIZE];
    DWORD Size = sizeof(Path) - sizeof(WCHAR), Type, Roles, Rule;

    ZeroMemory(Path, sizeof(Path));
    if (RegQueryValueExW(hEntry, L"Path", NULL, &Type, (LPBYTE)Path, &Size) != ERROR_SUCCESS ||
        (Type != REG_EXPAND_SZ && Type != REG_SZ) ||
        !ExpandListedPath(Path, Expanded, _countof(Expanded)) ||
        _wcsicmp(Expanded, FinalPath) != 0)
    {
        return FALSE;
    }
    /* uiAccess trusts the image, not the command line: the argument rule governs auto-elevation only */
    if (!ReadDword(hEntry, L"Roles", &Roles) || (Roles & Role) != Role ||
        !ReadDword(hEntry, L"ArgumentRule", &Rule) ||
        (Role != TIL_ROLE_UI_ACCESS && !ArgumentsAllowed(hEntry, Rule, Arguments)))
    {
        return FALSE;
    }
    /* An entry written before the denylist, or by hand, still never approves these */
    if ((Role & (TIL_ROLE_AUTO_ELEVATE | TIL_ROLE_UI_ACCESS)) && TilIsDeniedAutoElevateImage(FinalPath))
    {
        DPRINT1("%S is on the built-in denylist; its entry is not used\n", FinalPath);
        return FALSE;
    }
    Size = 0;
    if ((Role & TIL_ROLE_COM_AUTO_APPROVE) &&
        (RegQueryValueExW(hEntry, L"Audit", NULL, &Type, NULL, &Size) != ERROR_SUCCESS || Type != REG_SZ ||
         Size <= sizeof(WCHAR)))
    {
        return FALSE;
    }
    Size = sizeof(ListedHash);
    if (RegQueryValueExW(hEntry, L"Sha256", NULL, &Type, ListedHash, &Size) != ERROR_SUCCESS ||
        Type != REG_BINARY || Size != sizeof(ListedHash))
    {
        return FALSE;
    }
    if (!*Hashed)
    {
        if (TilHashFile(hFile, FileHash) != ERROR_SUCCESS)
            return FALSE;
        *Hashed = TRUE;
    }
    if (memcmp(ListedHash, FileHash, TIL_HASH_SIZE) != 0)
        return FALSE;
    /* A renamed interpreter listed before the write-time check */
    if ((Role & (TIL_ROLE_AUTO_ELEVATE | TIL_ROLE_UI_ACCESS)) && IsDeniedByVersionNames(FinalPath))
    {
        DPRINT1("%S has a denylisted version name; its entry is not used\n", FinalPath);
        return FALSE;
    }
    return TRUE;
}

/* Listed only on an exact path, role, argument and content match in a protected list. A list
 * that fails its protection check counts as empty, so the caller falls back to its prompt. */
DWORD
TilCheckImage(
    _In_ HANDLE hFile,
    _In_ PCWSTR FinalPath,
    _In_opt_ PCWSTR Arguments,
    _In_ DWORD Role,
    _Out_ PBOOL Listed)
{
    WCHAR Name[TIL_MAX_NAME + 1];
    BYTE FileHash[TIL_HASH_SIZE];
    HKEY hList = NULL, hEntry;
    DWORD Index, Chars, dwError;
    BOOL Hashed = FALSE;

    *Listed = FALSE;
    /* A COM approval is per class: TilCheckComApproval */
    if (Role == 0 || (Role & ~(TIL_ROLE_AUTO_ELEVATE | TIL_ROLE_UI_ACCESS)) != 0)
        return ERROR_INVALID_PARAMETER;

    dwError = OpenListKey(HKEY_LOCAL_MACHINE, TIL_KEY, KEY_READ, &hList);
    if (dwError == ERROR_FILE_NOT_FOUND)
        return ERROR_SUCCESS;
    if (dwError != ERROR_SUCCESS)
        return dwError;
    if (!IsProtectedKey(hList))
    {
        DPRINT1("The trusted image list is not protected; it is ignored\n");
        RegCloseKey(hList);
        return ERROR_INVALID_SECURITY_DESCR;
    }

    for (Index = 0; !*Listed; Index++)
    {
        Chars = _countof(Name);
        dwError = RegEnumKeyExW(hList, Index, Name, &Chars, NULL, NULL, NULL, NULL);
        if (dwError == ERROR_NO_MORE_ITEMS)
        {
            dwError = ERROR_SUCCESS;
            break;
        }
        if (dwError == ERROR_SUCCESS)
            dwError = OpenListKey(hList, Name, KEY_READ, &hEntry);
        if (dwError != ERROR_SUCCESS)
            break;
        if (!IsProtectedKey(hEntry))
        {
            DPRINT1("Trusted image entry %S is not protected; the list is ignored\n", Name);
            dwError = ERROR_INVALID_SECURITY_DESCR;
        }
        else if (EntryMatches(hEntry, hFile, FinalPath, Arguments, Role, FileHash, &Hashed))
        {
            *Listed = TRUE;
        }
        RegCloseKey(hEntry);
        if (dwError != ERROR_SUCCESS)
            break;
    }
    RegCloseKey(hList);
    if (dwError != ERROR_SUCCESS)
        *Listed = FALSE;
    return dwError;
}

static
DWORD
CreateProtectedKey(
    _In_ HKEY hParent,
    _In_ PCWSTR SubKey,
    _Out_ PHKEY phKey)
{
    SECURITY_ATTRIBUTES Attributes = { sizeof(Attributes), NULL, FALSE };
    DWORD Disposition, dwError;

    *phKey = NULL;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(TIL_SDDL, SDDL_REVISION_1,
                                                             &Attributes.lpSecurityDescriptor, NULL))
    {
        return GetLastError();
    }
    dwError = RegCreateKeyExW(hParent, SubKey, 0, NULL, REG_OPTION_NON_VOLATILE, KEY_READ | KEY_WRITE,
                              &Attributes, phKey, &Disposition);
    LocalFree(Attributes.lpSecurityDescriptor);
    /* An existing key keeps its own descriptor: it must already be ours */
    if (dwError == ERROR_SUCCESS && !IsProtectedKey(*phKey))
    {
        RegCloseKey(*phKey);
        *phKey = NULL;
        dwError = ERROR_INVALID_SECURITY_DESCR;
    }
    return dwError;
}

/* NT SERVICE\TrustedInstaller, where present */
#define TIL_TRUSTED_INSTALLER_SID L"S-1-5-80-956008885-3418522649-1831038044-1853292631-2271478464"

/* Rights on a directory that let someone plant a file in it or put another directory in its place */
#define TIL_DIR_PLANT_RIGHTS   (FILE_ADD_FILE | FILE_ADD_SUBDIRECTORY | FILE_DELETE_CHILD | FILE_WRITE_EA)
#define TIL_DIR_REPLACE_RIGHTS (FILE_DELETE_CHILD | DELETE | WRITE_DAC | WRITE_OWNER | GENERIC_WRITE | GENERIC_ALL)

static
BOOL
IsAdministrativeSid(
    _In_ PSID Sid)
{
    PSID TrustedInstaller = NULL;
    BOOL Trusted;

    if (IsWellKnownSid(Sid, WinLocalSystemSid) || IsWellKnownSid(Sid, WinBuiltinAdministratorsSid))
        return TRUE;
    if (!ConvertStringSidToSidW(TIL_TRUSTED_INSTALLER_SID, &TrustedInstaller))
        return FALSE;
    Trusted = EqualSid(Sid, TrustedInstaller);
    LocalFree(TrustedInstaller);
    return Trusted;
}

/* Only administrators may change this directory (Forbidden rights) and it has an administrative owner */
static
BOOL
IsAdminOnlyDirectory(
    _In_ PCWSTR Directory,
    _In_ ACCESS_MASK Forbidden)
{
    PSECURITY_DESCRIPTOR Descriptor = NULL;
    ACL_SIZE_INFORMATION AclInfo;
    PACCESS_ALLOWED_ACE Ace;
    PSID Owner = NULL;
    PACL Dacl = NULL;
    DWORD i;
    BOOL AdminOnly = FALSE;

    if (GetNamedSecurityInfoW((LPWSTR)Directory, SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION,
                              &Owner, NULL, &Dacl, NULL, &Descriptor) != ERROR_SUCCESS)
    {
        return FALSE;
    }
    /* No DACL (a file system without ACLs) lets everyone in */
    if (Owner == NULL || !IsAdministrativeSid(Owner) || Dacl == NULL ||
        !GetAclInformation(Dacl, &AclInfo, sizeof(AclInfo), AclSizeInformation))
    {
        goto done;
    }
    for (i = 0; i < AclInfo.AceCount; i++)
    {
        if (!GetAce(Dacl, i, (PVOID *)&Ace))
            goto done;
        /* An inherit-only ACE shapes children, which are checked on their own */
        if (Ace->Header.AceFlags & INHERIT_ONLY_ACE)
            continue;
        if (Ace->Header.AceType == ACCESS_DENIED_ACE_TYPE)
            continue;
        if (Ace->Header.AceType != ACCESS_ALLOWED_ACE_TYPE)
            goto done;
        if ((Ace->Mask & Forbidden) && !IsAdministrativeSid((PSID)&Ace->SidStart))
            goto done;
    }
    AdminOnly = TRUE;

done:
    LocalFree(Descriptor);
    return AdminOnly;
}

/* No one but administrators can plant a file next to this one, or swap any directory on its path */
BOOL
TilIsAdminOnlyLocation(
    _In_ PCWSTR FilePath)
{
    WCHAR Directory[MAX_PATH];
    PWSTR Slash;
    BOOL Parent = TRUE;

    if (FAILED(StringCchCopyW(Directory, _countof(Directory), FilePath)) || Directory[1] != L':' || Directory[2] != L'\\')
        return FALSE;
    while ((Slash = wcsrchr(Directory, L'\\')) != NULL)
    {
        /* Keep the root as "X:\" */
        Slash[Slash == Directory + 2 ? 1 : 0] = UNICODE_NULL;
        if (!IsAdminOnlyDirectory(Directory, Parent ? (TIL_DIR_PLANT_RIGHTS | TIL_DIR_REPLACE_RIGHTS)
                                                    : TIL_DIR_REPLACE_RIGHTS))
        {
            return FALSE;
        }
        Parent = FALSE;
        if (Slash == Directory + 2)
            break;
    }
    return TRUE;
}

static
SIZE_T
MultiStringBytes(
    _In_ PCZZWSTR List)
{
    PCWSTR Item;

    for (Item = List; *Item != UNICODE_NULL; Item += wcslen(Item) + 1)
        ;
    return (Item - List + 1) * sizeof(WCHAR);
}

static
DWORD
SetOptionalValue(
    _In_ HKEY hEntry,
    _In_ PCWSTR Name,
    _In_ DWORD Type,
    _In_opt_ PCWSTR Data,
    _In_ SIZE_T Bytes)
{
    if (Data == NULL || Data[0] == UNICODE_NULL)
    {
        RegDeleteValueW(hEntry, Name);
        return ERROR_SUCCESS;
    }
    return RegSetValueExW(hEntry, Name, 0, Type, (const BYTE *)Data, (DWORD)Bytes);
}

/* Every item of Sub (NULL: none) is in Super */
static
BOOL
IsSubList(
    _In_opt_ PCZZWSTR Sub,
    _In_opt_ PCZZWSTR Super,
    _In_ BOOL IgnoreCase)
{
    PCWSTR Item, Other;
    BOOL Found;

    for (Item = Sub; Item != NULL && *Item != UNICODE_NULL; Item += wcslen(Item) + 1)
    {
        for (Found = FALSE, Other = Super; !Found && Other != NULL && *Other != UNICODE_NULL; Other += wcslen(Other) + 1)
            Found = IgnoreCase ? !_wcsicmp(Item, Other) : !wcscmp(Item, Other);
        if (!Found)
            return FALSE;
    }
    return TRUE;
}

/* none < listed < any */
static
DWORD
ArgumentRank(
    _In_ DWORD Rule)
{
    return Rule == TIL_ARGS_NONE ? 0 : Rule == TIL_ARGS_LISTED ? 1 : 2;
}

/* Who may write over an existing entry:
 * - an owned entry: its owner only (a write without a package never replaces it);
 * - an ownerless (setup) entry: setup itself, or a package taking it over for the same file,
 *   without widening its roles, arguments or classes; only the hash may change.
 * Anything unreadable counts as someone else's. */
static
DWORD
CheckOwnership(
    _In_ PCWSTR Name,
    _In_ const TIL_ENTRY *Entry,
    _In_ PCWSTR Expanded)
{
    WCHAR Previous[MAX_PATH];
    PTIL_SNAPSHOT Existing;
    BOOL Package = (Entry->Package != NULL && Entry->Package[0] != UNICODE_NULL);
    DWORD dwError;

    Existing = HeapAlloc(GetProcessHeap(), 0, sizeof(*Existing));
    if (Existing == NULL)
        return ERROR_NOT_ENOUGH_MEMORY;
    dwError = TilReadEntry(Name, Existing);
    if (dwError != ERROR_SUCCESS || !Existing->Present)
        goto done;
    if (Existing->Package[0] != UNICODE_NULL)
    {
        if (!Package || _wcsicmp(Existing->Package, Entry->Package) != 0)
            dwError = ERROR_ALREADY_EXISTS;
        goto done;
    }
    if (!Package)
        goto done;
    if (!ExpandListedPath(Existing->Path, Previous, _countof(Previous)) || _wcsicmp(Previous, Expanded) != 0 ||
        (Entry->Roles & ~Existing->Roles) != 0 ||
        ArgumentRank(Entry->ArgumentRule) > ArgumentRank(Existing->ArgumentRule) ||
        (Entry->ArgumentRule == TIL_ARGS_LISTED &&
         !IsSubList(Entry->Arguments, Existing->Arguments[0] ? Existing->Arguments : NULL, FALSE)) ||
        !IsSubList(Entry->Clsids, Existing->Clsids[0] ? Existing->Clsids : NULL, TRUE))
    {
        dwError = ERROR_ALREADY_EXISTS;
    }

done:
    HeapFree(GetProcessHeap(), 0, Existing);
    return dwError;
}

static
BOOL
IsClsidName(
    _In_opt_ PCWSTR Clsid);

/* A renamed copy or link keeps the names its version resource was built with */
static
BOOL
IsDeniedByVersionNames(
    _In_ PCWSTR Path)
{
    static const PCWSTR Fields[] = { L"OriginalFilename", L"InternalName" };
    struct { WORD Language, CodePage; } *Translation;
    WCHAR Query[64], Name[MAX_PATH];
    PWSTR Value;
    PVOID Data;
    DWORD Size, Ignored;
    UINT Length, Count, i, j;
    BOOL Denied = FALSE;

    Size = GetFileVersionInfoSizeW(Path, &Ignored);
    if (Size == 0)
        return FALSE;
    Data = HeapAlloc(GetProcessHeap(), 0, Size);
    if (Data == NULL)
        return TRUE;                                     /* fail closed */
    if (GetFileVersionInfoW(Path, 0, Size, Data) &&
        VerQueryValueW(Data, L"\\VarFileInfo\\Translation", (LPVOID *)&Translation, &Count))
    {
        Count /= sizeof(*Translation);
        for (i = 0; i < Count && !Denied; i++)
        {
            for (j = 0; j < _countof(Fields) && !Denied; j++)
            {
                StringCchPrintfW(Query, _countof(Query), L"\\StringFileInfo\\%04x%04x\\%ls",
                                 Translation[i].Language, Translation[i].CodePage, Fields[j]);
                if (!VerQueryValueW(Data, Query, (LPVOID *)&Value, &Length) || Length == 0 || Value[0] == UNICODE_NULL)
                    continue;
                /* InternalName often has no extension */
                StringCchCopyW(Name, _countof(Name), Value);
                if (wcschr(Name, L'.') == NULL)
                    StringCchCatW(Name, _countof(Name), L".exe");
                Denied = TilIsDeniedAutoElevateImage(Name);
            }
        }
    }
    HeapFree(GetProcessHeap(), 0, Data);
    return Denied;
}

/* The servicing path records an installed file: only SYSTEM can, and only for a file whose
 * path has no reparse point or alias and whose content matches what servicing expects. */
DWORD
TilWriteEntry(
    _In_ PCWSTR Name,
    _In_ const TIL_ENTRY *Entry)
{
    WCHAR Expanded[MAX_PATH], Final[MAX_PATH + 4];
    BYTE Hash[TIL_HASH_SIZE];
    HANDLE hFile;
    HKEY hList = NULL, hEntry = NULL;
    PCWSTR Compared;
    SIZE_T ArgumentBytes = 0, ClsidBytes = 0;
    DWORD Length, dwError;

    if (!IsValidName(Name) || Entry->Roles == 0 || (Entry->Roles & ~TIL_ROLE_ALL) != 0 ||
        Entry->ArgumentRule > TIL_ARGS_LISTED ||
        (Entry->ArgumentRule == TIL_ARGS_LISTED && (Entry->Arguments == NULL || Entry->Arguments[0] == UNICODE_NULL)) ||
        ((Entry->ArgumentRule == TIL_ARGS_ANY || (Entry->Roles & TIL_ROLE_COM_AUTO_APPROVE)) &&
         (Entry->Audit == NULL || Entry->Audit[0] == UNICODE_NULL)) ||
        (Entry->Audit != NULL && wcslen(Entry->Audit) > MAX_PATH) ||
        (Entry->Package != NULL && wcslen(Entry->Package) > TIL_MAX_NAME) ||
        /* A COM auto-approval covers the listed classes, never every class the server hosts */
        ((Entry->Roles & TIL_ROLE_COM_AUTO_APPROVE) && (Entry->Clsids == NULL || Entry->Clsids[0] == UNICODE_NULL)) ||
        !ExpandListedPath(Entry->Path, Expanded, _countof(Expanded)))
    {
        return ERROR_INVALID_PARAMETER;
    }
    if (Entry->ArgumentRule == TIL_ARGS_LISTED)
    {
        ArgumentBytes = MultiStringBytes(Entry->Arguments);
        if (ArgumentBytes > 1024 * sizeof(WCHAR) - 2 * sizeof(WCHAR))
            return ERROR_INVALID_PARAMETER;
    }
    if (Entry->Clsids != NULL && Entry->Clsids[0] != UNICODE_NULL)
    {
        PCWSTR Item;

        ClsidBytes = MultiStringBytes(Entry->Clsids);
        if (ClsidBytes > 1024 * sizeof(WCHAR) - 2 * sizeof(WCHAR))
            return ERROR_INVALID_PARAMETER;
        /* Only the braced form, so the denylist compare sees every class as it is written */
        for (Item = Entry->Clsids; *Item != UNICODE_NULL; Item += wcslen(Item) + 1)
        {
            if (!IsClsidName(Item))
                return ERROR_INVALID_PARAMETER;
        }
    }
    /* Refused whatever the signature: elevated, these run what the caller hands them */
    if (((Entry->Roles & (TIL_ROLE_AUTO_ELEVATE | TIL_ROLE_UI_ACCESS)) &&
         (TilIsDeniedAutoElevateImage(Entry->Path) || TilIsDeniedAutoElevateImage(Expanded))) ||
        TilHasDeniedComClass(Entry->Clsids))
    {
        return ERROR_ACCESS_DENIED;
    }
    /* The hash pins the file, not its directory: a DLL planted beside a uiAccess image runs with it */
    if ((Entry->Roles & TIL_ROLE_UI_ACCESS) && !TilIsAdminOnlyLocation(Expanded))
        return ERROR_ACCESS_DENIED;

    hFile = CreateFileW(Expanded, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hFile == INVALID_HANDLE_VALUE)
        return GetLastError();
    Length = GetFinalPathNameByHandleW(hFile, Final, _countof(Final), FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    Compared = (Length >= 4 && wcsncmp(Final, L"\\\\?\\", 4) == 0) ? Final + 4 : Final;
    if (Length == 0 || Length >= _countof(Final) || _wcsicmp(Compared, Expanded) != 0)
        dwError = ERROR_BAD_PATHNAME;
    else if ((Entry->Roles & (TIL_ROLE_AUTO_ELEVATE | TIL_ROLE_UI_ACCESS)) && IsDeniedByVersionNames(Expanded))
        dwError = ERROR_ACCESS_DENIED;
    else
        dwError = TilHashFile(hFile, Hash);
    CloseHandle(hFile);
    if (dwError != ERROR_SUCCESS)
        return dwError;
    if (Entry->ExpectedHash != NULL && memcmp(Entry->ExpectedHash, Hash, TIL_HASH_SIZE) != 0)
        return ERROR_INVALID_DATA;

    /* Refused before anything is written, so another owner's entry stays as it is */
    dwError = CheckOwnership(Name, Entry, Expanded);
    if (dwError != ERROR_SUCCESS)
        return dwError;
    dwError = CreateProtectedKey(HKEY_LOCAL_MACHINE, TIL_KEY, &hList);
    if (dwError == ERROR_SUCCESS)
        dwError = CreateProtectedKey(hList, Name, &hEntry);
    if (dwError == ERROR_SUCCESS)
        dwError = RegSetValueExW(hEntry, L"Path", 0, REG_EXPAND_SZ, (const BYTE *)Entry->Path,
                                 (DWORD)((wcslen(Entry->Path) + 1) * sizeof(WCHAR)));
    if (dwError == ERROR_SUCCESS)
        dwError = RegSetValueExW(hEntry, L"Sha256", 0, REG_BINARY, Hash, sizeof(Hash));
    if (dwError == ERROR_SUCCESS)
        dwError = RegSetValueExW(hEntry, L"Roles", 0, REG_DWORD, (const BYTE *)&Entry->Roles, sizeof(DWORD));
    if (dwError == ERROR_SUCCESS)
        dwError = RegSetValueExW(hEntry, L"ArgumentRule", 0, REG_DWORD, (const BYTE *)&Entry->ArgumentRule,
                                 sizeof(DWORD));
    if (dwError == ERROR_SUCCESS)
        dwError = SetOptionalValue(hEntry, L"Arguments", REG_MULTI_SZ,
                                   Entry->ArgumentRule == TIL_ARGS_LISTED ? Entry->Arguments : NULL, ArgumentBytes);
    if (dwError == ERROR_SUCCESS)
        dwError = SetOptionalValue(hEntry, L"Audit", REG_SZ, Entry->Audit,
                                   Entry->Audit ? (wcslen(Entry->Audit) + 1) * sizeof(WCHAR) : 0);
    if (dwError == ERROR_SUCCESS)
        dwError = SetOptionalValue(hEntry, L"Clsids", REG_MULTI_SZ, ClsidBytes ? Entry->Clsids : NULL, ClsidBytes);
    if (dwError == ERROR_SUCCESS)
        dwError = SetOptionalValue(hEntry, L"Package", REG_SZ, Entry->Package,
                                   Entry->Package ? (wcslen(Entry->Package) + 1) * sizeof(WCHAR) : 0);

    if (hEntry != NULL)
        RegCloseKey(hEntry);
    /* A half-written entry never matches: it is removed rather than left behind */
    if (dwError != ERROR_SUCCESS && hList != NULL)
        RegDeleteKeyW(hList, Name);
    if (hList != NULL)
        RegCloseKey(hList);
    return dwError;
}

static
DWORD
ReadValue(
    _In_ HKEY hEntry,
    _In_ PCWSTR Name,
    _In_ DWORD Type,
    _Out_writes_bytes_(Bytes) PVOID Data,
    _In_ DWORD Bytes,
    _In_ BOOL Optional)
{
    DWORD Size = Bytes, Found, dwError;

    ZeroMemory(Data, Bytes);
    /* Strings keep room for two terminators */
    if (Type != REG_DWORD && Type != REG_BINARY)
        Size -= 2 * sizeof(WCHAR);
    dwError = RegQueryValueExW(hEntry, Name, NULL, &Found, Data, &Size);
    if (dwError == ERROR_FILE_NOT_FOUND && Optional)
        return ERROR_SUCCESS;
    if (dwError == ERROR_SUCCESS && (Found != Type && !(Type == REG_EXPAND_SZ && Found == REG_SZ)))
        return ERROR_INVALID_DATA;
    if (dwError == ERROR_SUCCESS && (Type == REG_DWORD || Type == REG_BINARY) && Size != Bytes)
        return ERROR_INVALID_DATA;
    return dwError;
}

/* "Absent" only when the list or the entry does not exist; anything unreadable or unprotected
 * is an error, so servicing never records a present entry as absent */
DWORD
TilReadEntry(
    _In_ PCWSTR Name,
    _Out_ PTIL_SNAPSHOT Snapshot)
{
    HKEY hList = NULL, hEntry = NULL;
    DWORD dwError;

    ZeroMemory(Snapshot, sizeof(*Snapshot));
    if (!IsValidName(Name))
        return ERROR_INVALID_PARAMETER;
    dwError = OpenListKey(HKEY_LOCAL_MACHINE, TIL_KEY, KEY_READ, &hList);
    if (dwError == ERROR_FILE_NOT_FOUND)
        return ERROR_SUCCESS;
    if (dwError != ERROR_SUCCESS)
        return dwError;
    if (!IsProtectedKey(hList))
    {
        dwError = ERROR_INVALID_SECURITY_DESCR;
        goto done;
    }
    dwError = OpenListKey(hList, Name, KEY_READ, &hEntry);
    if (dwError == ERROR_FILE_NOT_FOUND)
    {
        dwError = ERROR_SUCCESS;
        goto done;
    }
    if (dwError != ERROR_SUCCESS)
        goto done;
    if (!IsProtectedKey(hEntry))
    {
        dwError = ERROR_INVALID_SECURITY_DESCR;
        goto done;
    }
    dwError = ReadValue(hEntry, L"Path", REG_EXPAND_SZ, Snapshot->Path, sizeof(Snapshot->Path), FALSE);
    if (dwError == ERROR_SUCCESS)
        dwError = ReadValue(hEntry, L"Sha256", REG_BINARY, Snapshot->Sha256, sizeof(Snapshot->Sha256), FALSE);
    if (dwError == ERROR_SUCCESS)
        dwError = ReadValue(hEntry, L"Roles", REG_DWORD, &Snapshot->Roles, sizeof(DWORD), FALSE);
    if (dwError == ERROR_SUCCESS)
        dwError = ReadValue(hEntry, L"ArgumentRule", REG_DWORD, &Snapshot->ArgumentRule, sizeof(DWORD), FALSE);
    if (dwError == ERROR_SUCCESS)
        dwError = ReadValue(hEntry, L"Arguments", REG_MULTI_SZ, Snapshot->Arguments, sizeof(Snapshot->Arguments), TRUE);
    if (dwError == ERROR_SUCCESS)
        dwError = ReadValue(hEntry, L"Audit", REG_SZ, Snapshot->Audit, sizeof(Snapshot->Audit), TRUE);
    if (dwError == ERROR_SUCCESS)
        dwError = ReadValue(hEntry, L"Clsids", REG_MULTI_SZ, Snapshot->Clsids, sizeof(Snapshot->Clsids), TRUE);
    if (dwError == ERROR_SUCCESS)
        dwError = ReadValue(hEntry, L"Package", REG_SZ, Snapshot->Package, sizeof(Snapshot->Package), TRUE);
    Snapshot->Present = (dwError == ERROR_SUCCESS);

done:
    if (hEntry != NULL)
        RegCloseKey(hEntry);
    if (hList != NULL)
        RegCloseKey(hList);
    if (dwError != ERROR_SUCCESS)
        ZeroMemory(Snapshot, sizeof(*Snapshot));
    return dwError;
}

/* The entry to write back; its expected hash is the snapshot's, so the restored file must match */
VOID
TilEntryFromSnapshot(
    _In_ const TIL_SNAPSHOT *Snapshot,
    _Out_ PTIL_ENTRY Entry)
{
    ZeroMemory(Entry, sizeof(*Entry));
    Entry->Path = Snapshot->Path;
    Entry->Roles = Snapshot->Roles;
    Entry->ArgumentRule = Snapshot->ArgumentRule;
    Entry->Arguments = Snapshot->Arguments[0] ? Snapshot->Arguments : NULL;
    Entry->Audit = Snapshot->Audit[0] ? Snapshot->Audit : NULL;
    Entry->Clsids = Snapshot->Clsids[0] ? Snapshot->Clsids : NULL;
    Entry->ExpectedHash = Snapshot->Sha256;
    Entry->Package = Snapshot->Package[0] ? Snapshot->Package : NULL;
}

/* A package removes only its own entries; without a package (setup), only ownerless ones.
 * Otherwise a package could remove setup's entry and then claim the name for another file. */
DWORD
TilRemoveEntry(
    _In_ PCWSTR Name,
    _In_opt_ PCWSTR Package)
{
    PTIL_SNAPSHOT Existing;
    HKEY hList;
    DWORD dwError;

    if (!IsValidName(Name))
        return ERROR_INVALID_PARAMETER;
    Existing = HeapAlloc(GetProcessHeap(), 0, sizeof(*Existing));
    if (Existing == NULL)
        return ERROR_NOT_ENOUGH_MEMORY;
    dwError = TilReadEntry(Name, Existing);
    /* An entry that lost its protection is never trusted; setup may still clear it away */
    if (dwError == ERROR_INVALID_SECURITY_DESCR && (Package == NULL || Package[0] == UNICODE_NULL))
        dwError = ERROR_SUCCESS;
    else if (dwError == ERROR_SUCCESS && Existing->Present &&
        !((Package != NULL && Package[0] != UNICODE_NULL) ? !_wcsicmp(Existing->Package, Package)
                                                            : Existing->Package[0] == UNICODE_NULL))
    {
        dwError = ERROR_ACCESS_DENIED;
    }
    HeapFree(GetProcessHeap(), 0, Existing);
    if (dwError != ERROR_SUCCESS)
        return dwError;
    dwError = OpenListKey(HKEY_LOCAL_MACHINE, TIL_KEY, KEY_READ | KEY_WRITE, &hList);
    if (dwError != ERROR_SUCCESS)
        return dwError;
    dwError = IsProtectedKey(hList) ? RegDeleteKeyW(hList, Name) : ERROR_INVALID_SECURITY_DESCR;
    RegCloseKey(hList);
    if (dwError == ERROR_SUCCESS)
        RemoveApprovalsOf(Name, Package != NULL ? Package : L"");
    return dwError;
}

/* ---- COM auto-approval: one key per class, apart from the image entries (TIL_COM_KEY) ---- */

static
BOOL
IsClsidName(
    _In_opt_ PCWSTR Clsid)
{
    static const WCHAR Shape[] = L"{XXXXXXXX-XXXX-XXXX-XXXX-XXXXXXXXXXXX}";
    SIZE_T i;

    if (Clsid == NULL || wcslen(Clsid) != _countof(Shape) - 1)
        return FALSE;
    for (i = 0; i < _countof(Shape) - 1; i++)
    {
        WCHAR c = Clsid[i];

        if (Shape[i] != L'X' ? c != Shape[i]
                             : !((c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'f') || (c >= L'A' && c <= L'F')))
            return FALSE;
    }
    return TRUE;
}

static
BOOL
ReadRequiredString(
    _In_ HKEY hKey,
    _In_ PCWSTR Name,
    _Out_writes_(Chars) PWSTR Buffer,
    _In_ DWORD Chars)
{
    DWORD Size = (Chars - 1) * sizeof(WCHAR), Type;

    ZeroMemory(Buffer, Chars * sizeof(WCHAR));
    return RegQueryValueExW(hKey, Name, NULL, &Type, (LPBYTE)Buffer, &Size) == ERROR_SUCCESS &&
           Type == REG_SZ && Buffer[0] != UNICODE_NULL;
}

/* Absent reads as empty; a value of another type fails */
static
BOOL
ReadOptionalString(
    _In_ HKEY hKey,
    _In_ PCWSTR Name,
    _Out_writes_(Chars) PWSTR Buffer,
    _In_ DWORD Chars)
{
    DWORD Size = (Chars - 1) * sizeof(WCHAR), Type, dwError;

    ZeroMemory(Buffer, Chars * sizeof(WCHAR));
    dwError = RegQueryValueExW(hKey, Name, NULL, &Type, (LPBYTE)Buffer, &Size);
    return dwError == ERROR_FILE_NOT_FOUND || (dwError == ERROR_SUCCESS && Type == REG_SZ);
}

/* The owner's approvals that name a removed server entry go with it; another owner's never match it */
static
VOID
RemoveApprovalsOf(
    _In_ PCWSTR Component,
    _In_ PCWSTR Owner)
{
    WCHAR Clsid[64], Name[TIL_MAX_NAME + 1], Package[TIL_MAX_NAME + 1];
    HKEY hClasses, hClass;
    DWORD Index = 0, Chars;
    BOOL Remove;

    if (OpenListKey(HKEY_LOCAL_MACHINE, TIL_COM_KEY, KEY_READ | KEY_WRITE, &hClasses) != ERROR_SUCCESS)
        return;
    if (!IsProtectedKey(hClasses))
    {
        RegCloseKey(hClasses);
        return;
    }
    for (;;)
    {
        Chars = _countof(Clsid);
        if (RegEnumKeyExW(hClasses, Index, Clsid, &Chars, NULL, NULL, NULL, NULL) != ERROR_SUCCESS)
            break;
        Remove = FALSE;
        if (IsClsidName(Clsid) && OpenListKey(hClasses, Clsid, KEY_READ, &hClass) == ERROR_SUCCESS)
        {
            Remove = IsProtectedKey(hClass) && ReadRequiredString(hClass, L"Component", Name, _countof(Name)) &&
                     !_wcsicmp(Name, Component) && ReadOptionalString(hClass, L"Package", Package, _countof(Package)) &&
                     !_wcsicmp(Package, Owner);
            RegCloseKey(hClass);
        }
        if (Remove && RegDeleteKeyW(hClasses, Clsid) == ERROR_SUCCESS)
            continue;                                    /* the next key now has this index */
        Index++;
    }
    RegCloseKey(hClasses);
}

/* The image entry lists the class among those its server may host */
static
BOOL
EntryHostsClass(
    _In_ HKEY hEntry,
    _In_ PCWSTR Clsid)
{
    WCHAR Clsids[1024];
    DWORD Size = sizeof(Clsids) - 2 * sizeof(WCHAR), Type, Roles;
    PCWSTR Item;

    ZeroMemory(Clsids, sizeof(Clsids));
    if (!ReadDword(hEntry, L"Roles", &Roles) || !(Roles & TIL_ROLE_COM_AUTO_APPROVE) ||
        RegQueryValueExW(hEntry, L"Clsids", NULL, &Type, (LPBYTE)Clsids, &Size) != ERROR_SUCCESS ||
        Type != REG_MULTI_SZ)
    {
        return FALSE;
    }
    for (Item = Clsids; *Item != UNICODE_NULL; Item += wcslen(Item) + 1)
    {
        if (!_wcsicmp(Item, Clsid))
            return TRUE;
    }
    return FALSE;
}

/* Opens the protected image entry of a component; anything unprotected makes it unusable */
static
DWORD
OpenComponentEntry(
    _In_ PCWSTR Component,
    _Out_ PHKEY phEntry)
{
    HKEY hList;
    DWORD dwError;

    *phEntry = NULL;
    dwError = OpenListKey(HKEY_LOCAL_MACHINE, TIL_KEY, KEY_READ, &hList);
    if (dwError != ERROR_SUCCESS)
        return dwError;
    if (!IsProtectedKey(hList))
        dwError = ERROR_INVALID_SECURITY_DESCR;
    else
        dwError = OpenListKey(hList, Component, KEY_READ, phEntry);
    RegCloseKey(hList);
    if (dwError == ERROR_SUCCESS && !IsProtectedKey(*phEntry))
    {
        RegCloseKey(*phEntry);
        *phEntry = NULL;
        dwError = ERROR_INVALID_SECURITY_DESCR;
    }
    return dwError;
}

/* Present: the owner (empty for setup) and component of an existing approval */
static
DWORD
ReadComApproval(
    _In_ PCWSTR Clsid,
    _Out_ PBOOL Present,
    _Out_writes_(TIL_MAX_NAME + 1) PWSTR Component,
    _Out_writes_(TIL_MAX_NAME + 1) PWSTR Package)
{
    HKEY hClasses, hClass;
    DWORD Size = TIL_MAX_NAME * sizeof(WCHAR), Type, dwError;

    *Present = FALSE;
    ZeroMemory(Package, (TIL_MAX_NAME + 1) * sizeof(WCHAR));
    ZeroMemory(Component, (TIL_MAX_NAME + 1) * sizeof(WCHAR));
    dwError = OpenListKey(HKEY_LOCAL_MACHINE, TIL_COM_KEY, KEY_READ, &hClasses);
    if (dwError == ERROR_FILE_NOT_FOUND)
        return ERROR_SUCCESS;
    if (dwError != ERROR_SUCCESS)
        return dwError;
    if (!IsProtectedKey(hClasses))
    {
        RegCloseKey(hClasses);
        return ERROR_INVALID_SECURITY_DESCR;
    }
    dwError = OpenListKey(hClasses, Clsid, KEY_READ, &hClass);
    RegCloseKey(hClasses);
    if (dwError == ERROR_FILE_NOT_FOUND)
        return ERROR_SUCCESS;
    if (dwError != ERROR_SUCCESS)
        return dwError;
    if (!IsProtectedKey(hClass))
        dwError = ERROR_INVALID_SECURITY_DESCR;
    else
    {
        *Present = TRUE;
        dwError = RegQueryValueExW(hClass, L"Package", NULL, &Type, (LPBYTE)Package, &Size);
        if (dwError == ERROR_FILE_NOT_FOUND)
            dwError = ERROR_SUCCESS;
        else if (dwError == ERROR_SUCCESS && Type != REG_SZ)
            dwError = ERROR_INVALID_DATA;
        if (dwError == ERROR_SUCCESS)
            ReadRequiredString(hClass, L"Component", Component, TIL_MAX_NAME + 1);
    }
    RegCloseKey(hClass);
    return dwError;
}

/* Approves one class, never a server: the class needs an audit, may not be on the denylist,
 * and the named image entry must be a COM server entry that hosts it, with the same owner. */
DWORD
TilWriteComApproval(
    _In_ PCWSTR Clsid,
    _In_ const TIL_COM_APPROVAL *Approval)
{
    WCHAR Owner[TIL_MAX_NAME + 1], ExistingComponent[TIL_MAX_NAME + 1], ExistingPackage[TIL_MAX_NAME + 1];
    PCWSTR Package = (Approval->Package != NULL) ? Approval->Package : L"";
    HKEY hEntry, hClasses = NULL, hClass = NULL;
    DWORD Size = TIL_MAX_NAME * sizeof(WCHAR), Type, dwError;
    BOOL Present;

    if (!IsClsidName(Clsid) || Approval->Component == NULL || !IsValidName(Approval->Component) ||
        Approval->Audit == NULL || Approval->Audit[0] == UNICODE_NULL || wcslen(Approval->Audit) > MAX_PATH ||
        wcslen(Package) > TIL_MAX_NAME)
    {
        return ERROR_INVALID_PARAMETER;
    }
    if (TilIsDeniedComClass(Clsid))
        return ERROR_ACCESS_DENIED;

    dwError = OpenComponentEntry(Approval->Component, &hEntry);
    if (dwError != ERROR_SUCCESS)
        return dwError;
    ZeroMemory(Owner, sizeof(Owner));
    if (!EntryHostsClass(hEntry, Clsid))
        dwError = ERROR_ACCESS_DENIED;
    else if (RegQueryValueExW(hEntry, L"Package", NULL, &Type, (LPBYTE)Owner, &Size) == ERROR_SUCCESS &&
             (Type != REG_SZ || _wcsicmp(Owner, Package) != 0))
        dwError = ERROR_ACCESS_DENIED;           /* only the server entry's owner approves its classes */
    else if (Owner[0] == UNICODE_NULL && Package[0] != UNICODE_NULL)
        dwError = ERROR_ACCESS_DENIED;
    RegCloseKey(hEntry);
    if (dwError != ERROR_SUCCESS)
        return dwError;

    /* Another owner's approval stays as it is */
    dwError = ReadComApproval(Clsid, &Present, ExistingComponent, ExistingPackage);
    if (dwError != ERROR_SUCCESS)
        return dwError;
    if (Present && _wcsicmp(ExistingPackage, Package) != 0)
        return ERROR_ALREADY_EXISTS;

    dwError = CreateProtectedKey(HKEY_LOCAL_MACHINE, TIL_COM_KEY, &hClasses);
    if (dwError == ERROR_SUCCESS)
        dwError = CreateProtectedKey(hClasses, Clsid, &hClass);
    if (dwError == ERROR_SUCCESS)
        dwError = RegSetValueExW(hClass, L"Component", 0, REG_SZ, (const BYTE *)Approval->Component,
                                 (DWORD)((wcslen(Approval->Component) + 1) * sizeof(WCHAR)));
    if (dwError == ERROR_SUCCESS)
        dwError = RegSetValueExW(hClass, L"Audit", 0, REG_SZ, (const BYTE *)Approval->Audit,
                                 (DWORD)((wcslen(Approval->Audit) + 1) * sizeof(WCHAR)));
    if (dwError == ERROR_SUCCESS)
        dwError = SetOptionalValue(hClass, L"Package", REG_SZ, Package, (wcslen(Package) + 1) * sizeof(WCHAR));
    if (hClass != NULL)
        RegCloseKey(hClass);
    if (dwError != ERROR_SUCCESS && hClasses != NULL)
        RegDeleteKeyW(hClasses, Clsid);
    if (hClasses != NULL)
        RegCloseKey(hClasses);
    return dwError;
}

/* Same owner rule as TilRemoveEntry */
DWORD
TilRemoveComApproval(
    _In_ PCWSTR Clsid,
    _In_opt_ PCWSTR Package)
{
    WCHAR ExistingComponent[TIL_MAX_NAME + 1], ExistingPackage[TIL_MAX_NAME + 1];
    BOOL Present, Setup = (Package == NULL || Package[0] == UNICODE_NULL);
    HKEY hClasses;
    DWORD dwError;

    if (!IsClsidName(Clsid))
        return ERROR_INVALID_PARAMETER;
    dwError = ReadComApproval(Clsid, &Present, ExistingComponent, ExistingPackage);
    if (dwError == ERROR_INVALID_SECURITY_DESCR && Setup)
        dwError = ERROR_SUCCESS;
    else if (dwError == ERROR_SUCCESS && !Present)
        return ERROR_SUCCESS;
    else if (dwError == ERROR_SUCCESS && (Setup ? ExistingPackage[0] != UNICODE_NULL : _wcsicmp(ExistingPackage, Package) != 0))
        dwError = ERROR_ACCESS_DENIED;
    if (dwError != ERROR_SUCCESS)
        return dwError;
    dwError = OpenListKey(HKEY_LOCAL_MACHINE, TIL_COM_KEY, KEY_READ | KEY_WRITE, &hClasses);
    if (dwError == ERROR_FILE_NOT_FOUND)
        return ERROR_SUCCESS;
    if (dwError != ERROR_SUCCESS)
        return dwError;
    dwError = IsProtectedKey(hClasses) ? RegDeleteKeyW(hClasses, Clsid) : ERROR_INVALID_SECURITY_DESCR;
    if (dwError == ERROR_FILE_NOT_FOUND)
        dwError = ERROR_SUCCESS;
    RegCloseKey(hClasses);
    return dwError;
}

/* Approved only when the class has its own protected entry with an audit, is not denied, and the
 * server file passes the list for COM under the component that entry names. */
DWORD
TilCheckComApproval(
    _In_ PCWSTR Clsid,
    _In_ HANDLE hServerFile,
    _In_ PCWSTR ServerFinalPath,
    _In_opt_ PCWSTR Arguments,
    _Out_ PBOOL Approved)
{
    WCHAR Component[TIL_MAX_NAME + 1], Audit[MAX_PATH + 1], Owner[TIL_MAX_NAME + 1], EntryOwner[TIL_MAX_NAME + 1];
    BYTE FileHash[TIL_HASH_SIZE];
    HKEY hClasses, hClass, hEntry;
    BOOL Hashed = FALSE;
    DWORD dwError;

    *Approved = FALSE;
    if (!IsClsidName(Clsid))
        return ERROR_INVALID_PARAMETER;
    if (TilIsDeniedComClass(Clsid))
    {
        DPRINT1("COM class %S is on the built-in denylist; it is never auto-approved\n", Clsid);
        return ERROR_SUCCESS;
    }

    dwError = OpenListKey(HKEY_LOCAL_MACHINE, TIL_COM_KEY, KEY_READ, &hClasses);
    if (dwError == ERROR_FILE_NOT_FOUND)
        return ERROR_SUCCESS;
    if (dwError != ERROR_SUCCESS)
        return dwError;
    if (!IsProtectedKey(hClasses))
    {
        DPRINT1("The COM auto-approval list is not protected; it is ignored\n");
        RegCloseKey(hClasses);
        return ERROR_INVALID_SECURITY_DESCR;
    }
    dwError = OpenListKey(hClasses, Clsid, KEY_READ, &hClass);
    RegCloseKey(hClasses);
    if (dwError == ERROR_FILE_NOT_FOUND)
        return ERROR_SUCCESS;
    if (dwError != ERROR_SUCCESS)
        return dwError;
    if (!IsProtectedKey(hClass))
        dwError = ERROR_INVALID_SECURITY_DESCR;
    else if (!ReadRequiredString(hClass, L"Component", Component, _countof(Component)) ||
             !IsValidName(Component) || !ReadRequiredString(hClass, L"Audit", Audit, _countof(Audit)) ||
             !ReadOptionalString(hClass, L"Package", Owner, _countof(Owner)))
        dwError = ERROR_INVALID_DATA;
    RegCloseKey(hClass);
    if (dwError != ERROR_SUCCESS)
        return dwError;

    dwError = OpenComponentEntry(Component, &hEntry);
    if (dwError == ERROR_FILE_NOT_FOUND)
        return ERROR_SUCCESS;
    if (dwError != ERROR_SUCCESS)
        return dwError;
    /* A later owner's entry under the same name does not inherit the approval */
    *Approved = ReadOptionalString(hEntry, L"Package", EntryOwner, _countof(EntryOwner)) &&
                !_wcsicmp(Owner, EntryOwner) && EntryHostsClass(hEntry, Clsid) &&
                EntryMatches(hEntry, hServerFile, ServerFinalPath, Arguments, TIL_ROLE_COM_AUTO_APPROVE,
                             FileHash, &Hashed);
    RegCloseKey(hEntry);
    return ERROR_SUCCESS;
}
