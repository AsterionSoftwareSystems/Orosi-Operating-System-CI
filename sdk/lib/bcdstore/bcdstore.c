/*
 * PROJECT:     Orosi
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Boot configuration store: store selection and dispatch
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "bcdp.h"

const GUID BcdpBootmgrGuid =
    { 0x9dea862c, 0x5cdd, 0x4e70, { 0xac, 0xc1, 0xf3, 0x2b, 0x34, 0x4d, 0x47, 0x95 } };
static const GUID BcdpDbgSettingsGuid =
    { 0x4636856e, 0x540f, 0x4170, { 0xa1, 0x30, 0xa8, 0x47, 0x76, 0xf4, 0xc6, 0x54 } };

#define BCD_MUTEX_NAME L"Global\\OrosiBootConfigurationStore"
#define SYSTEM_BOOT_ENVIRONMENT_INFORMATION_CLASS 90

static HANDLE BcdpMutex;

PVOID
BcdpAlloc(SIZE_T Size)
{
    return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Size ? Size : 1);
}

PVOID
BcdpReAlloc(PVOID Buffer, SIZE_T Size)
{
    if (!Buffer)
        return BcdpAlloc(Size);
    return HeapReAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Buffer, Size ? Size : 1);
}

VOID
BcdFree(PVOID Buffer)
{
    if (Buffer)
        HeapFree(GetProcessHeap(), 0, Buffer);
}

PWSTR
BcdpDupString(PCWSTR Text)
{
    SIZE_T Chars = wcslen(Text) + 1;
    PWSTR Copy = BcdpAlloc(Chars * sizeof(WCHAR));

    if (Copy)
        CopyMemory(Copy, Text, Chars * sizeof(WCHAR));
    return Copy;
}

VOID
BcdFreeValue(PBCD_VALUE Value)
{
    BcdFree(Value->String);
    BcdFree(Value->Data);
    ZeroMemory(Value, sizeof(*Value));
}

BOOLEAN
BcdpGuidIsBootmgr(const GUID *Id)
{
    return IsEqualGUID(Id, &BcdpBootmgrGuid);
}

VOID
BcdGuidToString(const GUID *Id, PWSTR Buffer, SIZE_T Chars)
{
    StringCchPrintfW(Buffer, Chars, L"{%08lx-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x}",
                     Id->Data1, Id->Data2, Id->Data3, Id->Data4[0], Id->Data4[1], Id->Data4[2],
                     Id->Data4[3], Id->Data4[4], Id->Data4[5], Id->Data4[6], Id->Data4[7]);
}

BOOLEAN
BcdStringToGuid(PCWSTR Text, GUID *Id)
{
    UCHAR Bytes[16] = { 0 };
    ULONG Nibbles = 0, Digit, i;

    if (!Text || *Text++ != L'{')
        return FALSE;
    for (; *Text && *Text != L'}'; Text++)
    {
        if (*Text == L'-')
        {
            /* dashes only at the canonical positions */
            if (Nibbles != 8 && Nibbles != 12 && Nibbles != 16 && Nibbles != 20)
                return FALSE;
            continue;
        }
        if (*Text >= L'0' && *Text <= L'9') Digit = *Text - L'0';
        else if (*Text >= L'a' && *Text <= L'f') Digit = *Text - L'a' + 10;
        else if (*Text >= L'A' && *Text <= L'F') Digit = *Text - L'A' + 10;
        else return FALSE;
        if (Nibbles >= 32)
            return FALSE;
        Bytes[Nibbles / 2] |= (UCHAR)(Digit << ((Nibbles & 1) ? 0 : 4));
        Nibbles++;
    }
    if (Nibbles != 32 || *Text != L'}' || Text[1] != UNICODE_NULL)
        return FALSE;

    Id->Data1 = ((ULONG)Bytes[0] << 24) | ((ULONG)Bytes[1] << 16) | ((ULONG)Bytes[2] << 8) | Bytes[3];
    Id->Data2 = (USHORT)((Bytes[4] << 8) | Bytes[5]);
    Id->Data3 = (USHORT)((Bytes[6] << 8) | Bytes[7]);
    for (i = 0; i < 8; i++)
        Id->Data4[i] = Bytes[8 + i];
    return TRUE;
}

/* ---- SHA-1 (RFC 3174), used only for name-based UUIDs (RFC 4122 v5) ---- */

typedef struct _SHA1_CTX
{
    ULONG State[5];
    ULONGLONG Bits;
    UCHAR Block[64];
    ULONG Used;
} SHA1_CTX;

#define ROL(x, n) (((x) << (n)) | ((x) >> (32 - (n))))

static VOID
Sha1Block(SHA1_CTX *Ctx)
{
    ULONG W[80], A, B, C, D, E, T, i;

    for (i = 0; i < 16; i++)
        W[i] = ((ULONG)Ctx->Block[i * 4] << 24) | ((ULONG)Ctx->Block[i * 4 + 1] << 16) |
               ((ULONG)Ctx->Block[i * 4 + 2] << 8) | Ctx->Block[i * 4 + 3];
    for (; i < 80; i++)
        W[i] = ROL(W[i - 3] ^ W[i - 8] ^ W[i - 14] ^ W[i - 16], 1);

    A = Ctx->State[0]; B = Ctx->State[1]; C = Ctx->State[2]; D = Ctx->State[3]; E = Ctx->State[4];
    for (i = 0; i < 80; i++)
    {
        if (i < 20)      T = ((B & C) | (~B & D)) + 0x5A827999;
        else if (i < 40) T = (B ^ C ^ D) + 0x6ED9EBA1;
        else if (i < 60) T = ((B & C) | (B & D) | (C & D)) + 0x8F1BBCDC;
        else             T = (B ^ C ^ D) + 0xCA62C1D6;
        T += ROL(A, 5) + E + W[i];
        E = D; D = C; C = ROL(B, 30); B = A; A = T;
    }
    Ctx->State[0] += A; Ctx->State[1] += B; Ctx->State[2] += C; Ctx->State[3] += D; Ctx->State[4] += E;
}

static VOID
Sha1Update(SHA1_CTX *Ctx, const UCHAR *Data, SIZE_T Length)
{
    while (Length--)
    {
        Ctx->Block[Ctx->Used++] = *Data++;
        Ctx->Bits += 8;
        if (Ctx->Used == 64)
        {
            Sha1Block(Ctx);
            Ctx->Used = 0;
        }
    }
}

static VOID
Sha1Final(SHA1_CTX *Ctx, UCHAR Digest[20])
{
    ULONGLONG Bits = Ctx->Bits;
    UCHAR Pad = 0x80, Zero = 0, Len[8];
    ULONG i;

    Sha1Update(Ctx, &Pad, 1);
    while (Ctx->Used != 56)
        Sha1Update(Ctx, &Zero, 1);
    for (i = 0; i < 8; i++)
        Len[i] = (UCHAR)(Bits >> (56 - 8 * i));
    Sha1Update(Ctx, Len, 8);
    for (i = 0; i < 20; i++)
        Digest[i] = (UCHAR)(Ctx->State[i / 4] >> (24 - 8 * (i % 4)));
}

VOID
BcdpUuidV5(const GUID *Namespace, PCSTR Name, SIZE_T Length, GUID *Out)
{
    SHA1_CTX Ctx = { { 0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0 }, 0, { 0 }, 0 };
    UCHAR Ns[16], Digest[20];
    ULONG i;

    /* RFC 4122: namespace in network byte order */
    Ns[0] = (UCHAR)(Namespace->Data1 >> 24); Ns[1] = (UCHAR)(Namespace->Data1 >> 16);
    Ns[2] = (UCHAR)(Namespace->Data1 >> 8);  Ns[3] = (UCHAR)Namespace->Data1;
    Ns[4] = (UCHAR)(Namespace->Data2 >> 8);  Ns[5] = (UCHAR)Namespace->Data2;
    Ns[6] = (UCHAR)(Namespace->Data3 >> 8);  Ns[7] = (UCHAR)Namespace->Data3;
    CopyMemory(&Ns[8], Namespace->Data4, 8);

    Sha1Update(&Ctx, Ns, sizeof(Ns));
    Sha1Update(&Ctx, (const UCHAR *)Name, Length);
    Sha1Final(&Ctx, Digest);

    Digest[6] = (Digest[6] & 0x0F) | 0x50;
    Digest[8] = (Digest[8] & 0x3F) | 0x80;
    Out->Data1 = ((ULONG)Digest[0] << 24) | ((ULONG)Digest[1] << 16) | ((ULONG)Digest[2] << 8) | Digest[3];
    Out->Data2 = (USHORT)((Digest[4] << 8) | Digest[5]);
    Out->Data3 = (USHORT)((Digest[6] << 8) | Digest[7]);
    for (i = 0; i < 8; i++)
        Out->Data4[i] = Digest[8 + i];
}

/* ---- locking and privileges ---- */

DWORD
BcdpLock(VOID)
{
    DWORD Wait;

    if (!BcdpMutex)
    {
        HANDLE Mutex = CreateMutexW(NULL, FALSE, BCD_MUTEX_NAME);
        if (!Mutex)
            Mutex = CreateMutexW(NULL, FALSE, L"OrosiBootConfigurationStore");
        if (!Mutex)
            return GetLastError();
        if (InterlockedCompareExchangePointer(&BcdpMutex, Mutex, NULL) != NULL)
            CloseHandle(Mutex);
    }
    Wait = WaitForSingleObject(BcdpMutex, 30000);
    if (Wait == WAIT_OBJECT_0 || Wait == WAIT_ABANDONED)
        return ERROR_SUCCESS;
    return Wait == WAIT_TIMEOUT ? ERROR_TIMEOUT : GetLastError();
}

VOID
BcdpUnlock(VOID)
{
    ReleaseMutex(BcdpMutex);
}

static VOID
BcdpEnablePrivilege(HANDLE Token, PCWSTR Name)
{
    TOKEN_PRIVILEGES Privileges;

    Privileges.PrivilegeCount = 1;
    Privileges.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    if (LookupPrivilegeValueW(NULL, Name, &Privileges.Privileges[0].Luid))
        AdjustTokenPrivileges(Token, FALSE, &Privileges, 0, NULL, NULL);
}

VOID
BcdpEnableBackupRestore(VOID)
{
    HANDLE Token;

    if (OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &Token))
    {
        BcdpEnablePrivilege(Token, L"SeBackupPrivilege");
        BcdpEnablePrivilege(Token, L"SeRestorePrivilege");
        CloseHandle(Token);
    }
}

/* SystemBootEnvironmentInformation.BootIdentifier: the BCD object winload booted */
DWORD
BcdpQueryBootIdentifier(GUID *Id)
{
    typedef LONG (WINAPI *PNTQSI)(ULONG, PVOID, ULONG, PULONG);
    struct { GUID BootIdentifier; ULONG FirmwareType; ULONGLONG BootFlags; } Info;
    PNTQSI NtQuerySystemInformation;
    HMODULE Ntdll = GetModuleHandleW(L"ntdll.dll");
    ULONG Returned;

    NtQuerySystemInformation = Ntdll ? (PNTQSI)(PVOID)GetProcAddress(Ntdll, "NtQuerySystemInformation") : NULL;
    if (!NtQuerySystemInformation)
        return ERROR_PROC_NOT_FOUND;
    ZeroMemory(&Info, sizeof(Info));
    if (NtQuerySystemInformation(SYSTEM_BOOT_ENVIRONMENT_INFORMATION_CLASS, &Info, sizeof(Info), &Returned) < 0)
        return ERROR_NOT_SUPPORTED;
    if (Info.BootIdentifier.Data1 == 0 && Info.BootIdentifier.Data2 == 0 && Info.BootIdentifier.Data3 == 0 &&
        *(ULONGLONG UNALIGNED *)Info.BootIdentifier.Data4 == 0)
        return ERROR_NOT_FOUND;
    *Id = Info.BootIdentifier;
    return ERROR_SUCCESS;
}

/* ---- store selection ---- */

static BOOLEAN
BcdpReadControlLoader(PWSTR Buffer, DWORD Chars)
{
    DWORD Type, Size = Chars * sizeof(WCHAR);
    HKEY Key;
    LONG Error;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control", 0, KEY_QUERY_VALUE, &Key))
        return FALSE;
    Error = RegQueryValueExW(Key, L"SystemBootLoader", NULL, &Type, (PBYTE)Buffer, &Size);
    RegCloseKey(Key);
    if (Error || Type != REG_SZ || Size < sizeof(WCHAR))
        return FALSE;
    Buffer[min(Size / sizeof(WCHAR), Chars - 1)] = UNICODE_NULL;
    return TRUE;
}

static BOOLEAN
BcdpHiveMounted(VOID)
{
    HKEY Key;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"BCD00000000", 0, KEY_READ, &Key))
        return FALSE;
    RegCloseKey(Key);
    return TRUE;
}

/* freeldr.ini on the system partition, fallback the boot volume root */
static VOID
BcdpFreeLoaderPath(PWSTR Path, SIZE_T Chars)
{
    WCHAR Partition[MAX_PATH], Drive[MAX_PATH];
    DWORD Type, Size = sizeof(Partition);
    HKEY Key;

    Path[0] = UNICODE_NULL;
    if (!RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SYSTEM\\Setup", 0, KEY_QUERY_VALUE, &Key))
    {
        if (!RegQueryValueExW(Key, L"SystemPartition", NULL, &Type, (PBYTE)Partition, &Size) && Type == REG_SZ)
        {
            Partition[min(Size / sizeof(WCHAR), RTL_NUMBER_OF(Partition) - 1)] = UNICODE_NULL;
            StringCchPrintfW(Path, Chars, L"\\\\?\\GLOBALROOT%s\\freeldr.ini", Partition);
            if (GetFileAttributesW(Path) == INVALID_FILE_ATTRIBUTES)
                Path[0] = UNICODE_NULL;
        }
        RegCloseKey(Key);
    }
    if (Path[0] == UNICODE_NULL)
    {
        if (!GetEnvironmentVariableW(L"SystemDrive", Drive, RTL_NUMBER_OF(Drive)))
            StringCchCopyW(Drive, RTL_NUMBER_OF(Drive), L"C:");
        StringCchPrintfW(Path, Chars, L"%s\\freeldr.ini", Drive);
    }
}

static BOOLEAN
BcdpIsIniName(PCWSTR Path)
{
    SIZE_T Length = wcslen(Path);
    return Length >= 4 && _wcsicmp(Path + Length - 4, L".ini") == 0;
}

DWORD
BcdOpenSystemStore(PBCD_STORE *Store)
{
    WCHAR Loader[32], Path[MAX_PATH];
    PBCD_STORE New;
    BOOLEAN UseHive;
    DWORD Error;

    New = BcdpAlloc(sizeof(*New));
    if (!New)
        return ERROR_NOT_ENOUGH_MEMORY;
    New->SystemStore = TRUE;

    /* C1: follow the loader that actually booted, not whether a hive is mounted */
    if (BcdpReadControlLoader(Loader, RTL_NUMBER_OF(Loader)) && _wcsicmp(Loader, L"bootmgr") == 0)
    {
        UseHive = TRUE;
        New->Selection = BcdSelectedByLoaderBootmgr;
    }
    else if (BcdpReadControlLoader(Loader, RTL_NUMBER_OF(Loader)) && _wcsicmp(Loader, L"freeldr") == 0)
    {
        UseHive = FALSE;
        New->Selection = BcdSelectedByLoaderFreeLoader;
    }
    else
    {
        UseHive = BcdpHiveMounted();
        New->Selection = BcdSelectedByFallbackRule;
    }

    if (UseHive)
    {
        Error = BcdpHiveOpen(New, NULL);
    }
    else
    {
        BcdpFreeLoaderPath(Path, RTL_NUMBER_OF(Path));
        Error = BcdpFreeLoaderOpen(New, Path);
    }

    if (Error)
    {
        BcdFree(New);
        return Error;
    }
    *Store = New;
    return ERROR_SUCCESS;
}

DWORD
BcdOpenStoreFile(PCWSTR Path, PBCD_STORE *Store)
{
    WCHAR Full[MAX_PATH];
    PBCD_STORE New;
    DWORD Error;

    if (!Path || !*Path)
        return BcdOpenSystemStore(Store);
    if (!GetFullPathNameW(Path, RTL_NUMBER_OF(Full), Full, NULL))
        return GetLastError();
    if (GetFileAttributesW(Full) == INVALID_FILE_ATTRIBUTES)
        return GetLastError();

    New = BcdpAlloc(sizeof(*New));
    if (!New)
        return ERROR_NOT_ENOUGH_MEMORY;
    New->Selection = BcdSelectedByStoreArgument;
    Error = BcdpIsIniName(Full) ? BcdpFreeLoaderOpen(New, Full) : BcdpHiveOpen(New, Full);
    if (Error)
    {
        BcdFree(New);
        return Error;
    }
    *Store = New;
    return ERROR_SUCCESS;
}

VOID
BcdCloseStore(PBCD_STORE Store)
{
    if (!Store)
        return;
    Store->Provider->Close(Store);
    BcdFree(Store);
}

VOID
BcdGetStoreInfo(PBCD_STORE Store, BCD_PROVIDER_KIND *Kind, PCWSTR *Path, BCD_SELECTION *Selection)
{
    if (Kind) *Kind = Store->Kind;
    if (Path) *Path = Store->Path;
    if (Selection) *Selection = Store->Selection;
}

BOOLEAN
BcdIsStoreExperimental(PBCD_STORE Store)
{
    /* C2: system BCD hive write-back to the ESP is not yet proven on a booted
     * UEFI system in the lab. Cleared when the UEFI proof leg passes. */
    return Store->Kind == BcdProviderHive && Store->SystemStore;
}

DWORD
BcdResolveId(PBCD_STORE Store, PCWSTR Text, GUID *Id)
{
    BCD_VALUE Value;
    DWORD Error;

    if (_wcsicmp(Text, BCD_ALIAS_BOOTMGR) == 0)
    {
        *Id = BcdpBootmgrGuid;
        return ERROR_SUCCESS;
    }
    if (_wcsicmp(Text, BCD_ALIAS_DEFAULT) == 0)
    {
        Error = BcdGetElement(Store, &BcdpBootmgrGuid, BCDE_BOOTMGR_DEFAULT, &Value);
        if (Error)
            return Error;
        Error = BcdStringToGuid(Value.String, Id) ? ERROR_SUCCESS : ERROR_INVALID_DATA;
        BcdFreeValue(&Value);
        return Error;
    }
    if (_wcsicmp(Text, BCD_ALIAS_CURRENT) == 0)
    {
        if (!Store->SystemStore)
            return ERROR_NOT_FOUND;
        return Store->Provider->Current(Store, Id);
    }
    if (_wcsicmp(Text, BCD_ALIAS_DBGSETTINGS) == 0)
    {
        /* FreeLoader keeps the debugger switches on each OS entry, so its settings are the running entry's */
        if (Store->Kind == BcdProviderFreeLoader)
            return Store->SystemStore ? Store->Provider->Current(Store, Id) : ERROR_NOT_FOUND;
        *Id = BcdpDbgSettingsGuid;
        return ERROR_SUCCESS;
    }
    return BcdStringToGuid(Text, Id) ? ERROR_SUCCESS : ERROR_INVALID_PARAMETER;
}

DWORD
BcdEnumerateObjects(PBCD_STORE Store, ULONG Type, GUID **Ids, ULONG *Count)
{
    return Store->Provider->EnumerateObjects(Store, Type, Ids, Count);
}

DWORD
BcdGetObjectType(PBCD_STORE Store, const GUID *Id, ULONG *Type)
{
    return Store->Provider->GetObjectType(Store, Id, Type);
}

DWORD
BcdEnumerateElements(PBCD_STORE Store, const GUID *Id, ULONG **Elements, ULONG *Count)
{
    return Store->Provider->EnumerateElements(Store, Id, Elements, Count);
}

DWORD
BcdGetElement(PBCD_STORE Store, const GUID *Id, ULONG Element, PBCD_VALUE Value)
{
    ZeroMemory(Value, sizeof(*Value));
    return Store->Provider->GetElement(Store, Id, Element, Value);
}

#define BCD_LOCKED(Call)                    \
    do {                                    \
        DWORD Error_ = BcdpLock();          \
        if (Error_) return Error_;          \
        Error_ = (Call);                    \
        BcdpUnlock();                       \
        return Error_;                      \
    } while (0)

DWORD
BcdSetElement(PBCD_STORE Store, const GUID *Id, ULONG Element, const BCD_VALUE *Value)
{
    if (Value->Format != BCD_FORMAT(Element))
        return ERROR_INVALID_PARAMETER;
    BCD_LOCKED(Store->Provider->SetElement(Store, Id, Element, Value));
}

DWORD
BcdDeleteElement(PBCD_STORE Store, const GUID *Id, ULONG Element)
{
    BCD_LOCKED(Store->Provider->DeleteElement(Store, Id, Element));
}

DWORD
BcdCreateObject(PBCD_STORE Store, const GUID *Id, ULONG Type)
{
    BCD_LOCKED(Store->Provider->CreateObject(Store, Id, Type));
}

DWORD
BcdCopyObject(PBCD_STORE Store, const GUID *Source, const GUID *NewId)
{
    BCD_LOCKED(Store->Provider->CopyObject(Store, Source, NewId));
}

DWORD
BcdDeleteObject(PBCD_STORE Store, const GUID *Id)
{
    BCD_LOCKED(Store->Provider->DeleteObject(Store, Id));
}

DWORD
BcdFlushStore(PBCD_STORE Store)
{
    BCD_LOCKED(Store->Provider->Flush(Store));
}

DWORD
BcdExportStore(PBCD_STORE Store, PCWSTR File)
{
    LONG Error;

    if (Store->Kind != BcdProviderHive)
        return ERROR_NOT_SUPPORTED;
    BcdpEnableBackupRestore();
    DeleteFileW(File);
    Error = RegSaveKeyW(Store->Root, File, NULL);
    return (DWORD)Error;
}

DWORD
BcdImportStore(PBCD_STORE Store, PCWSTR File)
{
    LONG Error;

    if (Store->Kind != BcdProviderHive)
        return ERROR_NOT_SUPPORTED;
    BcdpEnableBackupRestore();
    Error = BcdpLock();
    if (Error)
        return (DWORD)Error;
    Error = RegRestoreKeyW(Store->Root, File, REG_FORCE_RESTORE);
    if (!Error)
        Error = RegFlushKey(Store->Root);
    BcdpUnlock();
    return (DWORD)Error;
}
