/*
 * PROJECT:     Orosi crash test harness
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Driver that stops the machine in a chosen way, for crash screen,
 *              dump and crash path tests in lab virtual machines
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include <ntddk.h>
#include <wdmsec.h>
#include "crashtest.h"

#define CT_TAG 'tsrC'

/* Kept in globals so that the compiler cannot prove the accesses invalid */
static volatile ULONG_PTR CtBadAddress = 0x10;
static volatile ULONG CtStopDepth = MAXULONG;

static KBUGCHECK_CALLBACK_RECORD CtCallbackRecord;
static KBUGCHECK_REASON_CALLBACK_RECORD CtReasonRecord;
static BOOLEAN CtCallbackRegistered;
static BOOLEAN CtReasonRegistered;
static PDEVICE_OBJECT CtDeviceObject;

static const PCSTR CtScenarioNames[CrashTestMaxScenario] =
{
    "none", "bugcheck", "access-violation", "irql", "bugcheck-dispatch",
    "bugcheck-high", "double-fault", "nested-callback", "nested-dumpio",
    "storage-completion"
};

static KBUGCHECK_CALLBACK_ROUTINE CtNestedCallback;
static KBUGCHECK_REASON_CALLBACK_ROUTINE CtNestedDumpIoCallback;
static IO_COMPLETION_ROUTINE CtStorageCompletion;
static DRIVER_DISPATCH CtCreateClose;
static DRIVER_DISPATCH CtDeviceControl;
static DRIVER_UNLOAD CtUnload;

static
VOID
NTAPI
CtNestedCallback(
    _In_ PVOID Buffer,
    _In_ ULONG Length)
{
    UNREFERENCED_PARAMETER(Buffer);
    UNREFERENCED_PARAMETER(Length);
    DbgPrint("CRASHTEST: nested stop from a bugcheck callback\n");
    KeBugCheckEx(MANUALLY_INITIATED_CRASH, 0xC7, CrashTestNestedCallback, 0, 0);
}

static
VOID
NTAPI
CtNestedDumpIoCallback(
    _In_ KBUGCHECK_CALLBACK_REASON Reason,
    _In_ struct _KBUGCHECK_REASON_CALLBACK_RECORD *Record,
    _Inout_ PVOID ReasonSpecificData,
    _In_ ULONG ReasonSpecificDataLength)
{
    UNREFERENCED_PARAMETER(Reason);
    UNREFERENCED_PARAMETER(Record);
    UNREFERENCED_PARAMETER(ReasonSpecificData);
    UNREFERENCED_PARAMETER(ReasonSpecificDataLength);
    DbgPrint("CRASHTEST: nested stop from a dump I/O callback\n");
    KeBugCheckEx(MANUALLY_INITIATED_CRASH, 0xC7, CrashTestNestedDumpIo, 0, 0);
}

static
NTSTATUS
NTAPI
CtStorageCompletion(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp,
    _In_opt_ PVOID Context)
{
    UNREFERENCED_PARAMETER(DeviceObject);
    UNREFERENCED_PARAMETER(Context);
    DbgPrint("CRASHTEST: stop from a disk read completion at IRQL %u\n", KeGetCurrentIrql());
    KeBugCheckEx(MANUALLY_INITIATED_CRASH, 0xC7, CrashTestStorageCompletion,
                 (ULONG_PTR)Irp->IoStatus.Status, KeGetCurrentIrql());
}

static
DECLSPEC_NOINLINE
ULONG
CtRecurse(
    _In_ ULONG Depth)
{
    volatile UCHAR Buffer[512];

    if (Depth == CtStopDepth)
        return 0;
    Buffer[Depth % sizeof(Buffer)] = (UCHAR)Depth;
    return CtRecurse(Depth + 1) + Buffer[(Depth + 1) % sizeof(Buffer)];
}

static
NTSTATUS
CtStartStorageRead(VOID)
{
    UNICODE_STRING Name = RTL_CONSTANT_STRING(L"\\Device\\Harddisk0\\Partition0");
    PFILE_OBJECT FileObject;
    PDEVICE_OBJECT Disk;
    LARGE_INTEGER Offset;
    PVOID Buffer;
    PIRP Irp;
    NTSTATUS Status;

    Status = IoGetDeviceObjectPointer(&Name, FILE_READ_DATA, &FileObject, &Disk);
    if (!NT_SUCCESS(Status))
        return Status;

    Buffer = ExAllocatePoolWithTag(NonPagedPool, PAGE_SIZE, CT_TAG);
    if (!Buffer)
    {
        ObDereferenceObject(FileObject);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    Offset.QuadPart = 0;
    Irp = IoBuildAsynchronousFsdRequest(IRP_MJ_READ, Disk, Buffer, PAGE_SIZE, &Offset, NULL);
    if (!Irp)
    {
        ExFreePoolWithTag(Buffer, CT_TAG);
        ObDereferenceObject(FileObject);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    /* The completion routine stops the machine, so nothing is released here */
    IoSetCompletionRoutine(Irp, CtStorageCompletion, NULL, TRUE, TRUE, TRUE);
    IoCallDriver(Disk, Irp);
    return STATUS_PENDING;
}

static
NTSTATUS
CtRun(
    _In_ PCRASHTEST_REQUEST Request)
{
    ULONG Code = Request->BugCheckCode ? Request->BugCheckCode : MANUALLY_INITIATED_CRASH;
    ULONG_PTR P1 = (ULONG_PTR)Request->Parameter[0];
    ULONG_PTR P2 = (ULONG_PTR)Request->Parameter[1];
    ULONG_PTR P3 = (ULONG_PTR)Request->Parameter[2];
    ULONG_PTR P4 = (ULONG_PTR)Request->Parameter[3];
    KIRQL OldIrql;

    DbgPrint("CRASHTEST: begin %s\n", CtScenarioNames[Request->Scenario]);

    switch (Request->Scenario)
    {
        case CrashTestBugCheck:
            KeBugCheckEx(Code, P1, P2, P3, P4);

        case CrashTestAccessViolation:
            *(volatile ULONG *)CtBadAddress = 0;
            break;

        case CrashTestIrql:
            KeRaiseIrql(DISPATCH_LEVEL, &OldIrql);
            (VOID)*(volatile ULONG *)CtBadAddress;
            KeLowerIrql(OldIrql);
            break;

        case CrashTestBugCheckDispatch:
            KeRaiseIrql(DISPATCH_LEVEL, &OldIrql);
            KeBugCheckEx(Code, P1, P2, P3, P4);

        case CrashTestBugCheckHigh:
            KeRaiseIrql(HIGH_LEVEL, &OldIrql);
            KeBugCheckEx(Code, P1, P2, P3, P4);

        case CrashTestDoubleFault:
            CtRecurse(0);
            break;

        case CrashTestNestedCallback:
            CtCallbackRegistered = KeRegisterBugCheckCallback(&CtCallbackRecord, CtNestedCallback,
                                                              NULL, 0, (PUCHAR)"crashtest");
            if (!CtCallbackRegistered)
                return STATUS_UNSUCCESSFUL;
            KeBugCheckEx(Code, P1, P2, P3, P4);

        case CrashTestNestedDumpIo:
            CtReasonRegistered = KeRegisterBugCheckReasonCallback(&CtReasonRecord, CtNestedDumpIoCallback,
                                                                  KbCallbackDumpIo, (PUCHAR)"crashtest");
            if (!CtReasonRegistered)
                return STATUS_UNSUCCESSFUL;
            KeBugCheckEx(Code, P1, P2, P3, P4);

        case CrashTestStorageCompletion:
            return CtStartStorageRead();

        default:
            return STATUS_INVALID_PARAMETER;
    }

    /* Reaching this point means the scenario did not stop the machine */
    DbgPrint("CRASHTEST: %s returned without a stop\n", CtScenarioNames[Request->Scenario]);
    return STATUS_UNSUCCESSFUL;
}

static
NTSTATUS
NTAPI
CtCreateClose(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    UNREFERENCED_PARAMETER(DeviceObject);
    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

static
NTSTATUS
NTAPI
CtDeviceControl(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    CRASHTEST_REQUEST Request;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(DeviceObject);

    if (Stack->Parameters.DeviceIoControl.IoControlCode != IOCTL_CRASHTEST_RUN)
    {
        Status = STATUS_INVALID_DEVICE_REQUEST;
    }
    else if (Stack->Parameters.DeviceIoControl.InputBufferLength < sizeof(Request))
    {
        Status = STATUS_BUFFER_TOO_SMALL;
    }
    else
    {
        RtlCopyMemory(&Request, Irp->AssociatedIrp.SystemBuffer, sizeof(Request));
        if (Request.Magic != CRASHTEST_MAGIC ||
            Request.Scenario == 0 || Request.Scenario >= CrashTestMaxScenario)
        {
            Status = STATUS_INVALID_PARAMETER;
        }
        else
        {
            Status = CtRun(&Request);
            if (Status == STATUS_PENDING)
                Status = STATUS_SUCCESS; /* The disk read is on its way */
        }
    }

    Irp->IoStatus.Status = Status;
    Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return Status;
}

static
VOID
NTAPI
CtUnload(
    _In_ PDRIVER_OBJECT DriverObject)
{
    UNICODE_STRING Link = RTL_CONSTANT_STRING(CRASHTEST_LINK_NAME);

    UNREFERENCED_PARAMETER(DriverObject);

    if (CtCallbackRegistered)
        KeDeregisterBugCheckCallback(&CtCallbackRecord);
    if (CtReasonRegistered)
        KeDeregisterBugCheckReasonCallback(&CtReasonRecord);
    IoDeleteSymbolicLink(&Link);
    IoDeleteDevice(CtDeviceObject);
}

NTSTATUS
NTAPI
DriverEntry(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PUNICODE_STRING RegistryPath)
{
    UNICODE_STRING Device = RTL_CONSTANT_STRING(CRASHTEST_DEVICE_NAME);
    UNICODE_STRING Link = RTL_CONSTANT_STRING(CRASHTEST_LINK_NAME);
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(RegistryPath);

    /* System and administrators only */
    Status = IoCreateDeviceSecure(DriverObject, 0, &Device, FILE_DEVICE_UNKNOWN,
                                  FILE_DEVICE_SECURE_OPEN, TRUE,
                                  &SDDL_DEVOBJ_SYS_ALL_ADM_ALL, NULL, &CtDeviceObject);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = IoCreateSymbolicLink(&Link, &Device);
    if (!NT_SUCCESS(Status))
    {
        IoDeleteDevice(CtDeviceObject);
        return Status;
    }

    DriverObject->MajorFunction[IRP_MJ_CREATE] = CtCreateClose;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = CtCreateClose;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = CtDeviceControl;
    DriverObject->DriverUnload = CtUnload;
    return STATUS_SUCCESS;
}
