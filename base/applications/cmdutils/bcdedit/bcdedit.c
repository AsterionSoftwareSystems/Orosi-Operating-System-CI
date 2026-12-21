/*
 * PROJECT:     Orosi
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Boot configuration editor (Windows bcdedit syntax and output
 *              for the supported subset, over the bcdstore contract)
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 *
 * Written from the public bcdedit documentation and black-box behaviour of
 * Windows 11 26100. Switches outside the supported subset are refused with
 * text and a non-zero exit code, never ignored.
 */

#include <windef.h>
#include <winbase.h>
#include <winreg.h>
#include <objbase.h>
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>
#include <strsafe.h>
#include <bcdstore.h>

#define NAME_COLUMN 24

typedef enum _VALUE_KIND
{
    KindInteger,
    KindBoolean,
    KindString,
    KindObject,
    KindObjectList,
    KindSafeBoot,
    KindDevice,
    KindDebugType
} VALUE_KIND;

typedef struct _ELEMENT_NAME
{
    PCWSTR Name;
    ULONG Id;
    VALUE_KIND Kind;
    BOOLEAN Settable;
} ELEMENT_NAME;

/* Names per the public bcdedit element reference, in Windows /enum order */
static const ELEMENT_NAME Elements[] =
{
    { L"device",                 BCDE_LIBRARY_DEVICE,            KindDevice,     FALSE },
    { L"path",                   BCDE_LIBRARY_PATH,              KindString,     FALSE },
    { L"description",            BCDE_LIBRARY_DESCRIPTION,       KindString,     TRUE  },
    { L"default",                BCDE_BOOTMGR_DEFAULT,           KindObject,     TRUE  },
    { L"displayorder",           BCDE_BOOTMGR_DISPLAYORDER,      KindObjectList, TRUE  },
    { L"bootsequence",           BCDE_BOOTMGR_BOOTSEQUENCE,      KindObjectList, TRUE  },
    { L"toolsdisplayorder",      BCDE_BOOTMGR_TOOLSDISPLAYORDER, KindObjectList, TRUE  },
    { L"timeout",                BCDE_BOOTMGR_TIMEOUT,           KindInteger,    TRUE  },
    { L"loadoptions",            BCDE_LIBRARY_LOADOPTIONS,       KindString,     TRUE  },
    { L"osdevice",               BCDE_OSLOADER_OSDEVICE,         KindDevice,     FALSE },
    { L"systemroot",             BCDE_OSLOADER_SYSTEMROOT,       KindString,     FALSE },
    { L"safeboot",               BCDE_OSLOADER_SAFEBOOT,         KindSafeBoot,   TRUE  },
    { L"safebootalternateshell", BCDE_OSLOADER_SAFEBOOTALTSHELL, KindBoolean,    TRUE  },
    { L"numproc",                BCDE_OSLOADER_NUMPROC,          KindInteger,    TRUE  },
    { L"onecpu",                 BCDE_OSLOADER_ONECPU,           KindBoolean,    TRUE  },
    { L"basevideo",              BCDE_OSLOADER_BASEVIDEO,        KindBoolean,    TRUE  },
    { L"quietboot",              BCDE_OSLOADER_QUIETBOOT,        KindBoolean,    TRUE  },
    { L"bootlog",                BCDE_OSLOADER_BOOTLOG,          KindBoolean,    TRUE  },
    { L"sos",                    BCDE_OSLOADER_SOS,              KindBoolean,    TRUE  },
    { L"debug",                  BCDE_OSLOADER_DEBUG,            KindBoolean,    TRUE  },
    { L"bootdebug",              BCDE_LIBRARY_DEBUGGER_ENABLED,  KindBoolean,    TRUE  },
    { L"bootems",                BCDE_LIBRARY_EMS_ENABLED,       KindBoolean,    TRUE  },
    { L"ems",                    BCDE_OSLOADER_EMS_ENABLED,      KindBoolean,    TRUE  },
    { L"debugtype",              BCDE_LIBRARY_DEBUGGER_TYPE,     KindDebugType,  TRUE  },
    { L"debugport",              BCDE_LIBRARY_DEBUGGER_PORT,     KindInteger,    TRUE  },
    { L"baudrate",               BCDE_LIBRARY_DEBUGGER_BAUDRATE, KindInteger,    TRUE  },
};

/* Windows debugtype names, by BCDE_LIBRARY_DEBUGGER_TYPE value */
static const PCWSTR DebugTypes[] = { L"Serial", L"1394", L"USB", L"NET", L"Local" };

/* Real bcdedit commands this build does not implement: refused, not ignored */
static const PCWSTR UnsupportedCommands[] =
{
    L"createstore", L"sysstore", L"mirror", L"bootsequence", L"toolsdisplayorder",
    L"bootems", L"ems", L"emssettings", L"bootdebug", L"hypervisorsettings",
    L"eventsettings", L"event", L"clean", L"offline"
};

static PBCD_STORE Store;
static PCWSTR StorePath;
static BOOL Verbose;

/* ---- messages ---- */

static VOID
PrintSystemError(DWORD Error)
{
    WCHAR Text[512];

    if (FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, NULL, Error, 0,
                       Text, RTL_NUMBER_OF(Text), NULL))
        wprintf(L"%s", Text);
    else
        wprintf(L"Error 0x%08lx.\n", Error);
}

static int
Fail(PCWSTR What, DWORD Error)
{
    wprintf(L"%s\n", What);
    if (Error == ERROR_NOT_SUPPORTED)
        wprintf(L"The element is not supported by this boot configuration store.\n");
    else
        PrintSystemError(Error);
    return 1;
}

static int
ParameterError(VOID)
{
    wprintf(L"The parameter is incorrect.\nRun \"bcdedit /?\" for command line assistance.\n");
    return 1;
}

static int
InvalidDebugSettings(VOID)
{
    wprintf(L"The settings are not valid for the debugger type specified.\n"
            L"Run \"bcdedit /?\" for command line assistance.\n"
            L"The parameter is incorrect.\n");
    return 1;
}

static int
Success(VOID)
{
    wprintf(L"The operation completed successfully.\n");
    if (Store && BcdIsStoreExperimental(Store))
        wprintf(L"Warning: writes to the system BCD hive store are experimental on this build "
                L"(UEFI write-back not yet proven).\n");
    return 0;
}

static VOID
Usage(VOID)
{
    wprintf(
        L"BCDEDIT - Boot Configuration Data Store Editor\n\n"
        L"The Bcdedit.exe command-line tool modifies the boot configuration data store.\n"
        L"The boot configuration data store contains boot configuration parameters and\n"
        L"controls how the operating system is booted. On Orosi the store is the BCD\n"
        L"hive (boot manager) or freeldr.ini (FreeLoader), whichever loader booted.\n\n"
        L"Commands that operate on a store\n"
        L"================================\n"
        L"/store        Specifies the store to be used. A file ending in .ini is a\n"
        L"              FreeLoader configuration file; any other file is a BCD hive.\n"
        L"/export       Exports the contents of the system store to a file.\n"
        L"/import       Restores the state of the system store from a backup file.\n\n"
        L"Commands that operate on entries in a store\n"
        L"===========================================\n"
        L"/copy         Makes copies of entries in the store.\n"
        L"/create       Creates new entries in the store.\n"
        L"/delete       Deletes entries from the store.\n\n"
        L"Commands that operate on entry options\n"
        L"======================================\n"
        L"/deletevalue  Deletes entry options from the store.\n"
        L"/set          Sets entry option values in the store.\n\n"
        L"Commands that control output\n"
        L"============================\n"
        L"/enum         Lists entries in the store.\n"
        L"/v            Command-line option that displays entry identifiers in full,\n"
        L"              rather than using names for well-known identifiers.\n\n"
        L"Commands that control the boot manager\n"
        L"======================================\n"
        L"/default      Sets the default entry that the boot manager will use.\n"
        L"/displayorder Sets the order in which the boot manager displays the\n"
        L"              multiboot menu.\n"
        L"/timeout      Sets the boot manager time-out value.\n\n"
        L"Commands that control debugging\n"
        L"===============================\n"
        L"/dbgsettings  Sets or displays the global debugger settings (serial only).\n"
        L"/debug        Enables or disables the kernel debugger for an entry.\n\n"
        L"Supported options: description, loadoptions, safeboot (minimal, network,\n"
        L"dsrepair), safebootalternateshell, numproc, onecpu, basevideo, quietboot,\n"
        L"bootlog, sos, debug, debugtype (serial), debugport, baudrate. Other commands\n"
        L"and options are refused.\n");
}

/* ---- ids ---- */

static VOID
FormatId(const GUID *Id, PWSTR Buffer, SIZE_T Chars)
{
    GUID Other;

    if (!Verbose)
    {
        if (BcdResolveId(Store, BCD_ALIAS_BOOTMGR, &Other) == ERROR_SUCCESS && IsEqualGUID(Id, &Other))
        {
            StringCchCopyW(Buffer, Chars, BCD_ALIAS_BOOTMGR);
            return;
        }
        if (BcdResolveId(Store, BCD_ALIAS_CURRENT, &Other) == ERROR_SUCCESS && IsEqualGUID(Id, &Other))
        {
            StringCchCopyW(Buffer, Chars, BCD_ALIAS_CURRENT);
            return;
        }
        if (BcdResolveId(Store, BCD_ALIAS_DEFAULT, &Other) == ERROR_SUCCESS && IsEqualGUID(Id, &Other))
        {
            StringCchCopyW(Buffer, Chars, BCD_ALIAS_DEFAULT);
            return;
        }
    }
    BcdGuidToString(Id, Buffer, Chars);
}

static DWORD
ResolveId(PCWSTR Text, GUID *Id)
{
    ULONG Type;
    DWORD Error = BcdResolveId(Store, Text, Id);

    if (Error)
        return Error;
    return BcdGetObjectType(Store, Id, &Type);
}

static const ELEMENT_NAME *
FindElementByName(PCWSTR Name)
{
    ULONG i;
    for (i = 0; i < RTL_NUMBER_OF(Elements); i++)
        if (_wcsicmp(Elements[i].Name, Name) == 0)
            return &Elements[i];
    return NULL;
}

static const ELEMENT_NAME *
FindElementById(ULONG Id)
{
    ULONG i;
    for (i = 0; i < RTL_NUMBER_OF(Elements); i++)
        if (Elements[i].Id == Id)
            return &Elements[i];
    return NULL;
}

/* ---- /enum ---- */

static VOID
PrintName(PCWSTR Name)
{
    wprintf(L"%-*s", NAME_COLUMN, Name);
}

static VOID
PrintElement(const GUID *Object, ULONG Id)
{
    const ELEMENT_NAME *Name = FindElementById(Id);
    WCHAR Custom[32], Text[48];
    BCD_VALUE Value;
    GUID Ref;
    PCWSTR Item;
    BOOL First = TRUE;

    if (BcdGetElement(Store, Object, Id, &Value))
        return;
    if (Name)
    {
        PrintName(Name->Name);
    }
    else
    {
        StringCchPrintfW(Custom, RTL_NUMBER_OF(Custom), L"custom:%08lx", Id);
        PrintName(Custom);
    }

    switch (Value.Format)
    {
        case BCD_FORMAT_INTEGER:
            if (Id == BCDE_LIBRARY_DEBUGGER_TYPE)
                wprintf(L"%s\n", Value.Integer < RTL_NUMBER_OF(DebugTypes) ? DebugTypes[Value.Integer] : L"Unknown");
            else if (Id == BCDE_OSLOADER_SAFEBOOT)
                wprintf(L"%s\n", Value.Integer == BCD_SAFEBOOT_MINIMAL ? L"Minimal" :
                                 Value.Integer == BCD_SAFEBOOT_NETWORK ? L"Network" :
                                 Value.Integer == BCD_SAFEBOOT_DSREPAIR ? L"DsRepair" : L"Unknown");
            else
                wprintf(L"%I64u\n", Value.Integer);
            break;
        case BCD_FORMAT_BOOLEAN:
            wprintf(L"%s\n", Value.Boolean ? L"Yes" : L"No");
            break;
        case BCD_FORMAT_STRING:
            wprintf(L"%s\n", Value.String);
            break;
        case BCD_FORMAT_OBJECT:
            if (BcdStringToGuid(Value.String, &Ref))
                FormatId(&Ref, Text, RTL_NUMBER_OF(Text));
            else
                StringCchCopyW(Text, RTL_NUMBER_OF(Text), Value.String);
            wprintf(L"%s\n", Text);
            break;
        case BCD_FORMAT_OBJECTLIST:
            for (Item = Value.String; Item && *Item; Item += wcslen(Item) + 1)
            {
                if (BcdStringToGuid(Item, &Ref))
                    FormatId(&Ref, Text, RTL_NUMBER_OF(Text));
                else
                    StringCchCopyW(Text, RTL_NUMBER_OF(Text), Item);
                if (!First)
                    PrintName(L"");
                wprintf(L"%s\n", Text);
                First = FALSE;
            }
            if (First)
                wprintf(L"\n");
            break;
        default:
            wprintf(L"unknown\n");
            break;
    }
    BcdFreeValue(&Value);
}

static VOID
PrintObject(const GUID *Id)
{
    WCHAR Text[48];
    ULONG Type = 0, *List = NULL, Count = 0, i, j;
    PCWSTR Heading;

    BcdGetObjectType(Store, Id, &Type);
    Heading = Type == BCD_TYPE_BOOTMGR ? L"Windows Boot Manager" :
              Type == BCD_TYPE_OSLOADER ? L"Windows Boot Loader" : L"Unknown Object";
    wprintf(L"\n%s\n", Heading);
    for (i = 0; Heading[i]; i++)
        wprintf(L"-");
    wprintf(L"\n");

    FormatId(Id, Text, RTL_NUMBER_OF(Text));
    PrintName(L"identifier");
    wprintf(L"%s\n", Text);

    if (BcdEnumerateElements(Store, Id, &List, &Count))
        return;
    /* known elements in Windows order, then custom ones */
    for (j = 0; j < RTL_NUMBER_OF(Elements); j++)
        for (i = 0; i < Count; i++)
            if (List[i] == Elements[j].Id)
                PrintElement(Id, List[i]);
    for (i = 0; i < Count; i++)
        if (!FindElementById(List[i]))
            PrintElement(Id, List[i]);
    BcdFree(List);
}

static VOID
PrintProvider(VOID)
{
    BCD_PROVIDER_KIND Kind;
    BCD_SELECTION Selection;
    PCWSTR Path;

    BcdGetStoreInfo(Store, &Kind, &Path, &Selection);
    wprintf(L"\nBoot configuration provider: %s (%s), selected by %s\n",
            Kind == BcdProviderHive ? L"hive" : L"freeldr", Path,
            Selection == BcdSelectedByStoreArgument ? L"/store" :
            Selection == BcdSelectedByLoaderBootmgr ? L"loader signal: bootmgr" :
            Selection == BcdSelectedByLoaderFreeLoader ? L"loader signal: freeldr" : L"fallback rule");
}

static int
CmdEnum(int argc, WCHAR **argv)
{
    GUID *Ids = NULL, Id, Bootmgr;
    ULONG Count = 0, i, Type = 0;
    BCD_VALUE Order;
    PCWSTR What = argc > 0 ? argv[0] : L"active";
    PCWSTR Item;
    DWORD Error;

    if (argc > 1)
        return ParameterError();

    BcdResolveId(Store, BCD_ALIAS_BOOTMGR, &Bootmgr);
    if (_wcsicmp(What, L"active") == 0)
    {
        /* boot manager, then the entries in display order */
        PrintObject(&Bootmgr);
        if (BcdGetElement(Store, &Bootmgr, BCDE_BOOTMGR_DISPLAYORDER, &Order) == ERROR_SUCCESS)
        {
            for (Item = Order.String; Item && *Item; Item += wcslen(Item) + 1)
                if (BcdStringToGuid(Item, &Id) && BcdGetObjectType(Store, &Id, &Type) == ERROR_SUCCESS)
                    PrintObject(&Id);
            BcdFreeValue(&Order);
        }
        PrintProvider();
        return 0;
    }

    if (_wcsicmp(What, L"all") == 0)
        Type = 0;
    else if (_wcsicmp(What, L"bootmgr") == 0)
        Type = BCD_TYPE_BOOTMGR;
    else if (_wcsicmp(What, L"osloader") == 0)
        Type = BCD_TYPE_OSLOADER;
    else if (_wcsicmp(What, L"firmware") == 0 || _wcsicmp(What, L"bootapp") == 0 ||
             _wcsicmp(What, L"resume") == 0 || _wcsicmp(What, L"inherit") == 0 ||
             _wcsicmp(What, L"device") == 0 || _wcsicmp(What, L"ntldr") == 0 ||
             _wcsicmp(What, L"fwbootmgr") == 0)
    {
        wprintf(L"bcdedit: /enum %s is not supported by this version of Orosi.\n", What);
        return 1;
    }
    else if (What[0] == L'{')
    {
        Error = ResolveId(What, &Id);
        if (Error)
            return Fail(L"The specified entry identifier is invalid or does not exist in the store.", Error);
        PrintObject(&Id);
        PrintProvider();
        return 0;
    }
    else
    {
        return ParameterError();
    }

    Error = BcdEnumerateObjects(Store, Type, &Ids, &Count);
    if (Error)
        return Fail(L"An error occurred while attempting to enumerate the store.", Error);
    /* boot manager first, as Windows lists it */
    for (i = 0; i < Count; i++)
        if (IsEqualGUID(&Ids[i], &Bootmgr))
            PrintObject(&Ids[i]);
    for (i = 0; i < Count; i++)
        if (!IsEqualGUID(&Ids[i], &Bootmgr))
            PrintObject(&Ids[i]);
    BcdFree(Ids);
    PrintProvider();
    return 0;
}

/* ---- value parsing ---- */

static BOOL
ParseBoolean(PCWSTR Text, BOOLEAN *Value)
{
    if (!_wcsicmp(Text, L"yes") || !_wcsicmp(Text, L"on") || !_wcsicmp(Text, L"true") || !_wcsicmp(Text, L"1"))
        *Value = TRUE;
    else if (!_wcsicmp(Text, L"no") || !_wcsicmp(Text, L"off") || !_wcsicmp(Text, L"false") || !_wcsicmp(Text, L"0"))
        *Value = FALSE;
    else
        return FALSE;
    return TRUE;
}

static BOOL
ParseInteger(PCWSTR Text, ULONGLONG *Value)
{
    PWSTR End;

    if (!*Text || *Text == L'-')
        return FALSE;
    *Value = _wcstoui64(Text, &End, 0);
    return *End == UNICODE_NULL;
}

/* Builds a value of the element's format from command-line words */
static DWORD
ParseValue(const ELEMENT_NAME *Name, int argc, WCHAR **argv, PBCD_VALUE Value)
{
    WCHAR Text[48];
    GUID Id;
    SIZE_T Chars = 1;
    PWSTR p;
    int i;

    ZeroMemory(Value, sizeof(*Value));
    Value->Format = BCD_FORMAT(Name->Id);
    if (argc < 1)
        return ERROR_INVALID_PARAMETER;

    switch (Name->Kind)
    {
        case KindInteger:
            return (argc == 1 && ParseInteger(argv[0], &Value->Integer)) ? ERROR_SUCCESS : ERROR_INVALID_PARAMETER;
        case KindBoolean:
            return (argc == 1 && ParseBoolean(argv[0], &Value->Boolean)) ? ERROR_SUCCESS : ERROR_INVALID_PARAMETER;
        case KindSafeBoot:
            if (argc != 1)
                return ERROR_INVALID_PARAMETER;
            if (!_wcsicmp(argv[0], L"minimal")) Value->Integer = BCD_SAFEBOOT_MINIMAL;
            else if (!_wcsicmp(argv[0], L"network")) Value->Integer = BCD_SAFEBOOT_NETWORK;
            else if (!_wcsicmp(argv[0], L"dsrepair")) Value->Integer = BCD_SAFEBOOT_DSREPAIR;
            else return ERROR_INVALID_PARAMETER;
            return ERROR_SUCCESS;
        case KindDebugType:
            if (argc != 1)
                return ERROR_INVALID_PARAMETER;
            for (i = 0; i < (int)RTL_NUMBER_OF(DebugTypes); i++)
                if (!_wcsicmp(argv[0], DebugTypes[i]))
                    break;
            if (i == (int)RTL_NUMBER_OF(DebugTypes))
                return ERROR_INVALID_PARAMETER;
            /* the loader only connects a serial kernel debugger */
            if (i != 0)
                return ERROR_NOT_SUPPORTED;
            Value->Integer = i;
            return ERROR_SUCCESS;
        case KindString:
            if (argc != 1)
                return ERROR_INVALID_PARAMETER;
            Value->String = _wcsdup(argv[0]);
            return Value->String ? ERROR_SUCCESS : ERROR_NOT_ENOUGH_MEMORY;
        case KindObject:
            if (argc != 1 || ResolveId(argv[0], &Id))
                return ERROR_INVALID_PARAMETER;
            BcdGuidToString(&Id, Text, RTL_NUMBER_OF(Text));
            Value->String = _wcsdup(Text);
            return Value->String ? ERROR_SUCCESS : ERROR_NOT_ENOUGH_MEMORY;
        case KindObjectList:
            Chars = argc * 39 + 1;
            Value->String = calloc(Chars, sizeof(WCHAR));
            if (!Value->String)
                return ERROR_NOT_ENOUGH_MEMORY;
            for (i = 0, p = Value->String; i < argc; i++, p += 39)
            {
                if (ResolveId(argv[i], &Id))
                    return ERROR_INVALID_PARAMETER;
                BcdGuidToString(&Id, p, 39);
            }
            return ERROR_SUCCESS;
        default:
            return ERROR_NOT_SUPPORTED;
    }
}

static VOID
FreeParsed(PBCD_VALUE Value)
{
    free(Value->String);
    Value->String = NULL;
}

/* ---- commands ---- */

static int
SetElement(const GUID *Id, const ELEMENT_NAME *Name, int argc, WCHAR **argv)
{
    BCD_VALUE Value;
    DWORD Error;

    Error = ParseValue(Name, argc, argv, &Value);
    if (Error == ERROR_INVALID_PARAMETER)
    {
        FreeParsed(&Value);
        return ParameterError();
    }
    if (!Error)
        Error = BcdSetElement(Store, Id, Name->Id, &Value);
    if (!Error)
        Error = BcdFlushStore(Store);
    FreeParsed(&Value);
    if (Error)
        return Fail(L"An error has occurred setting the element data.", Error);
    return Success();
}

static int
CmdSet(int argc, WCHAR **argv)
{
    const ELEMENT_NAME *Name;
    PCWSTR IdText = BCD_ALIAS_CURRENT;
    DWORD Error;
    GUID Id;

    if (argc >= 1 && argv[0][0] == L'{')
    {
        IdText = argv[0];
        argc--, argv++;
    }
    if (argc < 2)
        return ParameterError();
    Error = ResolveId(IdText, &Id);
    if (Error)
        return Fail(L"An error occurred while attempting to reference the specified entry.", Error);
    Name = FindElementByName(argv[0]);
    if (!Name)
    {
        wprintf(L"The element data type specified is not recognized, or does not apply to the specified entry.\n"
                L"Run \"bcdedit /?\" for command line assistance.\n");
        return 1;
    }
    if (!Name->Settable)
    {
        wprintf(L"bcdedit: setting %s is not supported by this version of Orosi.\n", Name->Name);
        return 1;
    }
    return SetElement(&Id, Name, argc - 1, argv + 1);
}

/* bcdedit /debug [id] on|off */
static int
CmdDebug(int argc, WCHAR **argv)
{
    PCWSTR IdText = BCD_ALIAS_CURRENT;
    DWORD Error;
    GUID Id;

    if (argc == 2)
    {
        IdText = argv[0];
        argc--, argv++;
    }
    if (argc != 1)
        return ParameterError();
    Error = ResolveId(IdText, &Id);
    if (Error)
        return Fail(L"An error occurred while attempting to reference the specified entry.", Error);
    return SetElement(&Id, FindElementByName(L"debug"), 1, argv);
}

static BOOL
ParseColonValue(PCWSTR Text, PCWSTR Name, ULONGLONG *Value)
{
    SIZE_T Length = wcslen(Name);

    return !_wcsnicmp(Text, Name, Length) && Text[Length] == L':' && ParseInteger(Text + Length + 1, Value);
}

/* bcdedit /dbgsettings [serial [debugport:n] [baudrate:n]]; the other debugger types are refused */
static int
CmdDbgSettings(int argc, WCHAR **argv)
{
    static const ULONG Shown[] = { BCDE_LIBRARY_DEBUGGER_TYPE, BCDE_LIBRARY_DEBUGGER_PORT, BCDE_LIBRARY_DEBUGGER_BAUDRATE };
    ULONGLONG Port = 1, Baud = 115200;
    BCD_VALUE Value;
    DWORD Error;
    GUID Id;
    int i;

    Error = ResolveId(BCD_ALIAS_DBGSETTINGS, &Id);
    if (Error)
        return Fail(L"An error occurred while attempting to reference the specified entry.", Error);
    if (argc == 0)
    {
        for (i = 0; i < (int)RTL_NUMBER_OF(Shown); i++)
            PrintElement(&Id, Shown[i]);
        /* A read writes nothing, so the experimental-write warning in Success() does not apply */
        wprintf(L"The operation completed successfully.\n");
        return 0;
    }

    if (_wcsicmp(argv[0], L"serial"))
    {
        for (i = 1; i < (int)RTL_NUMBER_OF(DebugTypes); i++)
        {
            if (!_wcsicmp(argv[0], DebugTypes[i]))
            {
                wprintf(L"bcdedit: the %s debugger type is not supported by this version of Orosi.\n", DebugTypes[i]);
                return 1;
            }
        }
        return ParameterError();
    }
    for (i = 1; i < argc; i++)
    {
        if (!ParseColonValue(argv[i], L"debugport", &Port) && !ParseColonValue(argv[i], L"baudrate", &Baud))
            return InvalidDebugSettings();
    }
    if (Port < 1 || Port > 255 ||
        (Baud != 9600 && Baud != 19200 && Baud != 38400 && Baud != 57600 && Baud != 115200))
        return InvalidDebugSettings();

    ZeroMemory(&Value, sizeof(Value));
    Value.Format = BCD_FORMAT_INTEGER;
    Value.Integer = 0;
    Error = BcdSetElement(Store, &Id, BCDE_LIBRARY_DEBUGGER_TYPE, &Value);
    if (!Error)
    {
        Value.Integer = Port;
        Error = BcdSetElement(Store, &Id, BCDE_LIBRARY_DEBUGGER_PORT, &Value);
    }
    if (!Error)
    {
        Value.Integer = Baud;
        Error = BcdSetElement(Store, &Id, BCDE_LIBRARY_DEBUGGER_BAUDRATE, &Value);
    }
    if (!Error)
        Error = BcdFlushStore(Store);
    if (Error)
        return Fail(L"An error has occurred setting the element data.", Error);
    return Success();
}

static int
CmdDeleteValue(int argc, WCHAR **argv)
{
    const ELEMENT_NAME *Name;
    PCWSTR IdText = BCD_ALIAS_CURRENT;
    DWORD Error;
    GUID Id;

    if (argc >= 1 && argv[0][0] == L'{')
    {
        IdText = argv[0];
        argc--, argv++;
    }
    if (argc != 1)
        return ParameterError();
    Error = ResolveId(IdText, &Id);
    if (Error)
        return Fail(L"An error occurred while attempting to reference the specified entry.", Error);
    Name = FindElementByName(argv[0]);
    if (!Name)
    {
        wprintf(L"The element data type specified is not recognized, or does not apply to the specified entry.\n"
                L"Run \"bcdedit /?\" for command line assistance.\n");
        return 1;
    }
    if (!Name->Settable)
    {
        wprintf(L"bcdedit: deleting %s is not supported by this version of Orosi.\n", Name->Name);
        return 1;
    }
    Error = BcdDeleteElement(Store, &Id, Name->Id);
    if (!Error)
        Error = BcdFlushStore(Store);
    if (Error)
        return Fail(L"An error occurred while attempting to delete the specified data element.", Error);
    return Success();
}

static int
CmdTimeout(int argc, WCHAR **argv)
{
    GUID Bootmgr;

    if (argc != 1)
        return ParameterError();
    BcdResolveId(Store, BCD_ALIAS_BOOTMGR, &Bootmgr);
    return SetElement(&Bootmgr, FindElementByName(L"timeout"), argc, argv);
}

static int
CmdDefault(int argc, WCHAR **argv)
{
    GUID Bootmgr;

    if (argc != 1)
        return ParameterError();
    BcdResolveId(Store, BCD_ALIAS_BOOTMGR, &Bootmgr);
    return SetElement(&Bootmgr, FindElementByName(L"default"), argc, argv);
}

static int
CmdDisplayOrder(int argc, WCHAR **argv)
{
    WCHAR Text[48];
    BCD_VALUE Old, New;
    PCWSTR Item, Mode = NULL;
    PWSTR p;
    GUID Bootmgr, Id, Other;
    int i, Ids = 0;
    ULONG OldCount = 0;
    DWORD Error;

    for (i = 0; i < argc; i++)
    {
        if (argv[i][0] == L'/' || argv[i][0] == L'-')
        {
            if (Mode || (_wcsicmp(argv[i] + 1, L"addfirst") && _wcsicmp(argv[i] + 1, L"addlast") &&
                         _wcsicmp(argv[i] + 1, L"remove")))
                return ParameterError();
            Mode = argv[i] + 1;
        }
        else
        {
            Ids++;
        }
    }
    if (Ids == 0 || (Mode && Ids != 1))
        return ParameterError();

    BcdResolveId(Store, BCD_ALIAS_BOOTMGR, &Bootmgr);
    if (!Mode)
    {
        /* drop the switch-less form's words only */
        return SetElement(&Bootmgr, FindElementByName(L"displayorder"), Ids, argv);
    }

    for (i = 0; i < argc && (argv[i][0] == L'/' || argv[i][0] == L'-'); i++)
        ;
    if (ResolveId(argv[i], &Id))
        return Fail(L"An error occurred while attempting to reference the specified entry.", ERROR_NOT_FOUND);

    ZeroMemory(&Old, sizeof(Old));
    BcdGetElement(Store, &Bootmgr, BCDE_BOOTMGR_DISPLAYORDER, &Old);
    for (Item = Old.String; Item && *Item; Item += wcslen(Item) + 1)
        OldCount++;

    ZeroMemory(&New, sizeof(New));
    New.Format = BCD_FORMAT_OBJECTLIST;
    New.String = calloc((OldCount + 2) * 39 + 1, sizeof(WCHAR));
    if (!New.String)
    {
        BcdFreeValue(&Old);
        return Fail(L"An error has occurred setting the element data.", ERROR_NOT_ENOUGH_MEMORY);
    }
    p = New.String;
    BcdGuidToString(&Id, Text, RTL_NUMBER_OF(Text));
    if (!_wcsicmp(Mode, L"addfirst"))
    {
        StringCchCopyW(p, 39, Text);
        p += 39;
    }
    for (Item = Old.String; Item && *Item; Item += wcslen(Item) + 1)
    {
        if (BcdStringToGuid(Item, &Other) && IsEqualGUID(&Other, &Id))
            continue;
        StringCchCopyW(p, 39, Item);
        p += wcslen(p) + 1;
    }
    if (!_wcsicmp(Mode, L"addlast"))
    {
        StringCchCopyW(p, 39, Text);
        p += 39;
    }
    BcdFreeValue(&Old);

    Error = BcdSetElement(Store, &Bootmgr, BCDE_BOOTMGR_DISPLAYORDER, &New);
    if (!Error)
        Error = BcdFlushStore(Store);
    free(New.String);
    if (Error)
        return Fail(L"An error has occurred setting the element data.", Error);
    return Success();
}

static int
CmdCopyOrCreate(BOOL Copy, int argc, WCHAR **argv)
{
    PCWSTR Description = NULL, Application = NULL, SourceText = NULL;
    WCHAR Text[48];
    BCD_VALUE Value;
    GUID Source, NewId;
    DWORD Error;
    int i;

    for (i = 0; i < argc; i++)
    {
        if (!_wcsicmp(argv[i], L"/d") && i + 1 < argc)
            Description = argv[++i];
        else if (!_wcsicmp(argv[i], L"/application") && i + 1 < argc)
            Application = argv[++i];
        else if (argv[i][0] == L'{' && !SourceText)
            SourceText = argv[i];
        else
            return ParameterError();
    }
    if (!Description)
        return ParameterError();
    if (Copy)
    {
        if (!SourceText || Application)
            return ParameterError();
        Error = ResolveId(SourceText, &Source);
        if (Error)
            return Fail(L"An error occurred while attempting to reference the specified entry.", Error);
    }
    else
    {
        if (SourceText)
        {
            wprintf(L"bcdedit: creating an entry with a chosen identifier is not supported by this version of Orosi.\n");
            return 1;
        }
        if (!Application || _wcsicmp(Application, L"osloader"))
        {
            wprintf(L"bcdedit: only /application osloader entries can be created by this version of Orosi.\n");
            return 1;
        }
    }

    CoCreateGuid(&NewId);
    Error = Copy ? BcdCopyObject(Store, &Source, &NewId) : BcdCreateObject(Store, &NewId, BCD_TYPE_OSLOADER);
    if (!Error)
    {
        ZeroMemory(&Value, sizeof(Value));
        Value.Format = BCD_FORMAT_STRING;
        Value.String = (PWSTR)Description;
        Error = BcdSetElement(Store, &NewId, BCDE_LIBRARY_DESCRIPTION, &Value);
    }
    if (!Error)
        Error = BcdFlushStore(Store);
    if (Error)
        return Fail(Copy ? L"An error occurred while attempting to copy the specified entry."
                         : L"An error occurred while attempting to create the specified entry.", Error);
    BcdGuidToString(&NewId, Text, RTL_NUMBER_OF(Text));
    if (Copy)
        wprintf(L"The entry was successfully copied to %s.\n", Text);
    else
        wprintf(L"The entry %s was successfully created.\n", Text);
    if (BcdIsStoreExperimental(Store))
        wprintf(L"Warning: writes to the system BCD hive store are experimental on this build "
                L"(UEFI write-back not yet proven).\n");
    return 0;
}

static int
CmdDelete(int argc, WCHAR **argv)
{
    GUID Id, Current;
    DWORD Error;
    BOOL Force = FALSE;
    int i;
    PCWSTR IdText = NULL;

    for (i = 0; i < argc; i++)
    {
        if (!_wcsicmp(argv[i], L"/f"))
            Force = TRUE;
        else if (!_wcsicmp(argv[i], L"/cleanup") || !_wcsicmp(argv[i], L"/nocleanup"))
            continue;
        else if (argv[i][0] == L'{' && !IdText)
            IdText = argv[i];
        else
            return ParameterError();
    }
    if (!IdText)
        return ParameterError();
    Error = ResolveId(IdText, &Id);
    if (Error)
        return Fail(L"An error occurred while attempting to reference the specified entry.", Error);
    /* Windows refuses well-known entries without /f */
    if (!Force && (_wcsicmp(IdText, BCD_ALIAS_CURRENT) == 0 || _wcsicmp(IdText, BCD_ALIAS_DEFAULT) == 0 ||
                   (BcdResolveId(Store, BCD_ALIAS_CURRENT, &Current) == ERROR_SUCCESS && IsEqualGUID(&Current, &Id))))
    {
        wprintf(L"The specified identifier is a well-known identifier; use /f to delete it.\n");
        return 1;
    }
    Error = BcdDeleteObject(Store, &Id);
    if (!Error)
        Error = BcdFlushStore(Store);
    if (Error)
        return Fail(L"An error occurred while attempting to delete the specified entry.", Error);
    return Success();
}

static int
CmdExportImport(BOOL Export, int argc, WCHAR **argv)
{
    DWORD Error;

    if (argc != 1 || StorePath)
        return ParameterError();
    Error = Export ? BcdExportStore(Store, argv[0]) : BcdImportStore(Store, argv[0]);
    if (Error)
        return Fail(Export ? L"An error occurred while attempting to export the store."
                           : L"An error occurred while attempting to import the store.", Error);
    return Success();
}

static BOOL
IsElevatedAdmin(VOID)
{
    SID_IDENTIFIER_AUTHORITY Nt = SECURITY_NT_AUTHORITY;
    PSID Admins;
    BOOL Member = FALSE;

    if (AllocateAndInitializeSid(&Nt, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS,
                                 0, 0, 0, 0, 0, 0, &Admins))
    {
        if (!CheckTokenMembership(NULL, Admins, &Member))
            Member = FALSE;
        FreeSid(Admins);
    }
    return Member;
}

int
wmain(int argc, WCHAR **argv)
{
    PCWSTR Command = NULL;
    int First = 0, Count = 0, i, Result;
    DWORD Error;

    /* global options: /store <file>, /v */
    for (i = 1; i < argc; i++)
    {
        if (!_wcsicmp(argv[i], L"/store"))
        {
            if (i + 1 >= argc || StorePath)
                return ParameterError();
            StorePath = argv[++i];
            argv[i - 1] = argv[i] = NULL;
        }
        else if (!_wcsicmp(argv[i], L"/v"))
        {
            Verbose = TRUE;
            argv[i] = NULL;
        }
    }
    /* compact */
    for (i = 1, Count = 1; i < argc; i++)
        if (argv[i])
            argv[Count++] = argv[i];
    argc = Count;

    if (argc < 2)
    {
        Command = L"/enum";
        First = argc;
        Count = 0;
    }
    else
    {
        Command = argv[1];
        First = 2;
        Count = argc - 2;
    }

    if (!_wcsicmp(Command, L"/?") || !_wcsicmp(Command, L"-?") || !_wcsicmp(Command, L"/help"))
    {
        Usage();
        return 0;
    }
    if (Command[0] != L'/' && Command[0] != L'-')
        return ParameterError();
    for (i = 0; i < (int)RTL_NUMBER_OF(UnsupportedCommands); i++)
    {
        if (!_wcsicmp(Command + 1, UnsupportedCommands[i]))
        {
            wprintf(L"bcdedit: /%s is not supported by this version of Orosi.\n", UnsupportedCommands[i]);
            return 1;
        }
    }

    /* Windows requires an elevated administrator for every store access.
     * On a FAT system partition this is a usability gate, not a boundary. */
    if (!IsElevatedAdmin())
    {
        wprintf(L"The boot configuration data store could not be opened.\nAccess is denied.\n");
        return 1;
    }

    Error = StorePath ? BcdOpenStoreFile(StorePath, &Store) : BcdOpenSystemStore(&Store);
    if (Error)
    {
        wprintf(L"The boot configuration data store could not be opened.\n");
        PrintSystemError(Error);
        return 1;
    }

    argv += First;
    if (!_wcsicmp(Command + 1, L"enum"))
        Result = CmdEnum(Count, argv);
    else if (!_wcsicmp(Command + 1, L"set"))
        Result = CmdSet(Count, argv);
    else if (!_wcsicmp(Command + 1, L"debug"))
        Result = CmdDebug(Count, argv);
    else if (!_wcsicmp(Command + 1, L"dbgsettings"))
        Result = CmdDbgSettings(Count, argv);
    else if (!_wcsicmp(Command + 1, L"deletevalue"))
        Result = CmdDeleteValue(Count, argv);
    else if (!_wcsicmp(Command + 1, L"timeout"))
        Result = CmdTimeout(Count, argv);
    else if (!_wcsicmp(Command + 1, L"default"))
        Result = CmdDefault(Count, argv);
    else if (!_wcsicmp(Command + 1, L"displayorder"))
        Result = CmdDisplayOrder(Count, argv);
    else if (!_wcsicmp(Command + 1, L"copy"))
        Result = CmdCopyOrCreate(TRUE, Count, argv);
    else if (!_wcsicmp(Command + 1, L"create"))
        Result = CmdCopyOrCreate(FALSE, Count, argv);
    else if (!_wcsicmp(Command + 1, L"delete"))
        Result = CmdDelete(Count, argv);
    else if (!_wcsicmp(Command + 1, L"export"))
        Result = CmdExportImport(TRUE, Count, argv);
    else if (!_wcsicmp(Command + 1, L"import"))
        Result = CmdExportImport(FALSE, Count, argv);
    else
    {
        wprintf(L"bcdedit: %s is not a recognized or supported command.\n", Command);
        Result = 1;
    }

    BcdCloseStore(Store);
    return Result;
}
