/*
 * PROJECT:     LiberNT Application Information Service
 * LICENSE:     GPL-2.0+ (https://spdx.org/licenses/GPL-2.0+)
 * PURPOSE:     Precompiled header
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#ifndef _APPINFO_PCH_
#define _APPINFO_PCH_

#include <limits.h>
#include <stdarg.h>
#include <stdio.h>

#define WIN32_NO_STATUS
#define _INC_WINDOWS
#define COM_NO_WINDOWS_H
#include <windef.h>
#include <winbase.h>
#include <winreg.h>
#include <winsvc.h>
#include <svc.h>
#include <userenv.h>
#include <winuser.h>
#include <aclapi.h>
#include <strsafe.h>

#define NTOS_MODE_USER
#include <ndk/obfuncs.h>
#include <ndk/rtlfuncs.h>

#include <wine/debug.h>

extern HINSTANCE hDllInstance;
extern PSVCHOST_GLOBAL_DATA lpServiceGlobals;

typedef enum _APPINFO_ADMIN_PROMPT
{
    AppInfoPromptNone,              /* 0 */
    AppInfoPromptCredentials,       /* 1, 3: the shell's credentials dialog */
    AppInfoPromptConsent,           /* 2, 4, unknown values */
    AppInfoPromptConsentOrAuto      /* 5: consent, except for a listed Windows image */
} APPINFO_ADMIN_PROMPT;

/* One reading of ConsentPromptBehaviorAdmin for every elevation path */
APPINFO_ADMIN_PROMPT
AppInfoAdminPrompt(
    _Out_opt_ PBOOL ForceSecureDesktop);

DWORD
StartRpcServer(VOID);

DWORD
StopRpcServer(VOID);

/* autoelev.c */
PCWSTR
GetCommandArguments(
    _In_opt_ PCWSTR CommandLine);

BOOL
IsAutoApprovedImage(
    _In_ HANDLE hImage,
    _In_ PCWSTR SearchedPath,
    _In_ PCWSTR FinalPath,
    _In_opt_ PCWSTR CommandLine);

DWORD
CreateSanitizedEnvironment(
    _In_ HANDLE hToken,
    _Out_ PVOID *Environment);

BOOL
ProcessRunsImage(
    _In_ HANDLE hProcess,
    _In_ HANDLE hImage);

#endif /* _APPINFO_PCH_ */
