/*
 * PROJECT:     Orosi NT Layer
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Module queries that do not wait for the loader lock
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include <ntdll.h>

#define NDEBUG
#include <debug.h>

#define MAX_FORWARDER_LENGTH    256
#define MAX_FORWARDER_DEPTH     16

/*
 * Guards the links of the module lists, the flags for a processed entry and a called DllMain, and the
 * forwarder references.
 * The loader writes them with the loader lock held as well. Order: loader lock, then this lock;
 * no loader, heap or user code may run under it.
 */
static RTL_CRITICAL_SECTION LdrpModuleListLock = { NULL, -1, 0, 0, 0, 0 };

VOID
NTAPI
LdrpInitializeModuleListLock(VOID)
{
    RtlInitializeCriticalSection(&LdrpModuleListLock);
}

VOID
NTAPI
LdrpLockModuleList(VOID)
{
    RtlEnterCriticalSection(&LdrpModuleListLock);
}

VOID
NTAPI
LdrpUnlockModuleList(VOID)
{
    RtlLeaveCriticalSection(&LdrpModuleListLock);
}

/* A thread inside the loader keeps using the paths under the loader lock */
static
BOOLEAN
LdrpCanQueryModules(VOID)
{
    return !LdrpInLdrInit && !LdrpShutdownInProgress && !RtlIsCriticalSectionLockedByThread(&LdrpLoaderLock);
}

/* Not on its way out */
static
BOOLEAN
LdrpIsModuleReferenced(
    _In_ PLDR_DATA_TABLE_ENTRY LdrEntry)
{
    return LdrEntry->InMemoryOrderLinks.Flink && LdrEntry->LoadCount;
}

/* DllMain has returned; until then only the loading thread gets at the exports, as on Windows */
static
BOOLEAN
LdrpIsModuleInitialized(
    _In_ PLDR_DATA_TABLE_ENTRY LdrEntry)
{
    if (!LdrpIsModuleReferenced(LdrEntry) || !(LdrEntry->Flags & LDRP_ENTRY_PROCESSED))
        return FALSE;

    return !LdrEntry->EntryPoint ||
           !(LdrEntry->Flags & LDRP_IMAGE_DLL) ||
           (LdrEntry->Flags & LDRP_PROCESS_ATTACH_CALLED);
}

static
PLDR_DATA_TABLE_ENTRY
LdrpFindListedModuleByBase(
    _In_ PVOID BaseAddress)
{
    PLIST_ENTRY ListHead = &NtCurrentPeb()->Ldr->InLoadOrderModuleList, Entry;
    PLDR_DATA_TABLE_ENTRY LdrEntry;

    for (Entry = ListHead->Flink; Entry != ListHead; Entry = Entry->Flink)
    {
        LdrEntry = CONTAINING_RECORD(Entry, LDR_DATA_TABLE_ENTRY, InLoadOrderLinks);
        if (LdrEntry->DllBase == BaseAddress)
            return LdrEntry;
    }
    return NULL;
}

static
PLDR_DATA_TABLE_ENTRY
LdrpFindListedModuleByName(
    _In_ PUNICODE_STRING Name,
    _In_ BOOLEAN FullName)
{
    PLIST_ENTRY ListHead = &NtCurrentPeb()->Ldr->InLoadOrderModuleList, Entry;
    PLDR_DATA_TABLE_ENTRY LdrEntry;

    for (Entry = ListHead->Flink; Entry != ListHead; Entry = Entry->Flink)
    {
        LdrEntry = CONTAINING_RECORD(Entry, LDR_DATA_TABLE_ENTRY, InLoadOrderLinks);
        if (!FullName && (LdrEntry->Flags & LDRP_REDIRECTED))
            continue;
        if (RtlEqualUnicodeString(Name, FullName ? &LdrEntry->FullDllName : &LdrEntry->BaseDllName, TRUE))
            return LdrEntry;
    }
    return NULL;
}

/* FALSE: only the loader can answer */
BOOLEAN
NTAPI
LdrpQueryDllHandle(
    _In_opt_ PWSTR DllPath,
    _In_ PUNICODE_STRING DllName,
    _In_ BOOLEAN Redirected,
    _Out_ PVOID *DllHandle,
    _Out_ PNTSTATUS Status)
{
    PLDR_DATA_TABLE_ENTRY LdrEntry;
    BOOLEAN FullName = Redirected, Answered;
    USHORT i;

    if (!LdrpCanQueryModules())
        return FALSE;

    for (i = 0; i < DllName->Length / sizeof(WCHAR) && !FullName; i++)
        FullName = DllName->Buffer[i] == L'\\' || DllName->Buffer[i] == L'/';

    /* This search path stands for "loaded under that base name", which no path matches */
    if (FullName && !Redirected && (ULONG_PTR)DllPath == 1)
    {
        *Status = STATUS_DLL_NOT_FOUND;
        return TRUE;
    }

    LdrpLockModuleList();
    LdrEntry = LdrpFindListedModuleByName(DllName, FullName);
    if (LdrEntry)
    {
        Answered = LdrpIsModuleReferenced(LdrEntry);
        *DllHandle = Answered ? LdrEntry->DllBase : NULL;
        *Status = STATUS_SUCCESS;
    }
    else
    {
        /* Another path may still lead to the file of a loaded module */
        Answered = !FullName;
        *Status = STATUS_DLL_NOT_FOUND;
    }
    LdrpUnlockModuleList();

    return Answered;
}

/*
 * Looks a name or an ordinal up in one module. A forwarder comes back in Forwarder, which may be
 * the buffer that holds Name; Function is 0 then.
 */
static
BOOLEAN
LdrpQueryExport(
    _In_ PVOID BaseAddress,
    _In_opt_ PCSTR Name,
    _In_ ULONG Ordinal,
    _Out_ PULONG_PTR Function,
    _Out_writes_(MAX_FORWARDER_LENGTH) PSTR Forwarder,
    _Out_ PNTSTATUS Status)
{
    PIMAGE_EXPORT_DIRECTORY ExportDirectory;
    PLDR_DATA_TABLE_ENTRY LdrEntry;
    ULONG ExportSize, Index, i;
    PULONG Functions;
    PCSTR Source;

    LdrEntry = LdrpFindListedModuleByBase(BaseAddress);
    if (!LdrEntry || !LdrpIsModuleInitialized(LdrEntry))
        return FALSE;

    ExportDirectory = RtlImageDirectoryEntryToData(BaseAddress, TRUE, IMAGE_DIRECTORY_ENTRY_EXPORT, &ExportSize);
    if (!ExportDirectory)
    {
        *Status = STATUS_PROCEDURE_NOT_FOUND;
        return TRUE;
    }

    if (Name)
    {
        Index = LdrpNameToOrdinal((PSTR)Name,
                                  ExportDirectory->NumberOfNames,
                                  BaseAddress,
                                  (PULONG)((ULONG_PTR)BaseAddress + ExportDirectory->AddressOfNames),
                                  (PUSHORT)((ULONG_PTR)BaseAddress + ExportDirectory->AddressOfNameOrdinals));
    }
    else
    {
        Index = (USHORT)(IMAGE_ORDINAL(Ordinal) - ExportDirectory->Base);
    }

    Functions = (PULONG)((ULONG_PTR)BaseAddress + ExportDirectory->AddressOfFunctions);
    if (Index >= ExportDirectory->NumberOfFunctions || !Functions[Index])
    {
        *Status = Name ? STATUS_ENTRYPOINT_NOT_FOUND : STATUS_ORDINAL_NOT_FOUND;
        return TRUE;
    }

    *Status = STATUS_SUCCESS;
    *Function = (ULONG_PTR)BaseAddress + Functions[Index];
    if (*Function <= (ULONG_PTR)ExportDirectory || *Function >= (ULONG_PTR)ExportDirectory + ExportSize)
    {
        LdrpArchSnapExport(BaseAddress, NULL, Function);
        return TRUE;
    }

#if LDRP_CHPE_IMPORT_REDIRECTION
    /* The target depends on the ABI of the exporting image */
    return FALSE;
#else
    Source = (PCSTR)*Function;
    *Function = 0;
    for (i = 0; i < MAX_FORWARDER_LENGTH; i++)
    {
        Forwarder[i] = Source[i];
        if (!Source[i])
            return TRUE;
    }
    return FALSE;
#endif
}

/* Only a target that is pinned or already referenced by the exporting module; a new reference is the loader's job */
static
PVOID
LdrpQueryForwarderTarget(
    _In_ PVOID OwnerBase,
    _In_ PCSTR ModuleName,
    _In_ USHORT ModuleNameLength)
{
    WCHAR NameBuffer[MAX_FORWARDER_LENGTH + 4], RedirectBuffer[MAX_PATH];
    UNICODE_STRING Name, Redirect;
    PUNICODE_STRING Target = &Name;
    PLDR_DATA_TABLE_ENTRY LdrEntry;
    BOOLEAN Redirected = FALSE, ApiSetRedirected = FALSE;
    PVOID TargetBase = NULL;
    ANSI_STRING AnsiName;

    AnsiName.Buffer = (PSTR)ModuleName;
    AnsiName.Length = AnsiName.MaximumLength = ModuleNameLength;
    RtlInitEmptyUnicodeString(&Name, NameBuffer, sizeof(NameBuffer));
    RtlInitEmptyUnicodeString(&Redirect, RedirectBuffer, sizeof(RedirectBuffer));
    if (!NT_SUCCESS(RtlAnsiStringToUnicodeString(&Name, &AnsiName, FALSE)) ||
        !NT_SUCCESS(LdrpApplyFileNameRedirection(&Name, &LdrApiDefaultExtension, &Redirect, NULL, &Target, &Redirected, &ApiSetRedirected)))
    {
        return NULL;
    }
    if (!Redirected && !NT_SUCCESS(RtlAppendUnicodeStringToString(&Name, &LdrApiDefaultExtension)))
        return NULL;

    LdrpLockModuleList();
    LdrEntry = LdrpFindListedModuleByName(Target, Redirected);
    if (LdrEntry && LdrpIsModuleReferenced(LdrEntry) &&
        (LdrEntry->LoadCount == 0xFFFF || LdrpIsForwarderReferenced(OwnerBase, LdrEntry->DllBase)))
    {
        TargetBase = LdrEntry->DllBase;
    }
    LdrpUnlockModuleList();

    return TargetBase;
}

/* FALSE: only the loader can answer */
BOOLEAN
NTAPI
LdrpQueryProcedureAddress(
    _In_ PVOID BaseAddress,
    _In_opt_ PCSTR Name,
    _In_ ULONG Ordinal,
    _Out_ PVOID *ProcedureAddress,
    _Out_ PNTSTATUS Status)
{
    CHAR Forwarder[MAX_FORWARDER_LENGTH];
    volatile BOOLEAN Answered;
    ULONG_PTR Function = 0;
    ULONG Depth;
    PSTR Dot;

    if (!LdrpCanQueryModules())
        return FALSE;

    for (Depth = 0; Depth < MAX_FORWARDER_DEPTH; Depth++)
    {
        /* The lock keeps the module mapped while its export table is read */
        LdrpLockModuleList();
        _SEH2_TRY
        {
            Answered = LdrpQueryExport(BaseAddress, Name, Ordinal, &Function, Forwarder, Status);
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Answered = FALSE;
        }
        _SEH2_END;
        LdrpUnlockModuleList();

        if (!Answered)
            return FALSE;
        if (!NT_SUCCESS(*Status))
            return Depth == 0;
        if (Function)
        {
            *ProcedureAddress = (PVOID)Function;
            return TRUE;
        }

        Dot = strchr(Forwarder, '.');
        if (!Dot)
            return FALSE;
        BaseAddress = LdrpQueryForwarderTarget(BaseAddress, Forwarder, (USHORT)(Dot - Forwarder));
        if (!BaseAddress)
            return FALSE;

        Name = Dot + 1;
        Ordinal = 0;
        if (*Name == '#')
        {
            if (!NT_SUCCESS(RtlCharToInteger(Name + 1, 0, &Ordinal)) || !Ordinal)
                return FALSE;
            Name = NULL;
        }
    }
    return FALSE;
}
