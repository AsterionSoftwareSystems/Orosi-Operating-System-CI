/*
 * PROJECT:     Orosi
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Boot configuration store contract (BCD object model over the
 *              BCD hive and over freeldr.ini)
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 *
 * One object model (store -> objects -> elements, Windows BCD ids) with two
 * providers: the real BCD hive read by bootmgr/winload, and freeldr.ini read
 * by FreeLoader. Callers never see the provider's file format.
 * All functions return Win32 error codes.
 */

#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/* Well-known objects */
#define BCD_GUID_BOOTMGR_TEXT   L"{9dea862c-5cdd-4e70-acc1-f32b344d4795}"
#define BCD_ALIAS_BOOTMGR       L"{bootmgr}"
#define BCD_ALIAS_CURRENT       L"{current}"
#define BCD_ALIAS_DEFAULT       L"{default}"

/* Object types */
#define BCD_TYPE_BOOTMGR        0x10100002
#define BCD_TYPE_OSLOADER       0x10200003

/* Element formats (bits 24-27 of the element id) */
#define BCD_FORMAT(Id)          (((Id) >> 24) & 0xF)
#define BCD_FORMAT_DEVICE       1
#define BCD_FORMAT_STRING       2
#define BCD_FORMAT_OBJECT       3
#define BCD_FORMAT_OBJECTLIST   4
#define BCD_FORMAT_INTEGER      5
#define BCD_FORMAT_BOOLEAN      6
#define BCD_FORMAT_INTEGERLIST  7

/* Elements in scope */
#define BCDE_LIBRARY_DEVICE             0x11000001
#define BCDE_LIBRARY_PATH               0x12000002
#define BCDE_LIBRARY_DESCRIPTION        0x12000004
#define BCDE_LIBRARY_LOADOPTIONS        0x12000030
#define BCDE_LIBRARY_DEBUGGER_ENABLED   0x16000010  /* /bootdebug: kernel debugger enabled on this entry */
#define BCDE_LIBRARY_EMS_ENABLED        0x16000020  /* /bootems: EMS (Emergency Management Services) enabled */
#define BCDE_BOOTMGR_DISPLAYORDER       0x24000001
#define BCDE_BOOTMGR_BOOTSEQUENCE       0x24000002  /* /bootsequence: boot device order list */
#define BCDE_BOOTMGR_TOOLSDISPLAYORDER  0x24000010  /* /toolsdisplayorder: order of boot tools in menu */
#define BCDE_BOOTMGR_DEFAULT            0x23000003
#define BCDE_BOOTMGR_TIMEOUT            0x25000004
#define BCDE_OSLOADER_OSDEVICE          0x21000001
#define BCDE_OSLOADER_SYSTEMROOT        0x22000002
#define BCDE_OSLOADER_BASEVIDEO         0x26000040
#define BCDE_OSLOADER_QUIETBOOT         0x26000041
#define BCDE_OSLOADER_ONECPU            0x26000060
#define BCDE_OSLOADER_NUMPROC           0x25000061
#define BCDE_OSLOADER_SAFEBOOT          0x25000080
#define BCDE_OSLOADER_SAFEBOOTALTSHELL  0x26000081
#define BCDE_OSLOADER_BOOTLOG           0x26000090
#define BCDE_OSLOADER_SOS               0x26000091
#define BCDE_OSLOADER_DEBUG             0x260000a0  /* /debug: kernel debugger enabled on OS loader */
#define BCDE_OSLOADER_EMS_ENABLED       0x260000b0  /* /ems: Emergency Management Services enabled on OS loader */
#define BCDE_OSLOADER_MAXMEM            0x25000052  /* truncatememory: /MAXMEM= in MiB */
#define BCDE_OSLOADER_PCILOCK           0x26000080  /* usefirmwarepcisettings: /PCILOCK */
#define BCDE_LIBRARY_DEBUGGER_TYPE      0x15000011  /* 0 serial, 1 1394, 2 USB, 3 net (from /DEBUGPORT=) */
#define BCDE_LIBRARY_DEBUGGER_PORT      0x15000012  /* COM port number: /DEBUGPORT=COMn */
#define BCDE_LIBRARY_DEBUGGER_BAUDRATE  0x15000013  /* /BAUDRATE= */
#define BCDE_LIBRARY_DEBUGGER_CHANNEL   0x15000014  /* 1394: /CHANNEL= */
#define BCDE_LIBRARY_DEBUGGER_USBTARGET 0x12000015  /* USB: /USBTARGET= */

/* Well-known global settings objects */
#define BCD_GUID_DBGSETTINGS            L"{dbgsettings}"
#define BCD_GUID_EMSSETTINGS            L"{emssettings}"
#define BCD_GUID_HYPERVISORSETTINGS     L"{hypervisorsettings}"
#define BCD_GUID_EVENTSETTINGS          L"{eventsettings}"

#define BCD_SAFEBOOT_MINIMAL    0
#define BCD_SAFEBOOT_NETWORK    1
#define BCD_SAFEBOOT_DSREPAIR   2

typedef enum _BCD_PROVIDER_KIND
{
    BcdProviderHive,
    BcdProviderFreeLoader
} BCD_PROVIDER_KIND;

/* How the store was chosen (reported by bcdedit /enum) */
typedef enum _BCD_SELECTION
{
    BcdSelectedByStoreArgument,     /* explicit file (/store, OpenStore(File)) */
    BcdSelectedByLoaderBootmgr,     /* Control\SystemBootLoader = bootmgr */
    BcdSelectedByLoaderFreeLoader,  /* Control\SystemBootLoader = freeldr */
    BcdSelectedByFallbackRule       /* signal absent: mounted hive, else freeldr.ini */
} BCD_SELECTION;

typedef struct _BCD_VALUE
{
    ULONG Format;           /* BCD_FORMAT_* */
    ULONGLONG Integer;      /* integer */
    BOOLEAN Boolean;        /* boolean */
    PWSTR String;           /* string, object ("{guid}"), object list (multi-sz) */
    PBYTE Data;             /* device (raw blob) */
    ULONG Length;           /* bytes in Data, or WCHARs in String incl. terminators */
} BCD_VALUE, *PBCD_VALUE;

typedef struct _BCD_STORE *PBCD_STORE;

DWORD BcdOpenSystemStore(PBCD_STORE *Store);
DWORD BcdOpenStoreFile(PCWSTR Path, PBCD_STORE *Store);
VOID  BcdCloseStore(PBCD_STORE Store);
DWORD BcdFlushStore(PBCD_STORE Store);

/* Provider identity: kind, the file the provider edits, and why it was chosen */
VOID BcdGetStoreInfo(PBCD_STORE Store, BCD_PROVIDER_KIND *Kind, PCWSTR *Path, BCD_SELECTION *Selection);
/* TRUE when writes to this store are not yet proven end to end (system BCD hive) */
BOOLEAN BcdIsStoreExperimental(PBCD_STORE Store);

/* Objects. Ids are GUIDs; BcdResolveId also accepts {bootmgr}/{current}/{default}. */
DWORD BcdResolveId(PBCD_STORE Store, PCWSTR Text, GUID *Id);
DWORD BcdEnumerateObjects(PBCD_STORE Store, ULONG Type, GUID **Ids, ULONG *Count);
DWORD BcdGetObjectType(PBCD_STORE Store, const GUID *Id, ULONG *Type);
DWORD BcdCreateObject(PBCD_STORE Store, const GUID *Id, ULONG Type);
DWORD BcdCopyObject(PBCD_STORE Store, const GUID *Source, const GUID *NewId);
DWORD BcdDeleteObject(PBCD_STORE Store, const GUID *Id);

/* Elements */
DWORD BcdEnumerateElements(PBCD_STORE Store, const GUID *Id, ULONG **Elements, ULONG *Count);
DWORD BcdGetElement(PBCD_STORE Store, const GUID *Id, ULONG Element, PBCD_VALUE Value);
DWORD BcdSetElement(PBCD_STORE Store, const GUID *Id, ULONG Element, const BCD_VALUE *Value);
DWORD BcdDeleteElement(PBCD_STORE Store, const GUID *Id, ULONG Element);

/* Store-level copies (hive provider only) */
DWORD BcdExportStore(PBCD_STORE Store, PCWSTR File);
DWORD BcdImportStore(PBCD_STORE Store, PCWSTR File);

/* Helpers */
VOID  BcdFreeValue(PBCD_VALUE Value);
VOID  BcdFree(PVOID Buffer);
VOID  BcdGuidToString(const GUID *Id, PWSTR Buffer, SIZE_T Chars); /* "{xxxxxxxx-...}", 39 chars */
BOOLEAN BcdStringToGuid(PCWSTR Text, GUID *Id);

#ifdef __cplusplus
}
#endif
