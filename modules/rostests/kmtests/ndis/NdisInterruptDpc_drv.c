/*
 * PROJECT:     LiberNT kernel-mode tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Test miniport that records how NDIS runs the DPCs its ISR and DPC request
 * COPYRIGHT:   Copyright 2026 LeewayOpenSoftware
 */

#define NDIS_MINIPORT_DRIVER 1
#define NDIS620_MINIPORT 1
#include <ntddk.h>
#include <ndis.h>
#include "NdisInterruptDpc.h"

#define EDU_STATUS 0x24
#define EDU_RAISE  0x60
#define EDU_ACK    0x64

#define PHASE_TARGET_CPU 1
#define PHASE_MORE_PENDING 2

static NDIS_HANDLE NdisIntDriverHandle;
static UNICODE_STRING NdisIntParameters;

typedef struct _NDISINT_ADAPTER
{
    NDIS_HANDLE Handle;
    NDIS_HANDLE Interrupt;
    PUCHAR Registers;
    ULONG RegisterLength;
    KEVENT DpcDone;
    volatile LONG Phase;
    volatile LONG IsrCount;
    volatile LONG DpcCount;
    volatile LONG DpcCpu;
    ULONG TargetCpu;
} NDISINT_ADAPTER, *PNDISINT_ADAPTER;

static NDISINT_ADAPTER NdisIntAdapter;

static
VOID
NdisIntWrite(
    _In_ PCWSTR Name,
    _In_ ULONG Value)
{
    OBJECT_ATTRIBUTES Attributes;
    UNICODE_STRING ValueName;
    HANDLE Key;

    InitializeObjectAttributes(&Attributes, &NdisIntParameters, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (!NT_SUCCESS(ZwCreateKey(&Key, KEY_SET_VALUE, &Attributes, 0, NULL, REG_OPTION_NON_VOLATILE, NULL)))
        return;
    RtlInitUnicodeString(&ValueName, Name);
    ZwSetValueKey(Key, &ValueName, 0, REG_DWORD, &Value, sizeof(Value));
    ZwClose(Key);
}

static
BOOLEAN
NTAPI
NdisIntIsr(
    _In_ NDIS_HANDLE MiniportInterruptContext,
    _Out_ PBOOLEAN QueueDefaultInterruptDpc,
    _Out_ PULONG TargetProcessors)
{
    PNDISINT_ADAPTER Adapter = MiniportInterruptContext;
    ULONG Status;

    *QueueDefaultInterruptDpc = FALSE;
    *TargetProcessors = 0;
    Status = READ_REGISTER_ULONG((PULONG)(Adapter->Registers + EDU_STATUS));
    if (Status == 0)
        return FALSE;
    WRITE_REGISTER_ULONG((PULONG)(Adapter->Registers + EDU_ACK), Status);
    InterlockedIncrement(&Adapter->IsrCount);

    if (Adapter->Phase == PHASE_TARGET_CPU)
        *TargetProcessors = 1UL << Adapter->TargetCpu;
    else
        *QueueDefaultInterruptDpc = TRUE;
    return TRUE;
}

static
VOID
NTAPI
NdisIntDpc(
    _In_ NDIS_HANDLE MiniportInterruptContext,
    _In_ PVOID MiniportDpcContext,
    _In_ PVOID ReceiveThrottleParameters,
    _In_ PVOID NdisReserved2)
{
    PNDISINT_ADAPTER Adapter = MiniportInterruptContext;
    PNDIS_RECEIVE_THROTTLE_PARAMETERS Throttle = ReceiveThrottleParameters;
    LONG Count;

    UNREFERENCED_PARAMETER(MiniportDpcContext);
    UNREFERENCED_PARAMETER(NdisReserved2);

    Count = InterlockedIncrement(&Adapter->DpcCount);
    InterlockedExchange(&Adapter->DpcCpu, (LONG)KeGetCurrentProcessorNumber());

    /* The second phase asks for one more DPC call, as a miniport does when
     * it stopped indicating receives before its queue was empty. */
    if (Adapter->Phase == PHASE_MORE_PENDING && Count == 1 && Throttle)
    {
        Throttle->MoreNblsPending = TRUE;
        return;
    }
    if (Throttle)
        Throttle->MoreNblsPending = FALSE;
    KeSetEvent(&Adapter->DpcDone, IO_NO_INCREMENT, FALSE);
}

static
VOID
NTAPI
NdisIntDisable(
    _In_ NDIS_HANDLE MiniportInterruptContext)
{
    UNREFERENCED_PARAMETER(MiniportInterruptContext);
}

static
VOID
NTAPI
NdisIntEnable(
    _In_ NDIS_HANDLE MiniportInterruptContext)
{
    UNREFERENCED_PARAMETER(MiniportInterruptContext);
}

static
VOID
NdisIntRunPhase(
    _In_ PNDISINT_ADAPTER Adapter,
    _In_ LONG Phase,
    _In_ PCWSTR IsrName,
    _In_ PCWSTR DpcName,
    _In_opt_ PCWSTR CpuName)
{
    LARGE_INTEGER Timeout;

    KeClearEvent(&Adapter->DpcDone);
    InterlockedExchange(&Adapter->IsrCount, 0);
    InterlockedExchange(&Adapter->DpcCount, 0);
    InterlockedExchange(&Adapter->DpcCpu, (LONG)NDISINT_UNSET);
    InterlockedExchange(&Adapter->Phase, Phase);

    WRITE_REGISTER_ULONG((PULONG)(Adapter->Registers + EDU_RAISE), (ULONG)Phase);
    Timeout.QuadPart = -20000000LL;
    KeWaitForSingleObject(&Adapter->DpcDone, Executive, KernelMode, FALSE, &Timeout);

    /* Let a DPC that should not run have the time to show up. */
    Timeout.QuadPart = -2000000LL;
    KeDelayExecutionThread(KernelMode, FALSE, &Timeout);

    InterlockedExchange(&Adapter->Phase, 0);
    NdisIntWrite(IsrName, (ULONG)Adapter->IsrCount);
    NdisIntWrite(DpcName, (ULONG)Adapter->DpcCount);
    if (CpuName)
        NdisIntWrite(CpuName, (ULONG)Adapter->DpcCpu);
}

static
NDIS_STATUS
NTAPI
NdisIntInitialize(
    _In_ NDIS_HANDLE MiniportAdapterHandle,
    _In_ NDIS_HANDLE MiniportDriverContext,
    _In_ PNDIS_MINIPORT_INIT_PARAMETERS InitParameters)
{
    NDIS_MINIPORT_ADAPTER_REGISTRATION_ATTRIBUTES Registration;
    NDIS_MINIPORT_INTERRUPT_CHARACTERISTICS Interrupt;
    PNDISINT_ADAPTER Adapter = &NdisIntAdapter;
    PCM_PARTIAL_RESOURCE_DESCRIPTOR Descriptor;
    PCM_PARTIAL_RESOURCE_LIST Partial;
    NDIS_PHYSICAL_ADDRESS Base = {0};
    NDIS_STATUS Status;
    ULONG i;

    UNREFERENCED_PARAMETER(MiniportDriverContext);

    RtlZeroMemory(Adapter, sizeof(*Adapter));
    Adapter->Handle = MiniportAdapterHandle;
    KeInitializeEvent(&Adapter->DpcDone, NotificationEvent, FALSE);
    Adapter->TargetCpu = (ULONG)KeNumberProcessors - 1;
    if (Adapter->TargetCpu > 31)
        Adapter->TargetCpu = 31;
    NdisIntWrite(L"TargetCpu", Adapter->TargetCpu);

    RtlZeroMemory(&Registration, sizeof(Registration));
    Registration.Header.Type = NDIS_OBJECT_TYPE_MINIPORT_ADAPTER_REGISTRATION_ATTRIBUTES;
    Registration.Header.Revision = NDIS_MINIPORT_ADAPTER_REGISTRATION_ATTRIBUTES_REVISION_1;
    Registration.Header.Size = NDIS_SIZEOF_MINIPORT_ADAPTER_REGISTRATION_ATTRIBUTES_REVISION_1;
    Registration.MiniportAdapterContext = Adapter;
    Registration.AttributeFlags = NDIS_MINIPORT_ATTRIBUTES_HARDWARE_DEVICE;
    Registration.InterfaceType = NdisInterfacePci;
    Status = NdisMSetMiniportAttributes(MiniportAdapterHandle, (PNDIS_MINIPORT_ADAPTER_ATTRIBUTES)&Registration);
    NdisIntWrite(L"Registration", Status);
    if (Status != NDIS_STATUS_SUCCESS)
        goto Done;

    Status = NDIS_STATUS_RESOURCES;
    Partial = InitParameters->AllocatedResources;
    if (Partial)
    {
        for (i = 0; i < Partial->Count; i++)
        {
            Descriptor = &Partial->PartialDescriptors[i];
            if (Descriptor->Type == CmResourceTypeMemory && Descriptor->u.Memory.Length >= 0x100)
            {
                Base = Descriptor->u.Memory.Start;
                Adapter->RegisterLength = Descriptor->u.Memory.Length;
                break;
            }
        }
    }
    if (Adapter->RegisterLength)
        Status = NdisMMapIoSpace((PVOID *)&Adapter->Registers, MiniportAdapterHandle, Base, Adapter->RegisterLength);
    NdisIntWrite(L"MapRegisters", Status);
    if (Status != NDIS_STATUS_SUCCESS)
        goto Done;

    RtlZeroMemory(&Interrupt, sizeof(Interrupt));
    Interrupt.Header.Type = NDIS_OBJECT_TYPE_MINIPORT_INTERRUPT;
    Interrupt.Header.Revision = NDIS_MINIPORT_INTERRUPT_REVISION_1;
    Interrupt.Header.Size = NDIS_SIZEOF_MINIPORT_INTERRUPT_CHARACTERISTICS_REVISION_1;
    Interrupt.InterruptHandler = NdisIntIsr;
    Interrupt.InterruptDpcHandler = NdisIntDpc;
    Interrupt.DisableInterruptHandler = NdisIntDisable;
    Interrupt.EnableInterruptHandler = NdisIntEnable;
    Status = NdisMRegisterInterruptEx(MiniportAdapterHandle, Adapter, &Interrupt, &Adapter->Interrupt);
    NdisIntWrite(L"RegisterInterrupt", Status);
    if (Status == NDIS_STATUS_SUCCESS)
    {
        NdisIntRunPhase(Adapter, PHASE_TARGET_CPU, L"TargetIsr", L"TargetDpc", L"TargetDpcCpu");
        NdisIntRunPhase(Adapter, PHASE_MORE_PENDING, L"PendingIsr", L"PendingDpc", NULL);
        NdisMDeregisterInterruptEx(Adapter->Interrupt);
    }
    NdisMUnmapIoSpace(MiniportAdapterHandle, Adapter->Registers, Adapter->RegisterLength);

Done:
    NdisIntWrite(L"Done", 1);
    return NDIS_STATUS_FAILURE;
}

static
VOID
NTAPI
NdisIntHalt(
    _In_ NDIS_HANDLE MiniportAdapterContext,
    _In_ NDIS_HALT_ACTION HaltAction)
{
    UNREFERENCED_PARAMETER(MiniportAdapterContext);
    UNREFERENCED_PARAMETER(HaltAction);
}

static
VOID
NTAPI
NdisIntUnload(
    _In_ PDRIVER_OBJECT DriverObject)
{
    UNREFERENCED_PARAMETER(DriverObject);
    NdisMDeregisterMiniportDriver(NdisIntDriverHandle);
    ExFreePoolWithTag(NdisIntParameters.Buffer, 'iIdN');
}

static
NDIS_STATUS
NTAPI
NdisIntPause(
    _In_ NDIS_HANDLE MiniportAdapterContext,
    _In_ PNDIS_MINIPORT_PAUSE_PARAMETERS PauseParameters)
{
    UNREFERENCED_PARAMETER(MiniportAdapterContext);
    UNREFERENCED_PARAMETER(PauseParameters);
    return NDIS_STATUS_SUCCESS;
}

static
NDIS_STATUS
NTAPI
NdisIntRestart(
    _In_ NDIS_HANDLE MiniportAdapterContext,
    _In_ PNDIS_MINIPORT_RESTART_PARAMETERS RestartParameters)
{
    UNREFERENCED_PARAMETER(MiniportAdapterContext);
    UNREFERENCED_PARAMETER(RestartParameters);
    return NDIS_STATUS_SUCCESS;
}

static
NDIS_STATUS
NTAPI
NdisIntOidRequest(
    _In_ NDIS_HANDLE MiniportAdapterContext,
    _In_ PNDIS_OID_REQUEST OidRequest)
{
    UNREFERENCED_PARAMETER(MiniportAdapterContext);
    UNREFERENCED_PARAMETER(OidRequest);
    return NDIS_STATUS_NOT_SUPPORTED;
}

static
VOID
NTAPI
NdisIntCancelOidRequest(
    _In_ NDIS_HANDLE MiniportAdapterContext,
    _In_ PVOID RequestId)
{
    UNREFERENCED_PARAMETER(MiniportAdapterContext);
    UNREFERENCED_PARAMETER(RequestId);
}

static
VOID
NTAPI
NdisIntSend(
    _In_ NDIS_HANDLE MiniportAdapterContext,
    _In_ PNET_BUFFER_LIST NetBufferLists,
    _In_ NDIS_PORT_NUMBER PortNumber,
    _In_ ULONG SendFlags)
{
    PNDISINT_ADAPTER Adapter = MiniportAdapterContext;
    PNET_BUFFER_LIST List;

    UNREFERENCED_PARAMETER(PortNumber);
    for (List = NetBufferLists; List; List = NET_BUFFER_LIST_NEXT_NBL(List))
        NET_BUFFER_LIST_STATUS(List) = NDIS_STATUS_FAILURE;
    NdisMSendNetBufferListsComplete(Adapter->Handle, NetBufferLists,
                                    (SendFlags & NDIS_SEND_FLAGS_DISPATCH_LEVEL) ? NDIS_SEND_COMPLETE_FLAGS_DISPATCH_LEVEL : 0);
}

static
VOID
NTAPI
NdisIntReturn(
    _In_ NDIS_HANDLE MiniportAdapterContext,
    _In_ PNET_BUFFER_LIST NetBufferLists,
    _In_ ULONG ReturnFlags)
{
    UNREFERENCED_PARAMETER(MiniportAdapterContext);
    UNREFERENCED_PARAMETER(NetBufferLists);
    UNREFERENCED_PARAMETER(ReturnFlags);
}

static
VOID
NTAPI
NdisIntCancelSend(
    _In_ NDIS_HANDLE MiniportAdapterContext,
    _In_ PVOID CancelId)
{
    UNREFERENCED_PARAMETER(MiniportAdapterContext);
    UNREFERENCED_PARAMETER(CancelId);
}

static
VOID
NTAPI
NdisIntPnpEvent(
    _In_ NDIS_HANDLE MiniportAdapterContext,
    _In_ PNET_DEVICE_PNP_EVENT NetDevicePnPEvent)
{
    UNREFERENCED_PARAMETER(MiniportAdapterContext);
    UNREFERENCED_PARAMETER(NetDevicePnPEvent);
}

static
VOID
NTAPI
NdisIntShutdown(
    _In_ NDIS_HANDLE MiniportAdapterContext,
    _In_ NDIS_SHUTDOWN_ACTION ShutdownAction)
{
    UNREFERENCED_PARAMETER(MiniportAdapterContext);
    UNREFERENCED_PARAMETER(ShutdownAction);
}

NTSTATUS
NTAPI
DriverEntry(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PUNICODE_STRING RegistryPath)
{
    NDIS_MINIPORT_DRIVER_CHARACTERISTICS Characteristics;
    static const WCHAR Suffix[] = L"\\Parameters";
    NDIS_STATUS Status;

    NdisIntParameters.MaximumLength = RegistryPath->Length + sizeof(Suffix);
    NdisIntParameters.Buffer = ExAllocatePoolWithTag(NonPagedPool, NdisIntParameters.MaximumLength, 'iIdN');
    if (!NdisIntParameters.Buffer)
        return STATUS_INSUFFICIENT_RESOURCES;
    NdisIntParameters.Length = 0;
    RtlAppendUnicodeStringToString(&NdisIntParameters, RegistryPath);
    RtlAppendUnicodeToString(&NdisIntParameters, Suffix);

    RtlZeroMemory(&Characteristics, sizeof(Characteristics));
    Characteristics.Header.Type = NDIS_OBJECT_TYPE_MINIPORT_DRIVER_CHARACTERISTICS;
    Characteristics.Header.Revision = NDIS_MINIPORT_DRIVER_CHARACTERISTICS_REVISION_2;
    Characteristics.Header.Size = NDIS_SIZEOF_MINIPORT_DRIVER_CHARACTERISTICS_REVISION_2;
    Characteristics.MajorNdisVersion = 6;
    Characteristics.MinorNdisVersion = 20;
    Characteristics.MajorDriverVersion = 1;
    Characteristics.InitializeHandlerEx = NdisIntInitialize;
    Characteristics.HaltHandlerEx = NdisIntHalt;
    Characteristics.UnloadHandler = NdisIntUnload;
    Characteristics.PauseHandler = NdisIntPause;
    Characteristics.RestartHandler = NdisIntRestart;
    Characteristics.OidRequestHandler = NdisIntOidRequest;
    Characteristics.CancelOidRequestHandler = NdisIntCancelOidRequest;
    Characteristics.SendNetBufferListsHandler = NdisIntSend;
    Characteristics.ReturnNetBufferListsHandler = NdisIntReturn;
    Characteristics.CancelSendHandler = NdisIntCancelSend;
    Characteristics.DevicePnPEventNotifyHandler = NdisIntPnpEvent;
    Characteristics.ShutdownHandlerEx = NdisIntShutdown;
    Status = NdisMRegisterMiniportDriver(DriverObject, RegistryPath, NULL, &Characteristics, &NdisIntDriverHandle);
    if (Status != NDIS_STATUS_SUCCESS)
        ExFreePoolWithTag(NdisIntParameters.Buffer, 'iIdN');
    return Status;
}
