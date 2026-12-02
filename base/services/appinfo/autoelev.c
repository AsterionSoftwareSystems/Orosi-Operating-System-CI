/*
 * PROJECT:     LiberNT Application Information Service
 * LICENSE:     GPL-2.0+ (https://spdx.org/licenses/GPL-2.0+)
 * PURPOSE:     Silent approval of listed system components (autoElevate)
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "precomp.h"

#include <lmcons.h>
#include <til.h>

WINE_DEFAULT_DEBUG_CHANNEL(appinfo);

#define WINDOWS_SETTINGS_2005 L"http://schemas.microsoft.com/SMI/2005/WindowsSettings"

/* What follows the program name, which is parsed the way the broker resolved the image */
PCWSTR
GetCommandArguments(
    _In_opt_ PCWSTR CommandLine)
{
    PCWSTR Source;

    if (CommandLine == NULL)
        return L"";
    Source = CommandLine;
    while (*Source == L' ' || *Source == L'\t')
        Source++;
    if (*Source == L'"')
    {
        Source = wcschr(Source + 1, L'"');
        if (Source == NULL)
            return L"";
        Source++;
    }
    else
    {
        while (*Source != UNICODE_NULL && *Source != L' ' && *Source != L'\t')
            Source++;
    }
    while (*Source == L' ' || *Source == L'\t')
        Source++;
    return Source;
}

/* The image's own manifest, through the loader's parser; the file is held open without write
 * or delete sharing, so this path still names the content that was hashed */
static
BOOL
ImageRequestsAutoElevate(
    _In_ PCWSTR FinalPath)
{
    ACTCTXW ActCtx = { sizeof(ActCtx) };
    WCHAR Value[16];
    SIZE_T Needed = 0;
    HANDLE hActCtx;
    BOOL AutoElevate = FALSE;

    ActCtx.dwFlags = ACTCTX_FLAG_RESOURCE_NAME_VALID;
    ActCtx.lpSource = FinalPath;
    ActCtx.lpResourceName = MAKEINTRESOURCEW(1);
    hActCtx = CreateActCtxW(&ActCtx);
    if (hActCtx == INVALID_HANDLE_VALUE)
        return FALSE;
    if (QueryActCtxSettingsW(0, hActCtx, WINDOWS_SETTINGS_2005, L"autoElevate", Value, _countof(Value), &Needed))
        AutoElevate = (_wcsicmp(Value, L"true") == 0);
    ReleaseActCtx(hActCtx);
    return AutoElevate;
}

/* Every condition must hold; anything less is the normal prompt, never a refusal. The caller
 * is already known to be the limited side of a split admin in its own session. */
BOOL
IsAutoApprovedImage(
    _In_ HANDLE hImage,
    _In_ PCWSTR SearchedPath,
    _In_ PCWSTR FinalPath,
    _In_opt_ PCWSTR CommandLine)
{
    WCHAR SystemDir[MAX_PATH];
    SIZE_T Length;
    BOOL Listed = FALSE;
    DWORD dwError;

    /* The name the caller used is the file's own: no junction, 8.3 alias or other spelling */
    if (_wcsicmp(SearchedPath, FinalPath) != 0)
        return FALSE;

    /* Directly in the system directory, which only administrators can write. The manifest read
     * and the identity check after creation reopen names; that holds only for such a directory. */
    Length = GetSystemDirectoryW(SystemDir, _countof(SystemDir));
    if (Length == 0 || Length >= _countof(SystemDir) || _wcsnicmp(FinalPath, SystemDir, Length) != 0 ||
        FinalPath[Length] != L'\\' || wcschr(FinalPath + Length + 1, L'\\') != NULL)
    {
        return FALSE;
    }

    dwError = TilCheckImage(hImage, FinalPath, GetCommandArguments(CommandLine), TIL_ROLE_AUTO_ELEVATE, &Listed);
    if (dwError != ERROR_SUCCESS || !Listed)
    {
        TRACE("%S is not a listed autoElevate component (error %lu)\n", FinalPath, dwError);
        return FALSE;
    }
    if (!ImageRequestsAutoElevate(FinalPath))
    {
        WARN("%S is listed for autoElevate but its manifest does not ask for it\n", FinalPath);
        return FALSE;
    }
    return TRUE;
}

static
BOOL
AppendVariable(
    _Inout_ PWSTR *Block,
    _In_ PCWSTR Name,
    _In_ PCWSTR Value)
{
    SIZE_T NameChars = wcslen(Name), Added = NameChars + 1 + wcslen(Value) + 1, Used, Length;
    PWSTR Entry, Out, Grown;

    /* Drop any earlier definition, then add this one before the final terminator */
    for (Entry = Out = *Block; *Entry != UNICODE_NULL; Entry += Length)
    {
        Length = wcslen(Entry) + 1;
        if (_wcsnicmp(Entry, Name, NameChars) == 0 && Entry[NameChars] == L'=')
            continue;
        if (Out != Entry)
            MoveMemory(Out, Entry, Length * sizeof(WCHAR));
        Out += Length;
    }
    Used = Out - *Block;
    Grown = HeapReAlloc(GetProcessHeap(), 0, *Block, (Used + Added + 1) * sizeof(WCHAR));
    if (Grown == NULL)
        return FALSE;
    *Block = Grown;
    StringCchPrintfW(Grown + Used, Added, L"%ls=%ls", Name, Value);
    Grown[Used + Added] = UNICODE_NULL;
    return TRUE;
}

/* The system variables with a fixed PATH, plus who the user is: nothing the caller can write
 * (its environment, HKCU\Environment, a directory on PATH) reaches the elevated child. Freed with HeapFree. */
DWORD
CreateSanitizedEnvironment(
    _In_ HANDLE hToken,
    _Out_ PVOID *Environment)
{
    BYTE UserBuffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    WCHAR Profile[MAX_PATH], User[UNLEN + 1], Domain[DNLEN + 1];
    DWORD ProfileChars = _countof(Profile), UserChars = _countof(User), DomainChars = _countof(Domain), Length;
    SID_NAME_USE Use;
    PVOID System = NULL;
    PWSTR Block = NULL, Entry;
    SIZE_T Chars;
    BOOL Ok;

    *Environment = NULL;
    if (!CreateEnvironmentBlock(&System, NULL, FALSE))
        return GetLastError();
    for (Entry = System; *Entry != UNICODE_NULL; Entry += wcslen(Entry) + 1)
        ;
    Chars = Entry - (PWSTR)System + 1;
    Block = HeapAlloc(GetProcessHeap(), 0, Chars * sizeof(WCHAR));
    if (Block != NULL)
        CopyMemory(Block, System, Chars * sizeof(WCHAR));
    DestroyEnvironmentBlock(System);
    if (Block == NULL)
        return ERROR_NOT_ENOUGH_MEMORY;

    Ok = GetTokenInformation(hToken, TokenUser, UserBuffer, sizeof(UserBuffer), &Length) &&
         LookupAccountSidW(NULL, ((PTOKEN_USER)UserBuffer)->User.Sid, User, &UserChars, Domain, &DomainChars, &Use);
    if (Ok)
    {
        WCHAR Windows[MAX_PATH], Path[3 * MAX_PATH + 32];

        /* Installers add user-writable directories to the machine PATH; only these stay */
        Length = GetSystemWindowsDirectoryW(Windows, _countof(Windows));
        Ok = Length != 0 && Length < _countof(Windows) &&
             SUCCEEDED(StringCchPrintfW(Path, _countof(Path), L"%ls\\System32;%ls;%ls\\System32\\Wbem",
                                        Windows, Windows, Windows)) &&
             AppendVariable(&Block, L"PATH", Path) &&
             AppendVariable(&Block, L"USERNAME", User) &&
             AppendVariable(&Block, L"USERDOMAIN", Domain);
    }
    /* The profile is optional: a token whose user never logged on interactively has no
     * ProfileList key, and that must not fail the launch. USERPROFILE/HOMEDRIVE/HOMEPATH are
     * set only when the profile resolves; without them the child keeps the Default-user
     * USERPROFILE that CreateEnvironmentBlock set (not caller-controlled, matches Windows -
     * never "fix" this into a caller-environment fallback). The fixed PATH and the identity
     * are already in, and the caller's own environment is never used. */
    if (Ok && GetUserProfileDirectoryW(hToken, Profile, &ProfileChars))
    {
        Ok = AppendVariable(&Block, L"USERPROFILE", Profile);
        if (Ok && Profile[0] != UNICODE_NULL && Profile[1] == L':')
        {
            WCHAR Drive[3] = { Profile[0], L':', UNICODE_NULL };

            Ok = AppendVariable(&Block, L"HOMEDRIVE", Drive) &&
                 AppendVariable(&Block, L"HOMEPATH", Profile[2] ? Profile + 2 : L"\\");
        }
    }
    if (!Ok)
    {
        Length = GetLastError();
        HeapFree(GetProcessHeap(), 0, Block);
        return Length ? Length : ERROR_NOT_ENOUGH_MEMORY;
    }
    *Environment = Block;
    return ERROR_SUCCESS;
}

/* The new process runs the very file that was hashed: same volume, same file index */
BOOL
ProcessRunsImage(
    _In_ HANDLE hProcess,
    _In_ HANDLE hImage)
{
    BY_HANDLE_FILE_INFORMATION Expected, Running;
    WCHAR Path[MAX_PATH];
    DWORD Chars = _countof(Path);
    HANDLE hFile;
    BOOL Same;

    if (!QueryFullProcessImageNameW(hProcess, 0, Path, &Chars) ||
        !GetFileInformationByHandle(hImage, &Expected))
    {
        return FALSE;
    }
    hFile = CreateFileW(Path, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                        NULL, OPEN_EXISTING, 0, NULL);
    if (hFile == INVALID_HANDLE_VALUE)
        return FALSE;
    Same = GetFileInformationByHandle(hFile, &Running) &&
           Running.dwVolumeSerialNumber == Expected.dwVolumeSerialNumber &&
           Running.nFileIndexHigh == Expected.nFileIndexHigh &&
           Running.nFileIndexLow == Expected.nFileIndexLow;
    CloseHandle(hFile);
    return Same;
}
