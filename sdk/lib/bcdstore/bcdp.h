/*
 * PROJECT:     Orosi
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Boot configuration store: internal definitions
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#pragma once

#include <windef.h>
#include <winbase.h>
#include <winreg.h>
#include <winnls.h>
#include <strsafe.h>
#include <bcdstore.h>

typedef struct _BCD_PROVIDER
{
    DWORD (*EnumerateObjects)(PBCD_STORE Store, ULONG Type, GUID **Ids, ULONG *Count);
    DWORD (*GetObjectType)(PBCD_STORE Store, const GUID *Id, ULONG *Type);
    DWORD (*CreateObject)(PBCD_STORE Store, const GUID *Id, ULONG Type);
    DWORD (*CopyObject)(PBCD_STORE Store, const GUID *Source, const GUID *NewId);
    DWORD (*DeleteObject)(PBCD_STORE Store, const GUID *Id);
    DWORD (*EnumerateElements)(PBCD_STORE Store, const GUID *Id, ULONG **Elements, ULONG *Count);
    DWORD (*GetElement)(PBCD_STORE Store, const GUID *Id, ULONG Element, PBCD_VALUE Value);
    DWORD (*SetElement)(PBCD_STORE Store, const GUID *Id, ULONG Element, const BCD_VALUE *Value);
    DWORD (*DeleteElement)(PBCD_STORE Store, const GUID *Id, ULONG Element);
    DWORD (*Flush)(PBCD_STORE Store);
    DWORD (*Current)(PBCD_STORE Store, GUID *Id);
    VOID  (*Close)(PBCD_STORE Store);
} BCD_PROVIDER, *PBCD_PROVIDER;

typedef struct _INI_LINE
{
    PSTR Text;          /* line text without the line ending */
    PCSTR Eol;          /* "\r\n", "\n" or "" (last line) */
} INI_LINE, *PINI_LINE;

typedef struct _BCD_STORE
{
    const BCD_PROVIDER *Provider;
    BCD_PROVIDER_KIND Kind;
    BCD_SELECTION Selection;
    BOOLEAN SystemStore;
    WCHAR Path[MAX_PATH];

    /* hive provider */
    HKEY Root;
    WCHAR LoadedKey[64];    /* HKLM subkey to unload on close, if we loaded it */

    /* freeldr provider */
    PINI_LINE Lines;
    ULONG LineCount;
    ULONG LineCapacity;
    BOOLEAN Dirty;
} BCD_STORE;

extern const BCD_PROVIDER BcdHiveProvider;
extern const BCD_PROVIDER BcdFreeLoaderProvider;

DWORD BcdpHiveOpen(PBCD_STORE Store, PCWSTR File);
DWORD BcdpFreeLoaderOpen(PBCD_STORE Store, PCWSTR File);

/* bcdstore.c helpers */
PVOID BcdpAlloc(SIZE_T Size);
PVOID BcdpReAlloc(PVOID Buffer, SIZE_T Size);
PWSTR BcdpDupString(PCWSTR Text);
BOOLEAN BcdpGuidIsBootmgr(const GUID *Id);
extern const GUID BcdpBootmgrGuid;
DWORD BcdpLock(VOID);
VOID BcdpUnlock(VOID);
VOID BcdpEnableBackupRestore(VOID);
DWORD BcdpQueryBootIdentifier(GUID *Id);
VOID BcdpUuidV5(const GUID *Namespace, PCSTR Name, SIZE_T Length, GUID *Out);
