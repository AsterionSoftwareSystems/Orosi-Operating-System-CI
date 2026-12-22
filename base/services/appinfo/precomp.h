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

VOID
SweepLuaStages(VOID);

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

/* comact.c */
#ifndef CLSCTX_LOCAL_SERVER
#define CLSCTX_LOCAL_SERVER 0x4
#endif
#ifndef CLSCTX_ACTIVATE_32_BIT_SERVER
#define CLSCTX_ACTIVATE_32_BIT_SERVER 0x40000
#define CLSCTX_ACTIVATE_64_BIT_SERVER 0x80000
#endif

typedef struct _ELEVATED_CLASS
{
    WCHAR DisplayName[256];         /* LocalizedString: the name consent shows */
    WCHAR IconReference[MAX_PATH];  /* optional */
    WCHAR ServerPath[MAX_PATH];     /* LocalServer32 exe, or the surrogate */
    WCHAR Arguments[512];           /* LocalServer32 arguments */
    WCHAR DllPath[MAX_PATH];        /* surrogate class: the DLL that runs in it */
    BOOL Surrogate;
} ELEVATED_CLASS, *PELEVATED_CLASS;

HRESULT
ResolveElevatedClass(
    _In_ const GUID *Clsid,
    _In_ DWORD ClsCtx,
    _Out_ PELEVATED_CLASS Class);

HRESULT
BuildElevatedServerCommand(
    _In_ const GUID *Clsid,
    _In_ const ELEVATED_CLASS *Class,
    _In_ PCWSTR FinalServerPath,
    _Out_ PWSTR *CommandLine);

#endif /* _APPINFO_PCH_ */
