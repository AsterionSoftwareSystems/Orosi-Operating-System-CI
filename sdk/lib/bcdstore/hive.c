/*
 * PROJECT:     Orosi
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Boot configuration store: BCD hive provider
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 *
 * Layout: Objects\{guid}\Description\Type (REG_DWORD),
 *         Objects\{guid}\Elements\<id %08lx>\Element.
 * Value formats are exactly what bootloader/lib/bcd.c reads:
 *   integer REG_BINARY 8 bytes LE, boolean REG_BINARY 1 byte, string and
 *   object REG_SZ, object list REG_MULTI_SZ, device REG_BINARY.
 */

#include "bcdp.h"
#include <wchar.h>

static LONG BcdpLoadCounter;

static DWORD
HiveOpenObject(PBCD_STORE Store, const GUID *Id, REGSAM Access, HKEY *Key)
{
    WCHAR Name[64], Text[40];

    BcdGuidToString(Id, Text, RTL_NUMBER_OF(Text));
    StringCchPrintfW(Name, RTL_NUMBER_OF(Name), L"Objects\\%s", Text);
    return (DWORD)RegOpenKeyExW(Store->Root, Name, 0, Access, Key);
}

static DWORD
HiveOpenElement(PBCD_STORE Store, const GUID *Id, ULONG Element, BOOLEAN Create, HKEY *Key)
{
    WCHAR Name[96], Text[40];

    BcdGuidToString(Id, Text, RTL_NUMBER_OF(Text));
    StringCchPrintfW(Name, RTL_NUMBER_OF(Name), L"Objects\\%s\\Elements\\%08lx", Text, Element);
    if (Create)
        return (DWORD)RegCreateKeyExW(Store->Root, Name, 0, NULL, 0, KEY_ALL_ACCESS, NULL, Key, NULL);
    return (DWORD)RegOpenKeyExW(Store->Root, Name, 0, KEY_READ, Key);
}

static DWORD
HiveGetObjectType(PBCD_STORE Store, const GUID *Id, ULONG *Type)
{
    DWORD Size = sizeof(*Type), RegType, Error;
    HKEY Key;

    Error = HiveOpenObject(Store, Id, KEY_READ, &Key);
    if (Error)
        return Error == ERROR_FILE_NOT_FOUND ? ERROR_NOT_FOUND : Error;
    Error = (DWORD)RegGetValueW(Key, L"Description", L"Type", RRF_RT_ANY, &RegType, Type, &Size);
    RegCloseKey(Key);
    if (!Error && (RegType != REG_DWORD || Size != sizeof(ULONG)))
        Error = ERROR_INVALID_DATA;
    return Error;
}

static DWORD
HiveEnumerateObjects(PBCD_STORE Store, ULONG Type, GUID **Ids, ULONG *Count)
{
    WCHAR Name[64];
    GUID *List = NULL, Id;
    ULONG Used = 0, Capacity = 0, ObjType;
    DWORD Index, Chars;
    HKEY Objects;
    DWORD Error;

    Error = (DWORD)RegOpenKeyExW(Store->Root, L"Objects", 0, KEY_READ, &Objects);
    if (Error)
        return Error;
    for (Index = 0;; Index++)
    {
        Chars = RTL_NUMBER_OF(Name);
        Error = (DWORD)RegEnumKeyExW(Objects, Index, Name, &Chars, NULL, NULL, NULL, NULL);
        if (Error == ERROR_NO_MORE_ITEMS)
        {
            Error = ERROR_SUCCESS;
            break;
        }
        if (Error)
            break;
        if (!BcdStringToGuid(Name, &Id))
            continue;
        if (Type && (HiveGetObjectType(Store, &Id, &ObjType) || ObjType != Type))
            continue;
        if (Used == Capacity)
        {
            GUID *Grown;
            Capacity = Capacity ? Capacity * 2 : 16;
            Grown = BcdpReAlloc(List, Capacity * sizeof(GUID));
            if (!Grown)
            {
                Error = ERROR_NOT_ENOUGH_MEMORY;
                break;
            }
            List = Grown;
        }
        List[Used++] = Id;
    }
    RegCloseKey(Objects);
    if (Error)
    {
        BcdFree(List);
        return Error;
    }
    *Ids = List;
    *Count = Used;
    return ERROR_SUCCESS;
}

static DWORD
HiveEnumerateElements(PBCD_STORE Store, const GUID *Id, ULONG **Elements, ULONG *Count)
{
    WCHAR Name[16];
    ULONG *List = NULL, Used = 0, Capacity = 0;
    DWORD Index, Chars, Error;
    HKEY Object, Key;
    PWSTR End;

    Error = HiveOpenObject(Store, Id, KEY_READ, &Object);
    if (Error)
        return Error == ERROR_FILE_NOT_FOUND ? ERROR_NOT_FOUND : Error;
    Error = (DWORD)RegOpenKeyExW(Object, L"Elements", 0, KEY_READ, &Key);
    RegCloseKey(Object);
    if (Error)
        return Error;
    for (Index = 0;; Index++)
    {
        Chars = RTL_NUMBER_OF(Name);
        Error = (DWORD)RegEnumKeyExW(Key, Index, Name, &Chars, NULL, NULL, NULL, NULL);
        if (Error == ERROR_NO_MORE_ITEMS)
        {
            Error = ERROR_SUCCESS;
            break;
        }
        if (Error == ERROR_MORE_DATA)
            continue;
        if (Error)
            break;
        if (Used == Capacity)
        {
            ULONG *Grown;
            Capacity = Capacity ? Capacity * 2 : 16;
            Grown = BcdpReAlloc(List, Capacity * sizeof(ULONG));
            if (!Grown)
            {
                Error = ERROR_NOT_ENOUGH_MEMORY;
                break;
            }
            List = Grown;
        }
        List[Used] = wcstoul(Name, &End, 16);
        if (*End == UNICODE_NULL && End != Name)
            Used++;
    }
    RegCloseKey(Key);
    if (Error)
    {
        BcdFree(List);
        return Error;
    }
    *Elements = List;
    *Count = Used;
    return ERROR_SUCCESS;
}

static DWORD
HiveGetElement(PBCD_STORE Store, const GUID *Id, ULONG Element, PBCD_VALUE Value)
{
    DWORD Type, Size = 0, Error, i;
    PBYTE Data;
    HKEY Key;

    Error = HiveOpenElement(Store, Id, Element, FALSE, &Key);
    if (Error)
        return Error == ERROR_FILE_NOT_FOUND ? ERROR_NOT_FOUND : Error;
    Error = (DWORD)RegQueryValueExW(Key, L"Element", NULL, &Type, NULL, &Size);
    if (Error)
    {
        RegCloseKey(Key);
        return Error == ERROR_FILE_NOT_FOUND ? ERROR_NOT_FOUND : Error;
    }
    Data = BcdpAlloc(Size + 2 * sizeof(WCHAR));
    if (!Data)
    {
        RegCloseKey(Key);
        return ERROR_NOT_ENOUGH_MEMORY;
    }
    Error = (DWORD)RegQueryValueExW(Key, L"Element", NULL, &Type, Data, &Size);
    RegCloseKey(Key);
    if (Error)
    {
        BcdFree(Data);
        return Error;
    }

    Value->Format = BCD_FORMAT(Element);
    switch (Value->Format)
    {
        case BCD_FORMAT_INTEGER:
            /* bcd.c accepts REG_BINARY of 1-8 bytes */
            if (Type != REG_BINARY || Size == 0 || Size > sizeof(ULONGLONG))
                goto Invalid;
            for (i = 0; i < Size; i++)
                Value->Integer |= (ULONGLONG)Data[i] << (8 * i);
            BcdFree(Data);
            return ERROR_SUCCESS;

        case BCD_FORMAT_BOOLEAN:
            if (Type != REG_BINARY || Size == 0)
                goto Invalid;
            Value->Boolean = Data[0] != 0;
            BcdFree(Data);
            return ERROR_SUCCESS;

        case BCD_FORMAT_STRING:
        case BCD_FORMAT_OBJECT:
            if (Type != REG_SZ)
                goto Invalid;
            Value->String = (PWSTR)Data;
            Value->Length = (ULONG)wcslen(Value->String) + 1;
            return ERROR_SUCCESS;

        case BCD_FORMAT_OBJECTLIST:
            if (Type != REG_MULTI_SZ)
                goto Invalid;
            /* Data has two spare terminators, so the list is always closed */
            Value->String = (PWSTR)Data;
            Value->Length = Size / sizeof(WCHAR);
            return ERROR_SUCCESS;

        default:
            if (Type != REG_BINARY)
                goto Invalid;
            Value->Data = Data;
            Value->Length = Size;
            return ERROR_SUCCESS;
    }

Invalid:
    BcdFree(Data);
    ZeroMemory(Value, sizeof(*Value));
    return ERROR_INVALID_DATA;
}

static SIZE_T
MultiSzBytes(PCWSTR List)
{
    PCWSTR p = List;

    if (!p)
        return 2 * sizeof(WCHAR);
    while (*p)
        p += wcslen(p) + 1;
    return (p - List + 1) * sizeof(WCHAR);
}

static DWORD
HiveSetElement(PBCD_STORE Store, const GUID *Id, ULONG Element, const BCD_VALUE *Value)
{
    UCHAR Integer[8];
    ULONG Type, i;
    DWORD Error;
    HKEY Key;

    Error = HiveGetObjectType(Store, Id, &Type);
    if (Error)
        return Error;
    Error = HiveOpenElement(Store, Id, Element, TRUE, &Key);
    if (Error)
        return Error;

    switch (Value->Format)
    {
        case BCD_FORMAT_INTEGER:
            for (i = 0; i < 8; i++)
                Integer[i] = (UCHAR)(Value->Integer >> (8 * i));
            Error = (DWORD)RegSetValueExW(Key, L"Element", 0, REG_BINARY, Integer, sizeof(Integer));
            break;
        case BCD_FORMAT_BOOLEAN:
            Integer[0] = Value->Boolean ? 1 : 0;
            Error = (DWORD)RegSetValueExW(Key, L"Element", 0, REG_BINARY, Integer, 1);
            break;
        case BCD_FORMAT_STRING:
        case BCD_FORMAT_OBJECT:
            Error = (DWORD)RegSetValueExW(Key, L"Element", 0, REG_SZ, (const BYTE *)Value->String,
                                          (DWORD)((wcslen(Value->String) + 1) * sizeof(WCHAR)));
            break;
        case BCD_FORMAT_OBJECTLIST:
            Error = (DWORD)RegSetValueExW(Key, L"Element", 0, REG_MULTI_SZ,
                                          Value->String ? (const BYTE *)Value->String : (const BYTE *)L"\0",
                                          (DWORD)MultiSzBytes(Value->String));
            break;
        default:
            /* device and integer-list writes are out of scope for this provider */
            Error = ERROR_NOT_SUPPORTED;
            break;
    }
    RegCloseKey(Key);
    return Error;
}

static DWORD
HiveDeleteElement(PBCD_STORE Store, const GUID *Id, ULONG Element)
{
    WCHAR Name[16];
    HKEY Object;
    DWORD Error;

    Error = HiveOpenObject(Store, Id, KEY_ALL_ACCESS, &Object);
    if (Error)
        return Error == ERROR_FILE_NOT_FOUND ? ERROR_NOT_FOUND : Error;
    StringCchPrintfW(Name, RTL_NUMBER_OF(Name), L"Elements\\%08lx", Element);
    Error = (DWORD)RegDeleteKeyW(Object, Name);
    RegCloseKey(Object);
    return Error == ERROR_FILE_NOT_FOUND ? ERROR_NOT_FOUND : Error;
}

static DWORD
HiveCreateObject(PBCD_STORE Store, const GUID *Id, ULONG Type)
{
    WCHAR Name[96], Text[40];
    HKEY Key;
    DWORD Error, Disposition;

    BcdGuidToString(Id, Text, RTL_NUMBER_OF(Text));
    StringCchPrintfW(Name, RTL_NUMBER_OF(Name), L"Objects\\%s\\Description", Text);
    Error = (DWORD)RegCreateKeyExW(Store->Root, Name, 0, NULL, 0, KEY_ALL_ACCESS, NULL, &Key, &Disposition);
    if (Error)
        return Error;
    if (Disposition == REG_OPENED_EXISTING_KEY)
    {
        RegCloseKey(Key);
        return ERROR_ALREADY_EXISTS;
    }
    Error = (DWORD)RegSetValueExW(Key, L"Type", 0, REG_DWORD, (const BYTE *)&Type, sizeof(Type));
    RegCloseKey(Key);
    if (Error)
        return Error;
    StringCchPrintfW(Name, RTL_NUMBER_OF(Name), L"Objects\\%s\\Elements", Text);
    Error = (DWORD)RegCreateKeyExW(Store->Root, Name, 0, NULL, 0, KEY_ALL_ACCESS, NULL, &Key, NULL);
    if (!Error)
        RegCloseKey(Key);
    return Error;
}

static DWORD
HiveCopyObject(PBCD_STORE Store, const GUID *Source, const GUID *NewId)
{
    WCHAR From[64], To[64], Text[40];
    HKEY Src, Dst = NULL;
    DWORD Error, Disposition;

    BcdGuidToString(Source, Text, RTL_NUMBER_OF(Text));
    StringCchPrintfW(From, RTL_NUMBER_OF(From), L"Objects\\%s", Text);
    BcdGuidToString(NewId, Text, RTL_NUMBER_OF(Text));
    StringCchPrintfW(To, RTL_NUMBER_OF(To), L"Objects\\%s", Text);

    Error = (DWORD)RegOpenKeyExW(Store->Root, From, 0, KEY_READ, &Src);
    if (Error)
        return Error == ERROR_FILE_NOT_FOUND ? ERROR_NOT_FOUND : Error;
    Error = (DWORD)RegCreateKeyExW(Store->Root, To, 0, NULL, 0, KEY_ALL_ACCESS, NULL, &Dst, &Disposition);
    if (!Error && Disposition == REG_OPENED_EXISTING_KEY)
        Error = ERROR_ALREADY_EXISTS;
    if (!Error)
        Error = (DWORD)RegCopyTreeW(Src, NULL, Dst);
    if (Dst)
        RegCloseKey(Dst);
    RegCloseKey(Src);
    return Error;
}

static DWORD
HiveDeleteObject(PBCD_STORE Store, const GUID *Id)
{
    WCHAR Name[64], Text[40];
    DWORD Error;

    if (BcdpGuidIsBootmgr(Id))
        return ERROR_NOT_SUPPORTED;
    BcdGuidToString(Id, Text, RTL_NUMBER_OF(Text));
    StringCchPrintfW(Name, RTL_NUMBER_OF(Name), L"Objects\\%s", Text);
    Error = (DWORD)RegDeleteTreeW(Store->Root, Name);
    if (Error)
        return Error == ERROR_FILE_NOT_FOUND ? ERROR_NOT_FOUND : Error;
    return (DWORD)RegDeleteKeyW(Store->Root, Name);
}

static DWORD
HiveFlush(PBCD_STORE Store)
{
    return (DWORD)RegFlushKey(Store->Root);
}

static DWORD
HiveCurrent(PBCD_STORE Store, GUID *Id)
{
    UNREFERENCED_PARAMETER(Store);
    return BcdpQueryBootIdentifier(Id);
}

static VOID
HiveClose(PBCD_STORE Store)
{
    if (Store->Root)
    {
        RegFlushKey(Store->Root);
        RegCloseKey(Store->Root);
        Store->Root = NULL;
    }
    if (Store->LoadedKey[0])
    {
        RegUnLoadKeyW(HKEY_LOCAL_MACHINE, Store->LoadedKey);
        Store->LoadedKey[0] = UNICODE_NULL;
    }
}

const BCD_PROVIDER BcdHiveProvider =
{
    HiveEnumerateObjects, HiveGetObjectType, HiveCreateObject, HiveCopyObject, HiveDeleteObject,
    HiveEnumerateElements, HiveGetElement, HiveSetElement, HiveDeleteElement,
    HiveFlush, HiveCurrent, HiveClose
};

DWORD
BcdpHiveOpen(PBCD_STORE Store, PCWSTR File)
{
    DWORD Error;

    Store->Provider = &BcdHiveProvider;
    Store->Kind = BcdProviderHive;
    BcdpEnableBackupRestore();

    if (!File)
    {
        /* The system store: the hive smss mounted for the boot manager */
        StringCchCopyW(Store->Path, RTL_NUMBER_OF(Store->Path), L"\\Registry\\Machine\\BCD00000000");
        Error = (DWORD)RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"BCD00000000", 0, KEY_ALL_ACCESS, &Store->Root);
        if (Error == ERROR_ACCESS_DENIED)
            Error = (DWORD)RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"BCD00000000", 0, KEY_READ, &Store->Root);
        /* bootmgr booted but the hive is not mounted: report, never redirect */
        return Error == ERROR_FILE_NOT_FOUND ? ERROR_PATH_NOT_FOUND : Error;
    }

    StringCchCopyW(Store->Path, RTL_NUMBER_OF(Store->Path), File);
    StringCchPrintfW(Store->LoadedKey, RTL_NUMBER_OF(Store->LoadedKey), L"BCDSTORE_%lu_%ld",
                     GetCurrentProcessId(), InterlockedIncrement(&BcdpLoadCounter));
    Error = (DWORD)RegLoadKeyW(HKEY_LOCAL_MACHINE, Store->LoadedKey, File);
    if (Error)
    {
        Store->LoadedKey[0] = UNICODE_NULL;
        return Error;
    }
    Error = (DWORD)RegOpenKeyExW(HKEY_LOCAL_MACHINE, Store->LoadedKey, 0, KEY_ALL_ACCESS, &Store->Root);
    if (Error)
    {
        RegUnLoadKeyW(HKEY_LOCAL_MACHINE, Store->LoadedKey);
        Store->LoadedKey[0] = UNICODE_NULL;
    }
    return Error;
}
