/*
 * PROJECT:         Orosi Kernel
 * LICENSE:         GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:         Build the small (triage) crash dump in memory
 * COPYRIGHT:       Copyright 2026 Leeway Open Software
 */

#include <ntoskrnl.h>
#include <internal/dump.h>
#define NDEBUG
#include <debug.h>

#if defined(_M_AMD64)

#define KDP_SMALL_DUMP_MAX_DRIVERS 512
#define KDP_SMALL_DUMP_MAX_BLOCKS 16
#define KDP_SMALL_DUMP_MAX_STACK (72 * 1024)
#define KDP_SMALL_DUMP_MAX_NAME 64
#define KDP_SMALL_DUMP_OTHER_STACK (24 * 1024)
#define KDP_BUGCHECK_VALUES 5

typedef struct _KDP_SMALL_DUMP
{
    PUCHAR Base;
    ULONG Size;
    ULONG Used;
    ULONG BlockCount;
    TRIAGE_DATA_BLOCK64 Blocks[KDP_SMALL_DUMP_MAX_BLOCKS];
} KDP_SMALL_DUMP, *PKDP_SMALL_DUMP;

/* Everything is read through the debugger path: a damaged pointer must not fault again. */
static BOOLEAN KdpReadCrashMemory(_Out_writes_bytes_(Length) PVOID Buffer, _In_ ULONG64 Address, _In_ ULONG Length)
{
    PUCHAR Target = Buffer;
    BOOLEAN Complete = TRUE;
    ULONG Chunk;

    while (Length != 0)
    {
        Chunk = ((Address & 7) == 0 && Length >= 8) ? 8 : 1;
        if (!NT_SUCCESS(MmDbgCopyMemory(Address, Target, Chunk, MMDBG_COPY_UNSAFE | MMDBG_COPY_CACHED)))
        {
            RtlZeroMemory(Target, Chunk);
            Complete = FALSE;
        }

        Address += Chunk;
        Target += Chunk;
        Length -= Chunk;
    }

    return Complete;
}

/* Returns the file offset of a zeroed area, or 0 if the buffer is full. */
static ULONG KdpReserveSmallDump(_Inout_ PKDP_SMALL_DUMP Dump, _In_ ULONG Length)
{
    ULONG Offset = ALIGN_UP_BY(Dump->Used, 8);

    if (Offset > Dump->Size || Length > Dump->Size - Offset)
        return 0;

    Dump->Used = Offset + Length;
    return Offset;
}

static ULONG KdpAddSmallDumpData(_Inout_ PKDP_SMALL_DUMP Dump, _In_ ULONG64 Address, _In_ ULONG Length)
{
    ULONG Offset = KdpReserveSmallDump(Dump, Length);

    if (Offset != 0)
        KdpReadCrashMemory(Dump->Base + Offset, Address, Length);
    return Offset;
}

static VOID KdpAddSmallDumpBlock(_Inout_ PKDP_SMALL_DUMP Dump, _In_ ULONG64 Address, _In_ ULONG Length)
{
    ULONG Used = Dump->Used;
    ULONG Offset;

    if (Length == 0 || Dump->BlockCount == RTL_NUMBER_OF(Dump->Blocks))
        return;

    Offset = KdpReserveSmallDump(Dump, Length);
    if (Offset == 0)
        return;

    if (!KdpReadCrashMemory(Dump->Base + Offset, Address, Length))
    {
        Dump->Used = Used;
        return;
    }

    Dump->Blocks[Dump->BlockCount].Address = Address;
    Dump->Blocks[Dump->BlockCount].Offset = Offset;
    Dump->Blocks[Dump->BlockCount].Size = Length;
    Dump->BlockCount++;
}

static VOID KdpAddSmallDumpDrivers(_Inout_ PKDP_SMALL_DUMP Dump, _Inout_ PTRIAGE_DUMP64 Triage)
{
    const ULONG64 ListHead = (ULONG64)(ULONG_PTR)&PsLoadedModuleList;
    PTRIAGE_DRIVER_ENTRY64 Entries;
    LDR_DATA_TABLE_ENTRY Module;
    ULONG64 Address;
    ULONG Count = 0;
    ULONG Index;
    ULONG List;
    ULONG Used;

    if (!KdpReadCrashMemory(&Address, ListHead, sizeof(Address)))
        return;

    List = ALIGN_UP_BY(Dump->Used, 8);
    while (Address != ListHead && Count < KDP_SMALL_DUMP_MAX_DRIVERS)
    {
        Used = Dump->Used;
        if (!KdpReserveSmallDump(Dump, sizeof(TRIAGE_DRIVER_ENTRY64)))
            break;

        Entries = (PTRIAGE_DRIVER_ENTRY64)(Dump->Base + List);
        if (!KdpReadCrashMemory(Entries[Count].LoaderEntry, Address, sizeof(Entries[Count].LoaderEntry)))
        {
            Dump->Used = Used;
            break;
        }

        RtlCopyMemory(&Address, Entries[Count].LoaderEntry, sizeof(Address));
        Count++;
    }

    if (Count == 0)
        return;

    Triage->DriverListOffset = List;
    Triage->DriverCount = Count;
    Triage->StringPoolOffset = ALIGN_UP_BY(Dump->Used, 8);
    Entries = (PTRIAGE_DRIVER_ENTRY64)(Dump->Base + List);
    for (Index = 0; Index < Count; Index++)
    {
        ULONG NameBytes;
        ULONG Offset;

        RtlZeroMemory(&Module, sizeof(Module));
        RtlCopyMemory(&Module, Entries[Index].LoaderEntry, sizeof(Entries[Index].LoaderEntry));
        NameBytes = min(Module.BaseDllName.Length & ~1, KDP_SMALL_DUMP_MAX_NAME * sizeof(WCHAR));

        Offset = KdpReserveSmallDump(Dump, sizeof(ULONG) + NameBytes + sizeof(WCHAR));
        if (Offset == 0)
        {
            Triage->DriverCount = Index;
            break;
        }

        *(PULONG)(Dump->Base + Offset) = NameBytes / sizeof(WCHAR);
        KdpReadCrashMemory(Dump->Base + Offset + sizeof(ULONG), (ULONG64)(ULONG_PTR)Module.BaseDllName.Buffer, NameBytes);
        Entries[Index].NameOffset = Offset;
    }
    Triage->StringPoolSize = ALIGN_UP_BY(Dump->Used, 8) - Triage->StringPoolOffset;
}

/*
 * Buffer starts with an initialized DUMP_HEADER64 and belongs to the caller. This runs at
 * HIGH_LEVEL with the other processors stopped, so it allocates nothing and takes no lock.
 */
NTSTATUS NTAPI KdpBuildSmallDump(_Inout_updates_bytes_(BufferSize) PVOID Buffer, _In_ ULONG BufferSize, _Out_ PULONG DumpSize)
{
    PDUMP_HEADER64 Header = Buffer;
    PCONTEXT Context = (PCONTEXT)Header->ContextRecord;
    PKPRCB Prcb = KeGetCurrentPrcb();
    PKTHREAD Thread = Prcb->CurrentThread;
    PTRIAGE_DUMP64 Triage;
    KDP_SMALL_DUMP Dump;
    ULONG64 StackBase = 0;
    ULONG64 StackLimit = 0;
    ULONG64 StackStart;
    ULONG64 Process = 0;
    ULONG BlockBytes;
    ULONG Parameter;
    ULONG End;

    *DumpSize = 0;
    if (BufferSize < DUMP_HEADER64_SIZE + sizeof(TRIAGE_DUMP64) + PAGE_SIZE)
        return STATUS_BUFFER_TOO_SMALL;

    RtlZeroMemory(&Dump, sizeof(Dump));
    Dump.Base = Buffer;
    /* The end mark needs the last four bytes. */
    Dump.Size = ALIGN_DOWN_BY(BufferSize, PAGE_SIZE) - sizeof(ULONG);
    Dump.Used = DUMP_HEADER64_SIZE + sizeof(TRIAGE_DUMP64);
    RtlZeroMemory(Dump.Base + DUMP_HEADER64_SIZE, BufferSize - DUMP_HEADER64_SIZE);

    if (Header->Exception.ExceptionCode == 0)
    {
        Header->Exception.ExceptionCode = STATUS_BREAKPOINT;
        Header->Exception.ExceptionFlags = EXCEPTION_NONCONTINUABLE;
        Header->Exception.ExceptionAddress = Context->Rip;
    }

    Triage = (PTRIAGE_DUMP64)(Dump.Base + DUMP_HEADER64_SIZE);
    Triage->ContextOffset = FIELD_OFFSET(DUMP_HEADER64, ContextRecord);
    Triage->ExceptionOffset = FIELD_OFFSET(DUMP_HEADER64, Exception);
    Triage->TriageOptions = TRIAGE_OPTIONS_WINDOWS11;

    Triage->PrcbOffset = KdpAddSmallDumpData(&Dump, (ULONG64)(ULONG_PTR)Prcb, sizeof(*Prcb));
    KdpReadCrashMemory(&Process, (ULONG64)(ULONG_PTR)&Thread->ApcState.Process, sizeof(Process));
    Triage->ProcessOffset = KdpAddSmallDumpData(&Dump, Process, sizeof(EPROCESS));
    Triage->ThreadOffset = KdpAddSmallDumpData(&Dump, (ULONG64)(ULONG_PTR)Thread, sizeof(ETHREAD));

    KdpReadCrashMemory(&StackBase, (ULONG64)(ULONG_PTR)&Thread->StackBase, sizeof(StackBase));
    KdpReadCrashMemory(&StackLimit, (ULONG64)(ULONG_PTR)&Thread->StackLimit, sizeof(StackLimit));
    if (StackLimit < StackBase)
    {
        StackStart = StackLimit;
        if (Context->Rsp >= StackLimit && Context->Rsp < StackBase)
            StackStart = ALIGN_DOWN_BY(Context->Rsp, 16);

        Triage->SizeOfCallStack = (ULONG)min(StackBase - StackStart, KDP_SMALL_DUMP_MAX_STACK);
        Triage->CallStackOffset = KdpAddSmallDumpData(&Dump, StackStart, Triage->SizeOfCallStack);
        if (Triage->CallStackOffset != 0)
            Triage->TopOfStack = StackStart;
        else
            Triage->SizeOfCallStack = 0;
    }

    Triage->DebuggerDataOffset = KdpAddSmallDumpData(&Dump, (ULONG64)(ULONG_PTR)&KdDebuggerDataBlock, sizeof(KdDebuggerDataBlock));
    if (Triage->DebuggerDataOffset != 0)
        Triage->DebuggerDataSize = sizeof(KdDebuggerDataBlock);

    KdpAddSmallDumpDrivers(&Dump, Triage);

    /* A stop on an interrupt or DPC stack: keep what the thread stack above does not cover. */
    if (Context->Rsp < StackLimit || Context->Rsp >= StackBase)
    {
        ULONG Length = KDP_SMALL_DUMP_OTHER_STACK;

        StackStart = ALIGN_DOWN_BY(Context->Rsp, 16);
        while (Length >= PAGE_SIZE)
        {
            ULONG Count = Dump.BlockCount;

            KdpAddSmallDumpBlock(&Dump, StackStart, Length - (ULONG)(StackStart & (PAGE_SIZE - 1)));
            if (Dump.BlockCount != Count)
                break;
            Length -= PAGE_SIZE;
        }
    }

    KdpAddSmallDumpBlock(&Dump, ALIGN_DOWN_BY(Context->Rip, PAGE_SIZE), PAGE_SIZE);
    KdpAddSmallDumpBlock(&Dump, KI_USER_SHARED_DATA, sizeof(KUSER_SHARED_DATA));
    KdpAddSmallDumpBlock(&Dump, (ULONG64)(ULONG_PTR)KiBugCheckData, KDP_BUGCHECK_VALUES * sizeof(KiBugCheckData[0]));
    KdpAddSmallDumpBlock(&Dump, (ULONG64)(ULONG_PTR)KiProcessorBlock, KeNumberProcessors * sizeof(KiProcessorBlock[0]));
    KdpAddSmallDumpBlock(&Dump, (ULONG64)(ULONG_PTR)&PsLoadedModuleList, sizeof(PsLoadedModuleList));

    /* The stop parameters are often addresses of a trap frame, an exception or an object. */
    for (Parameter = 1; Parameter < KDP_BUGCHECK_VALUES; Parameter++)
    {
        ULONG64 Address = ALIGN_DOWN_BY(KiBugCheckData[Parameter], 16);

        if (Address >= (ULONG64)(ULONG_PTR)MmSystemRangeStart)
            KdpAddSmallDumpBlock(&Dump, Address, min(PAGE_SIZE - (ULONG)(Address & (PAGE_SIZE - 1)), sizeof(KTRAP_FRAME) + 0x100));
    }

    BlockBytes = Dump.BlockCount * sizeof(Dump.Blocks[0]);
    Triage->DataBlocksOffset = KdpReserveSmallDump(&Dump, BlockBytes);
    if (Triage->DataBlocksOffset != 0)
    {
        RtlCopyMemory(Dump.Base + Triage->DataBlocksOffset, Dump.Blocks, BlockBytes);
        Triage->DataBlocksCount = Dump.BlockCount;
    }

    End = ALIGN_UP_BY(Dump.Used + sizeof(ULONG), PAGE_SIZE);
    Triage->SizeOfDump = End;
    Triage->ValidOffset = End - sizeof(ULONG);
    *(PULONG)(Dump.Base + Triage->ValidOffset) = TRIAGE_DUMP_VALID;

    Header->DumpType = DUMP_TYPE_TRIAGE;
    Header->MiniDumpFields = TRIAGE_FIELDS_WINDOWS11;
    Header->RequiredDumpSpace.QuadPart = End;
    *DumpSize = End;
    return STATUS_SUCCESS;
}

#endif /* _M_AMD64 */
