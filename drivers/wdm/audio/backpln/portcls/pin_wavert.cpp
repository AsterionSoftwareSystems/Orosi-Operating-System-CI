/*
 * COPYRIGHT:       See COPYING in the top level directory
 * PROJECT:         ReactOS Kernel Streaming
 * FILE:            drivers/wdm/audio/backpln/portcls/pin_wavert.cpp
 * PURPOSE:         WaveRT IRP Audio Pin
 * PROGRAMMER:      Johannes Anderwald
 */

#include "private.hpp"

#define NDEBUG
#include <debug.h>

class CPortPinWaveRT : public CUnknownImpl<IPortPinWaveRT>
{
public:
    STDMETHODIMP QueryInterface( REFIID InterfaceId, PVOID* Interface);

    IMP_IPortPinWaveRT;
    CPortPinWaveRT(IUnknown *OuterUnknown){}
    virtual ~CPortPinWaveRT()
    {
        if (m_PortStream)
            m_PortStream->Release();
        if (m_Descriptor)
            PcFreeSubdeviceDescriptor(m_Descriptor);
        if (m_ConnectDetails)
            ExFreePool(m_ConnectDetails);
        if (m_Filter)
            m_Filter->Release();
        if (m_Port)
            m_Port->Release();
    }

protected:

    IPortWaveRT * m_Port;
    IPortFilterWaveRT * m_Filter;
    KSPIN_DESCRIPTOR * m_KsPinDescriptor;
    PMINIPORTWAVERT m_Miniport;
    PMINIPORTWAVERTSTREAM m_Stream;
    PMINIPORTWAVERTSTREAMNOTIFICATION m_StreamNotification;
    PMINIPORTWAVERTOUTPUTSTREAM m_OutputStream;
    PPORTWAVERTSTREAM m_PortStream;
    KSSTATE m_State;
    PKSDATAFORMAT m_Format;
    KSPIN_CONNECT * m_ConnectDetails;
    KSAUDIO_POSITION m_Position;

    KSRTAUDIO_HWLATENCY m_Latency;
    PEPROCESS m_UserProcess;
    PVOID m_UserAddress;
    PKEVENT m_UserEvent;

    PUCHAR m_CommonBuffer;
    ULONG m_CommonBufferSize;
    ULONG m_CommonBufferOffset;

    BOOL m_Capture;

    MEMORY_CACHING_TYPE m_CacheType;
    PMDL m_Mdl;

    PSUBDEVICE_DESCRIPTOR m_Descriptor;
    KSPIN_LOCK m_EventListLock;
    LIST_ENTRY m_EventList;
    KMUTEX m_Mutex;

    NTSTATUS NTAPI HandleKsProperty(IN PIRP Irp);
    NTSTATUS HandleState(IN PIRP Irp, IN BOOLEAN Set);
    NTSTATUS HandleDataFormat(IN PIRP Irp, IN BOOLEAN Set);
    NTSTATUS NTAPI HandleKsStream(IN PIRP Irp);
    VOID NTAPI SetStreamState(IN KSSTATE State);
    friend VOID NTAPI SetStreamWorkerRoutine(IN PDEVICE_OBJECT  DeviceObject, IN PVOID  Context);
    friend VOID NTAPI CloseStreamRoutine(IN PDEVICE_OBJECT  DeviceObject, IN PVOID Context);
    friend VOID NTAPI WorkerStreamRoutine(IN PVOID Context);
    friend NTSTATUS NTAPI PinWaveRTAudioGetAudioBuffer(IN PIRP Irp, IN PKSIDENTIFIER Request, IN OUT PVOID Data);
    friend NTSTATUS NTAPI PinWaveRTAudioGetHwLatency(IN PIRP Irp, IN PKSIDENTIFIER Request, IN OUT PVOID Data);
    friend NTSTATUS NTAPI PinWaveRTAudioPosition(IN PIRP Irp, IN PKSIDENTIFIER Request, IN OUT PVOID Data);
    friend NTSTATUS NTAPI PinWaveRTAudioGetRTAudioPosition(IN PIRP Irp, IN PKSIDENTIFIER Request, IN OUT PVOID Data);
    friend NTSTATUS NTAPI PinWaveRTAudioGetClockRegister(IN PIRP Irp, IN PKSIDENTIFIER Request, IN OUT PVOID Data);
    friend NTSTATUS NTAPI PinWaveRTAudioGetBufferWithNotification(IN PIRP Irp, IN PKSIDENTIFIER Request, IN OUT PVOID Data);
    friend NTSTATUS NTAPI PinWaveRTAudioRegisterNotificationEvent(IN PIRP Irp, IN PKSIDENTIFIER Request, IN OUT PVOID Data);
    friend NTSTATUS NTAPI PinWaveRTAudioUnregisterNotificationEvent(IN PIRP Irp, IN PKSIDENTIFIER Request, IN OUT PVOID Data);
#if (NTDDI_VERSION >= NTDDI_WIN7)
    friend NTSTATUS NTAPI PinWaveRTAudioQueryNotificationSupport(IN PIRP Irp, IN PKSIDENTIFIER Request, IN OUT PVOID Data);
#endif
#if (NTDDI_VERSION >= NTDDI_THRESHOLD)
    friend NTSTATUS NTAPI PinWaveRTAudioGetPacketCount(IN PIRP Irp, IN PKSIDENTIFIER Request, IN OUT PVOID Data);
    friend NTSTATUS NTAPI PinWaveRTAudioGetPresentationPosition(IN PIRP Irp, IN PKSIDENTIFIER Request, IN OUT PVOID Data);
    friend NTSTATUS NTAPI PinWaveRTAudioSetWritePacket(IN PIRP Irp, IN PKSIDENTIFIER Request, IN OUT PVOID Data);
#endif
};

typedef struct
{
    CPortPinWaveRT *Pin;
    PIO_WORKITEM WorkItem;
    KSSTATE State;
}SETSTREAM_CONTEXT, *PSETSTREAM_CONTEXT;

NTSTATUS NTAPI PinWaveRTAudioGetAudioBuffer(IN PIRP Irp, IN PKSIDENTIFIER Request, IN OUT PVOID Data);
NTSTATUS NTAPI PinWaveRTAudioGetHwLatency(IN PIRP Irp, IN PKSIDENTIFIER Request, IN OUT PVOID Data);
NTSTATUS NTAPI PinWaveRTAudioPosition(IN PIRP Irp, IN PKSIDENTIFIER Request, IN OUT PVOID Data);
NTSTATUS NTAPI PinWaveRTAudioGetRTAudioPosition(IN PIRP Irp, IN PKSIDENTIFIER Request, IN OUT PVOID Data);
NTSTATUS NTAPI PinWaveRTAudioGetClockRegister(IN PIRP Irp, IN PKSIDENTIFIER Request, IN OUT PVOID Data);
NTSTATUS NTAPI PinWaveRTAudioGetBufferWithNotification(IN PIRP Irp, IN PKSIDENTIFIER Request, IN OUT PVOID Data);
NTSTATUS NTAPI PinWaveRTAudioRegisterNotificationEvent(IN PIRP Irp, IN PKSIDENTIFIER Request, IN OUT PVOID Data);
NTSTATUS NTAPI PinWaveRTAudioUnregisterNotificationEvent(IN PIRP Irp, IN PKSIDENTIFIER Request, IN OUT PVOID Data);
#if (NTDDI_VERSION >= NTDDI_WIN7)
NTSTATUS NTAPI PinWaveRTAudioQueryNotificationSupport(IN PIRP Irp, IN PKSIDENTIFIER Request, IN OUT PVOID Data);
#endif
#if (NTDDI_VERSION >= NTDDI_THRESHOLD)
NTSTATUS NTAPI PinWaveRTAudioGetPacketCount(IN PIRP Irp, IN PKSIDENTIFIER Request, IN OUT PVOID Data);
NTSTATUS NTAPI PinWaveRTAudioGetPresentationPosition(IN PIRP Irp, IN PKSIDENTIFIER Request, IN OUT PVOID Data);
NTSTATUS NTAPI PinWaveRTAudioSetWritePacket(IN PIRP Irp, IN PKSIDENTIFIER Request, IN OUT PVOID Data);
#endif

DEFINE_KSPROPERTY_TABLE(PinWaveRTAudioSet) {
    DEFINE_KSPROPERTY_ITEM(KSPROPERTY_RTAUDIO_BUFFER, PinWaveRTAudioGetAudioBuffer, sizeof(KSRTAUDIO_BUFFER_PROPERTY), sizeof(KSRTAUDIO_BUFFER), NULL, NULL, 0, NULL, NULL, 0),
    DEFINE_KSPROPERTY_ITEM(KSPROPERTY_RTAUDIO_HWLATENCY, PinWaveRTAudioGetHwLatency, sizeof(KSPROPERTY), sizeof(KSRTAUDIO_HWLATENCY), NULL, NULL, 0, NULL, NULL, 0),
    DEFINE_KSPROPERTY_ITEM(KSPROPERTY_RTAUDIO_POSITIONREGISTER, PinWaveRTAudioGetRTAudioPosition, sizeof(KSRTAUDIO_HWREGISTER_PROPERTY), sizeof(KSRTAUDIO_HWREGISTER), NULL, NULL, 0, NULL, NULL, 0),
    DEFINE_KSPROPERTY_ITEM(KSPROPERTY_RTAUDIO_CLOCKREGISTER, PinWaveRTAudioGetClockRegister, sizeof(KSRTAUDIO_HWREGISTER_PROPERTY), sizeof(KSRTAUDIO_HWREGISTER), NULL, NULL, 0, NULL, NULL, 0),
    DEFINE_KSPROPERTY_ITEM(KSPROPERTY_RTAUDIO_BUFFER_WITH_NOTIFICATION, PinWaveRTAudioGetBufferWithNotification, sizeof(KSRTAUDIO_BUFFER_PROPERTY_WITH_NOTIFICATION), sizeof(KSRTAUDIO_BUFFER), NULL, NULL, 0, NULL, NULL, 0),
    DEFINE_KSPROPERTY_ITEM(KSPROPERTY_RTAUDIO_REGISTER_NOTIFICATION_EVENT, PinWaveRTAudioRegisterNotificationEvent, sizeof(KSRTAUDIO_NOTIFICATION_EVENT_PROPERTY), 0, PinWaveRTAudioRegisterNotificationEvent, NULL, 0, NULL, NULL, 0),
    DEFINE_KSPROPERTY_ITEM(KSPROPERTY_RTAUDIO_UNREGISTER_NOTIFICATION_EVENT, PinWaveRTAudioUnregisterNotificationEvent, sizeof(KSRTAUDIO_NOTIFICATION_EVENT_PROPERTY), 0, PinWaveRTAudioUnregisterNotificationEvent, NULL, 0, NULL, NULL, 0),
#if (NTDDI_VERSION >= NTDDI_WIN7)
    DEFINE_KSPROPERTY_ITEM(KSPROPERTY_RTAUDIO_QUERY_NOTIFICATION_SUPPORT, PinWaveRTAudioQueryNotificationSupport, sizeof(KSPROPERTY), sizeof(BOOL), NULL, NULL, 0, NULL, NULL, 0),
#endif
#if (NTDDI_VERSION >= NTDDI_THRESHOLD)
    DEFINE_KSPROPERTY_ITEM(KSPROPERTY_RTAUDIO_PACKETCOUNT, PinWaveRTAudioGetPacketCount, sizeof(KSPROPERTY), sizeof(ULONG), NULL, NULL, 0, NULL, NULL, 0),
    DEFINE_KSPROPERTY_ITEM(KSPROPERTY_RTAUDIO_PRESENTATION_POSITION, PinWaveRTAudioGetPresentationPosition, sizeof(KSPROPERTY), sizeof(KSAUDIO_PRESENTATION_POSITION), NULL, NULL, 0, NULL, NULL, 0),
    DEFINE_KSPROPERTY_ITEM(KSPROPERTY_RTAUDIO_SETWRITEPACKET, NULL, sizeof(KSPROPERTY), sizeof(KSRTAUDIO_SETWRITEPACKET_INFO), PinWaveRTAudioSetWritePacket, NULL, 0, NULL, NULL, 0),
#endif
};


DEFINE_KSPROPERTY_TABLE(PinWaveRTPositionSet) {
    DEFINE_KSPROPERTY_ITEM(KSPROPERTY_AUDIO_POSITION, PinWaveRTAudioPosition, sizeof(KSPROPERTY), sizeof(KSAUDIO_POSITION), NULL, NULL, 0, NULL, NULL, 0)
};

KSPROPERTY_SET PinWaveRTPropertySet[] = {
    {
        &KSPROPSETID_Audio,
        RTL_NUMBER_OF(PinWaveRTPositionSet),
        PinWaveRTPositionSet,
        0,
        NULL
    },
    {
        &KSPROPSETID_RtAudio,
        sizeof(PinWaveRTAudioSet) / sizeof(KSPROPERTY_ITEM),
        (const KSPROPERTY_ITEM *)&PinWaveRTAudioSet,
        0,
        NULL
    }
};
//==================================================================================================================================
NTSTATUS
NTAPI
PinWaveRTAudioPosition(IN PIRP Irp, IN PKSIDENTIFIER Request, IN OUT PVOID Data)
{
    PSUBDEVICE_DESCRIPTOR Descriptor = (PSUBDEVICE_DESCRIPTOR)KSPROPERTY_ITEM_IRP_STORAGE(Irp);
    CPortPinWaveRT *Pin = (CPortPinWaveRT *)Descriptor->PortPin;
    NTSTATUS Status;

    Status = Pin->m_Stream->GetPosition((PKSAUDIO_POSITION)Data);
    if (NT_SUCCESS(Status))
        Irp->IoStatus.Information = sizeof(KSAUDIO_POSITION);
    return Status;
}

NTSTATUS
NTAPI
PinWaveRTAudioGetAudioBuffer(IN PIRP Irp, IN PKSIDENTIFIER Request, IN OUT PVOID Data)
{
    UNIMPLEMENTED_ONCE;
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS
NTAPI
PinWaveRTAudioGetHwLatency(IN PIRP Irp, IN PKSIDENTIFIER Request, IN OUT PVOID Data)
{
    PKSRTAUDIO_HWLATENCY HwLatency;
    PSUBDEVICE_DESCRIPTOR Descriptor;
    CPortPinWaveRT *Pin;

    // Get sub device descriptor
    Descriptor = (PSUBDEVICE_DESCRIPTOR)KSPROPERTY_ITEM_IRP_STORAGE(Irp);

    // Sanity check
    PC_ASSERT(Descriptor);
    PC_ASSERT(Descriptor->PortPin);
    PC_ASSERT_IRQL(DISPATCH_LEVEL);

    // Cast to pin impl
    Pin = (CPortPinWaveRT *)Descriptor->PortPin;

    // Cast to output buffer
    HwLatency = (PKSRTAUDIO_HWLATENCY)Data;

    if (Request->Flags & KSPROPERTY_TYPE_GET)
    {
        RtlMoveMemory(HwLatency, &Pin->m_Latency, sizeof(KSRTAUDIO_HWLATENCY));
        Irp->IoStatus.Information = sizeof(KSRTAUDIO_HWLATENCY);
        return STATUS_SUCCESS;
    }
    // Not supported
    return STATUS_NOT_SUPPORTED;
}

NTSTATUS
NTAPI
PinWaveRTAudioGetRTAudioPosition(IN PIRP Irp, IN PKSIDENTIFIER Request, IN OUT PVOID Data)
{
    UNIMPLEMENTED_ONCE;
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS
NTAPI
PinWaveRTAudioGetClockRegister(IN PIRP Irp, IN PKSIDENTIFIER Request, IN OUT PVOID Data)
{
    UNIMPLEMENTED_ONCE;
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS
NTAPI
PinWaveRTAudioGetBufferWithNotification(IN PIRP Irp, IN PKSIDENTIFIER Request, IN OUT PVOID Data)
{
    PSUBDEVICE_DESCRIPTOR Descriptor;
    CPortPinWaveRT *Pin;
    NTSTATUS Status;
    PKSRTAUDIO_BUFFER_PROPERTY_WITH_NOTIFICATION Property;
    PKSRTAUDIO_BUFFER Buffer;

    // Get sub device descriptor
    Descriptor = (PSUBDEVICE_DESCRIPTOR)KSPROPERTY_ITEM_IRP_STORAGE(Irp);

    // Sanity check
    PC_ASSERT(Descriptor);
    PC_ASSERT(Descriptor->PortPin);
    PC_ASSERT_IRQL(DISPATCH_LEVEL);

    // Cast to pin impl
    Pin = (CPortPinWaveRT *)Descriptor->PortPin;

    // Get input buffer
    Property = (PKSRTAUDIO_BUFFER_PROPERTY_WITH_NOTIFICATION)Request;

    // a pin has one buffer
    if (Pin->m_Mdl)
        return STATUS_INVALID_DEVICE_REQUEST;

    /* The request describes audio duration, not the backing allocation size.
     * Let the miniport choose its byte/frame alignment and allocate the MDL. */
    Status = Pin->m_StreamNotification->AllocateBufferWithNotification(Property->NotificationCount, Property->RequestedBufferSize, &Pin->m_Mdl, &Pin->m_CommonBufferSize, &Pin->m_CommonBufferOffset, &Pin->m_CacheType);
    if (!NT_SUCCESS(Status))
    {
        // Failed to allocate buffer
        DPRINT1("AllocateBufferWithNotification failed with %x\n", Status);
        return Status;
    }
    // Get output buffer
    Buffer = (PKSRTAUDIO_BUFFER)Data;

    // Map buffer, a failure is an exception in this mode
    _SEH2_TRY
    {
        Pin->m_UserAddress = MmMapLockedPagesSpecifyCache(
            Pin->m_Mdl, UserMode, Pin->m_CacheType, Property->BaseAddress, FALSE, NormalPagePriority);
        if (!Pin->m_UserAddress)
            Status = STATUS_INSUFFICIENT_RESOURCES;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Pin->m_UserAddress = NULL;
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    if (!Pin->m_UserAddress)
    {
        DPRINT1("MmMapLockedPagesSpecifyCache failed with %x\n", Status);
        Pin->m_StreamNotification->FreeBufferWithNotification(Pin->m_Mdl, Pin->m_CommonBufferSize);
        Pin->m_Mdl = NULL;
        Pin->m_CommonBufferSize = 0;
        return Status;
    }

    // The mapping belongs to this process
    Pin->m_UserProcess = PsGetCurrentProcess();
    ObReferenceObject(Pin->m_UserProcess);

    // Return result
    Buffer->BufferAddress = (PUCHAR)Pin->m_UserAddress + Pin->m_CommonBufferOffset;
    Buffer->ActualBufferSize = Pin->m_CommonBufferSize;
    Buffer->CallMemoryBarrier = Pin->m_CacheType == MmWriteCombined;

    Irp->IoStatus.Information = sizeof(KSRTAUDIO_BUFFER);
    DPRINT("PinWaveRTAudioGetBufferWithNotification success\n");
    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
PinWaveRTAudioRegisterNotificationEvent(IN PIRP Irp, IN PKSIDENTIFIER Request, IN OUT PVOID Data)
{
    PSUBDEVICE_DESCRIPTOR Descriptor;
    CPortPinWaveRT *Pin;
    NTSTATUS Status;
    PKSRTAUDIO_NOTIFICATION_EVENT_PROPERTY Property;

    DPRINT("PinWaveRTAudioRegisterNotificationEvent entered\n");

    // Get sub device descriptor
    Descriptor = (PSUBDEVICE_DESCRIPTOR)KSPROPERTY_ITEM_IRP_STORAGE(Irp);

    // Sanity check
    PC_ASSERT(Descriptor);
    PC_ASSERT(Descriptor->PortPin);
    PC_ASSERT_IRQL(DISPATCH_LEVEL);

    // Cast to pin impl
    Pin = (CPortPinWaveRT *)Descriptor->PortPin;

    // Get input buffer
    Property = (PKSRTAUDIO_NOTIFICATION_EVENT_PROPERTY)Request;

    // a pin has one event
    if (Pin->m_UserEvent)
        return STATUS_INVALID_DEVICE_REQUEST;

    // Referece notification event
    Status = ObReferenceObjectByHandle(
        Property->NotificationEvent, EVENT_MODIFY_STATE, *ExEventObjectType, UserMode, (PVOID*) &Pin->m_UserEvent, NULL);
    if (!NT_SUCCESS(Status))
    {
        // Failed to reference event
        DPRINT1("ObReferenceObjectByHandle failed with %x\n", Status);
        return Status;
    }

    // Register event
    Status = Pin->m_StreamNotification->RegisterNotificationEvent(Pin->m_UserEvent);
    if (!NT_SUCCESS(Status))
    {
        ObDereferenceObject(Pin->m_UserEvent);
        Pin->m_UserEvent = NULL;
        DPRINT1("RegisterNotificationEvent failed with %x\n", Status);
        return Status;
    }

    // Done
    Irp->IoStatus.Information = 0;
    DPRINT("PinWaveRTAudioRegisterNotificationEvent success\n");
    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
PinWaveRTAudioUnregisterNotificationEvent(IN PIRP Irp, IN PKSIDENTIFIER Request, IN OUT PVOID Data)
{
    PKEVENT Event;
    PSUBDEVICE_DESCRIPTOR Descriptor;
    CPortPinWaveRT *Pin;
    NTSTATUS Status;
    PKSRTAUDIO_NOTIFICATION_EVENT_PROPERTY Property;

    // Get sub device descriptor
    Descriptor = (PSUBDEVICE_DESCRIPTOR)KSPROPERTY_ITEM_IRP_STORAGE(Irp);

    // Sanity check
    PC_ASSERT(Descriptor);
    PC_ASSERT(Descriptor->PortPin);
    PC_ASSERT_IRQL(DISPATCH_LEVEL);

    // Cast to pin impl
    Pin = (CPortPinWaveRT *)Descriptor->PortPin;

    // Get input buffer
    Property = (PKSRTAUDIO_NOTIFICATION_EVENT_PROPERTY)Request;

    // Reference notification event
    Status = ObReferenceObjectByHandle(
        Property->NotificationEvent, EVENT_MODIFY_STATE, *ExEventObjectType, UserMode, (PVOID*) &Event, NULL);
    if (!NT_SUCCESS(Status))
    {
        // Failed to reference event
        DPRINT1("ObReferenceObjectByHandle failed with %x\n", Status);
        return Status;
    }
    ObDereferenceObject(Event);

    // Only the registered one can be taken back, the pin has its own reference
    if (Event != Pin->m_UserEvent)
        return STATUS_INVALID_PARAMETER;

    // Unregister event
    Status = Pin->m_StreamNotification->UnregisterNotificationEvent(Pin->m_UserEvent);
    if (!NT_SUCCESS(Status))
    {
        // Failed to reference event
        DPRINT1("RegisterNotificationEvent failed with %x\n", Status);
        return Status;
    }
    ObDereferenceObject(Pin->m_UserEvent);
    Pin->m_UserEvent = NULL;

    // Done
    Irp->IoStatus.Information = 0;
    return STATUS_SUCCESS;
}

#if (NTDDI_VERSION >= NTDDI_WIN7)
NTSTATUS
NTAPI
PinWaveRTAudioQueryNotificationSupport(IN PIRP Irp, IN PKSIDENTIFIER Request, IN OUT PVOID Data)
{
    PSUBDEVICE_DESCRIPTOR Descriptor = (PSUBDEVICE_DESCRIPTOR)KSPROPERTY_ITEM_IRP_STORAGE(Irp);
    CPortPinWaveRT *Pin = (CPortPinWaveRT *)Descriptor->PortPin;

    UNREFERENCED_PARAMETER(Request);
    *(PBOOL)Data = Pin->m_StreamNotification != NULL;
    Irp->IoStatus.Information = sizeof(BOOL);
    return STATUS_SUCCESS;
}
#endif

#if (NTDDI_VERSION >= NTDDI_THRESHOLD)
NTSTATUS
NTAPI
PinWaveRTAudioGetPacketCount(IN PIRP Irp, IN PKSIDENTIFIER Request, IN OUT PVOID Data)
{
    PSUBDEVICE_DESCRIPTOR Descriptor = (PSUBDEVICE_DESCRIPTOR)KSPROPERTY_ITEM_IRP_STORAGE(Irp);
    CPortPinWaveRT *Pin = (CPortPinWaveRT *)Descriptor->PortPin;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(Request);
    if (!Pin->m_OutputStream)
        return STATUS_NOT_SUPPORTED;

    Status = Pin->m_OutputStream->GetPacketCount((PULONG)Data);
    if (NT_SUCCESS(Status))
        Irp->IoStatus.Information = sizeof(ULONG);
    return Status;
}

NTSTATUS
NTAPI
PinWaveRTAudioGetPresentationPosition(IN PIRP Irp, IN PKSIDENTIFIER Request, IN OUT PVOID Data)
{
    PSUBDEVICE_DESCRIPTOR Descriptor = (PSUBDEVICE_DESCRIPTOR)KSPROPERTY_ITEM_IRP_STORAGE(Irp);
    CPortPinWaveRT *Pin = (CPortPinWaveRT *)Descriptor->PortPin;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(Request);
    if (!Pin->m_OutputStream)
        return STATUS_NOT_SUPPORTED;

    Status = Pin->m_OutputStream->GetOutputStreamPresentationPosition((PKSAUDIO_PRESENTATION_POSITION)Data);
    if (NT_SUCCESS(Status))
        Irp->IoStatus.Information = sizeof(KSAUDIO_PRESENTATION_POSITION);
    return Status;
}

NTSTATUS
NTAPI
PinWaveRTAudioSetWritePacket(IN PIRP Irp, IN PKSIDENTIFIER Request, IN OUT PVOID Data)
{
    PSUBDEVICE_DESCRIPTOR Descriptor = (PSUBDEVICE_DESCRIPTOR)KSPROPERTY_ITEM_IRP_STORAGE(Irp);
    CPortPinWaveRT *Pin = (CPortPinWaveRT *)Descriptor->PortPin;
    PKSRTAUDIO_SETWRITEPACKET_INFO Packet = (PKSRTAUDIO_SETWRITEPACKET_INFO)Data;

    UNREFERENCED_PARAMETER(Request);
    if (!Pin->m_OutputStream)
        return STATUS_NOT_SUPPORTED;

    Irp->IoStatus.Information = 0;
    return Pin->m_OutputStream->SetWritePacket(Packet->PacketNumber, Packet->Flags, Packet->EosPacketLength);
}
#endif

//==================================================================================================================================

NTSTATUS
NTAPI
CPortPinWaveRT::QueryInterface(
    IN  REFIID refiid,
    OUT PVOID* Output)
{
    UNICODE_STRING GuidString;

    DPRINT("IServiceSink_fnQueryInterface entered\n");

    if (IsEqualGUIDAligned(refiid, IID_IIrpTarget) ||
        IsEqualGUIDAligned(refiid, IID_IUnknown))
    {
        *Output = PVOID(PUNKNOWN((IIrpTarget*)this));
        PUNKNOWN(*Output)->AddRef();
        return STATUS_SUCCESS;
    }
    if (RtlStringFromGUID(refiid, &GuidString) == STATUS_SUCCESS)
    {
        DPRINT1("IPinWaveRT_fnQueryInterface no interface!!! iface %S\n", GuidString.Buffer);
        ASSERT(FALSE);
        RtlFreeUnicodeString(&GuidString);
    }
    return STATUS_UNSUCCESSFUL;
}

//==================================================================================================================================

NTSTATUS
NTAPI
CPortPinWaveRT::NewIrpTarget(
    OUT struct IIrpTarget **OutTarget,
    IN PCWSTR Name,
    IN PUNKNOWN Unknown,
    IN POOL_TYPE PoolType,
    IN PDEVICE_OBJECT DeviceObject,
    IN PIRP Irp,
    IN KSOBJECT_CREATE *CreateObject)
{
    UNIMPLEMENTED;
    return STATUS_UNSUCCESSFUL;
}

NTSTATUS
CPortPinWaveRT::HandleState(
    IN PIRP Irp,
    IN BOOLEAN Set)
{
    PIO_STACK_LOCATION IoStack = IoGetCurrentIrpStackLocation(Irp);
    KSSTATE State;
    NTSTATUS Status;

    if (IoStack->Parameters.DeviceIoControl.OutputBufferLength < sizeof(KSSTATE))
    {
        Irp->IoStatus.Information = sizeof(KSSTATE);
        return STATUS_BUFFER_TOO_SMALL;
    }

    if (!Set)
    {
        State = m_State;
        Status = PcWriteResult(Irp, Irp->UserBuffer, &State, sizeof(State));
        if (NT_SUCCESS(Status))
            Irp->IoStatus.Information = sizeof(State);
        return Status;
    }

    Status = PcReadRequest(Irp, &State, Irp->UserBuffer, sizeof(State));
    if (!NT_SUCCESS(Status))
        return Status;

    if (State < KSSTATE_STOP || State > KSSTATE_RUN)
        return STATUS_INVALID_PARAMETER;

    if (!m_Stream)
        return STATUS_UNSUCCESSFUL;

    Status = m_Stream->SetState(State);
    DPRINT("Setting state %u %x\n", State, Status);
    if (NT_SUCCESS(Status))
        m_State = State;

    return Status;
}

NTSTATUS
CPortPinWaveRT::HandleDataFormat(
    IN PIRP Irp,
    IN BOOLEAN Set)
{
    PIO_STACK_LOCATION IoStack = IoGetCurrentIrpStackLocation(Irp);
    ULONG Length = IoStack->Parameters.DeviceIoControl.OutputBufferLength;
    PKSDATAFORMAT Format;
    NTSTATUS Status;

    if (!Set)
    {
        if (!m_Format)
            return STATUS_UNSUCCESSFUL;

        if (m_Format->FormatSize > Length)
        {
            Irp->IoStatus.Information = m_Format->FormatSize;
            return STATUS_BUFFER_TOO_SMALL;
        }

        Status = PcWriteResult(Irp, Irp->UserBuffer, m_Format, m_Format->FormatSize);
        if (NT_SUCCESS(Status))
            Irp->IoStatus.Information = m_Format->FormatSize;
        return Status;
    }

    if (Length < sizeof(KSDATAFORMAT))
        return STATUS_INVALID_PARAMETER;

    Format = (PKSDATAFORMAT)AllocateItem(NonPagedPool, Length, TAG_PORTCLASS);
    if (!Format)
        return STATUS_NO_MEMORY;

    Status = PcReadRequest(Irp, Format, Irp->UserBuffer, Length);
    if (NT_SUCCESS(Status) && (Format->FormatSize < sizeof(KSDATAFORMAT) || Format->FormatSize > Length ||
                               !PcIsFormatComplete(Format)))
        Status = STATUS_INVALID_PARAMETER;

    if (NT_SUCCESS(Status))
    {
        if (m_Format && m_Format->FormatSize == Format->FormatSize &&
            RtlCompareMemory(Format, m_Format, Format->FormatSize) == Format->FormatSize)
        {
            // format is identical
            Irp->IoStatus.Information = Format->FormatSize;
            FreeItem(Format, TAG_PORTCLASS);
            return STATUS_SUCCESS;
        }

        Status = m_Stream ? m_Stream->SetFormat(Format) : STATUS_UNSUCCESSFUL;
        if (NT_SUCCESS(Status))
        {
            if (m_Format)
                FreeItem(m_Format, TAG_PORTCLASS);

            m_Format = Format;
            Irp->IoStatus.Information = Format->FormatSize;
            return STATUS_SUCCESS;
        }

        DPRINT("Failed to set format %x\n", Status);
        Status = STATUS_UNSUCCESSFUL;
    }

    FreeItem(Format, TAG_PORTCLASS);
    return Status;
}

NTSTATUS
NTAPI
CPortPinWaveRT::HandleKsProperty(
    IN PIRP Irp)
{
    KSPROPERTY Property;
    NTSTATUS Status;
    PIO_STACK_LOCATION IoStack;

    IoStack = IoGetCurrentIrpStackLocation(Irp);

    DPRINT("IPortPinWave_HandleKsProperty entered\n");

    Irp->IoStatus.Information = 0;
    if (IoStack->Parameters.DeviceIoControl.InputBufferLength < sizeof(KSPROPERTY))
        Status = STATUS_INVALID_PARAMETER;
    else
        Status = PcReadRequest(Irp, &Property, IoStack->Parameters.DeviceIoControl.Type3InputBuffer, sizeof(Property));

    if (!NT_SUCCESS(Status))
    {
        Irp->IoStatus.Status = Status;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return Status;
    }

    if (IsEqualGUIDAligned(Property.Set, KSPROPSETID_Connection) &&
        (Property.Flags & (KSPROPERTY_TYPE_SET | KSPROPERTY_TYPE_GET)) &&
        (Property.Id == KSPROPERTY_CONNECTION_STATE || Property.Id == KSPROPERTY_CONNECTION_DATAFORMAT))
    {
        CPinLock Lock(&m_Mutex);

        if (Property.Id == KSPROPERTY_CONNECTION_STATE)
            Status = HandleState(Irp, (Property.Flags & KSPROPERTY_TYPE_SET) != 0);
        else
            Status = HandleDataFormat(Irp, (Property.Flags & KSPROPERTY_TYPE_SET) != 0);

    }
    else
    {
        /* handle property with subdevice descriptor */
        Status = PcHandlePinProperty(&m_Mutex, Irp, m_Descriptor);
    }

    if (Status != STATUS_PENDING)
    {
        Irp->IoStatus.Status = Status;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
    }
    return Status;
}

NTSTATUS
NTAPI
CPortPinWaveRT::DeviceIoControl(
    IN PDEVICE_OBJECT DeviceObject,
    IN PIRP Irp)
{
    PIO_STACK_LOCATION IoStack;

    IoStack = IoGetCurrentIrpStackLocation(Irp);

    switch (IoStack->Parameters.DeviceIoControl.IoControlCode)
    {
        case IOCTL_KS_PROPERTY:
            return HandleKsProperty(Irp);

        case IOCTL_KS_ENABLE_EVENT:
            IoStack = IoGetCurrentIrpStackLocation(Irp);
            Irp->IoStatus.Status = PcHandleEnableEventWithTable(Irp,
                                                                 m_Descriptor);
            if (Irp->IoStatus.Status != STATUS_PENDING)
                IoCompleteRequest(Irp, IO_NO_INCREMENT);
            return Irp->IoStatus.Status;

        case IOCTL_KS_DISABLE_EVENT:
            Irp->IoStatus.Status = PcHandleDisableEventWithTable(Irp,
                                                                  m_Descriptor);
            if (Irp->IoStatus.Status != STATUS_PENDING)
                IoCompleteRequest(Irp, IO_NO_INCREMENT);
            return Irp->IoStatus.Status;

        case IOCTL_KS_HANDSHAKE:
            /* FIXME UNIMPLEMENTED */
            UNIMPLEMENTED_ONCE;
            break;

        case IOCTL_KS_METHOD:
            /* FIXME UNIMPLEMENTED */
            UNIMPLEMENTED_ONCE;
            return KsDefaultDeviceIoCompletion(DeviceObject, Irp);

        default:
            return KsDefaultDeviceIoCompletion(DeviceObject, Irp);
    }

    Irp->IoStatus.Information = 0;
    Irp->IoStatus.Status = STATUS_UNSUCCESSFUL;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);

    return STATUS_UNSUCCESSFUL;
}

NTSTATUS
NTAPI
CPortPinWaveRT::Read(
    IN PDEVICE_OBJECT DeviceObject,
    IN PIRP Irp)
{
    return KsDispatchInvalidDeviceRequest(DeviceObject, Irp);
}

NTSTATUS
NTAPI
CPortPinWaveRT::Write(
    IN PDEVICE_OBJECT DeviceObject,
    IN PIRP Irp)
{
    return KsDispatchInvalidDeviceRequest(DeviceObject, Irp);
}

NTSTATUS
NTAPI
CPortPinWaveRT::Flush(
    IN PDEVICE_OBJECT DeviceObject,
    IN PIRP Irp)
{
    return KsDispatchInvalidDeviceRequest(DeviceObject, Irp);
}

VOID
NTAPI
CloseStreamRoutine(
    IN PDEVICE_OBJECT  DeviceObject,
    IN PVOID Context)
{
    PMINIPORTWAVERTSTREAM Stream;
    NTSTATUS Status;
    ISubdevice *ISubDevice;
    PSUBDEVICE_DESCRIPTOR Descriptor;
    CPortPinWaveRT * This;
    PCLOSESTREAM_CONTEXT Ctx = (PCLOSESTREAM_CONTEXT)Context;

    This = (CPortPinWaveRT*)Ctx->Pin;

    DPRINT("CloseStreamRoutine entered Irql %u\n", KeGetCurrentIrql());

    if (This->m_Stream)
    {
        if (This->m_State != KSSTATE_STOP)
        {
            DPRINT("Set state to stop %u\n", This->m_State);

            if (This->m_State == KSSTATE_RUN)
            {
                DPRINT("Setting to pause\n");
                This->m_Stream->SetState(KSSTATE_PAUSE);
                This->m_State = KSSTATE_PAUSE;
            }

            if (This->m_State == KSSTATE_PAUSE)
            {
                DPRINT("Setting to acquire\n");
                This->m_Stream->SetState(KSSTATE_ACQUIRE);
                This->m_State = KSSTATE_ACQUIRE;
            }
            if (This->m_State == KSSTATE_ACQUIRE)
            {
                DPRINT("Setting to stop\n");
                This->m_Stream->SetState(KSSTATE_STOP);
                This->m_State = KSSTATE_STOP;
            }
        }
    }

    if (This->m_StreamNotification)
    {
        if (This->m_UserAddress)
        {
            KAPC_STATE ApcState;

            // The mapping goes away with its process, which can end before the pin is closed
            if (NT_SUCCESS(PsAcquireProcessExitSynchronization(This->m_UserProcess)))
            {
                KeStackAttachProcess((PKPROCESS)This->m_UserProcess, &ApcState);
                MmUnmapLockedPages(This->m_UserAddress, This->m_Mdl);
                KeUnstackDetachProcess(&ApcState);
                PsReleaseProcessExitSynchronization(This->m_UserProcess);
            }

            ObDereferenceObject(This->m_UserProcess);
            This->m_UserProcess = NULL;
            This->m_UserAddress = NULL;
        }
        if (This->m_CommonBufferSize)
        {
            DPRINT("Before FreeBufferWithNotification\n");
            This->m_StreamNotification->FreeBufferWithNotification(This->m_Mdl, This->m_CommonBufferSize);
            This->m_Mdl = NULL;
            This->m_CommonBufferSize = 0;
        }
        DPRINT("Before UnregisterNotificationEvent\n");
        if (This->m_UserEvent)
        {
            This->m_StreamNotification->UnregisterNotificationEvent(This->m_UserEvent);
            ObDereferenceObject(This->m_UserEvent);
            This->m_UserEvent = NULL;
        }
        DPRINT("Before StreamNotification->Release\n");
        This->m_StreamNotification->Release();
        This->m_StreamNotification = NULL;
    }

    if (This->m_OutputStream)
    {
        This->m_OutputStream->Release();
        This->m_OutputStream = NULL;
    }

    Status = This->m_Port->QueryInterface(IID_ISubdevice, (PVOID*)&ISubDevice);
    if (NT_SUCCESS(Status))
    {
        Status = ISubDevice->GetDescriptor(&Descriptor);
        if (NT_SUCCESS(Status))
        {
            Descriptor->Factory.Instances[This->m_ConnectDetails->PinId].CurrentPinInstanceCount--;
        }
        ISubDevice->Release();
    }

    if (This->m_Format)
    {
        FreeItem(This->m_Format, TAG_PORTCLASS);
        This->m_Format = NULL;
    }

    // Complete the irp
    Ctx->Irp->IoStatus.Information = 0;
    Ctx->Irp->IoStatus.Status = STATUS_SUCCESS;
    IoCompleteRequest(Ctx->Irp, IO_NO_INCREMENT);

    // Free the work item
    IoFreeWorkItem(Ctx->WorkItem);

    // Free work item ctx
    FreeItem(Ctx, TAG_PORTCLASS);

    if (This->m_Stream)
    {
        Stream = This->m_Stream;
        This->m_Stream = NULL;
        DPRINT("Closing stream at Irql %u\n", KeGetCurrentIrql());
        Stream->Release();
    }

    DPRINT("Freeing Pin %p\n", This);
    This->Release();
}

NTSTATUS
NTAPI
CPortPinWaveRT::Close(
    IN PDEVICE_OBJECT DeviceObject,
    IN PIRP Irp)
{
    PCLOSESTREAM_CONTEXT Ctx;
    PIO_STACK_LOCATION IoStack;

    IoStack = IoGetCurrentIrpStackLocation(Irp);
    if (m_Descriptor->EventList && m_Descriptor->EventListLock)
    {
        KsFreeEventList(IoStack->FileObject,
                        m_Descriptor->EventList,
                        KSEVENTS_SPINLOCK,
                        m_Descriptor->EventListLock);
    }

    if (m_Stream)
    {
        Ctx = (PCLOSESTREAM_CONTEXT)AllocateItem(NonPagedPool, sizeof(CLOSESTREAM_CONTEXT), TAG_PORTCLASS);
        if (!Ctx)
        {
            DPRINT("Failed to allocate stream context\n");
            goto cleanup;
        }

        Ctx->WorkItem = IoAllocateWorkItem(DeviceObject);
        if (!Ctx->WorkItem)
        {
            DPRINT("Failed to allocate work item\n");
            goto cleanup;
        }

        Ctx->Irp = Irp;
        Ctx->Pin = this;

        IoMarkIrpPending(Irp);
        Irp->IoStatus.Information = 0;
        Irp->IoStatus.Status = STATUS_PENDING;

        // Defer work item
        IoQueueWorkItem(Ctx->WorkItem, CloseStreamRoutine, DelayedWorkQueue, (PVOID)Ctx);
        // Return result
        return STATUS_PENDING;
    }
    Irp->IoStatus.Information = 0;
    Irp->IoStatus.Status = STATUS_SUCCESS;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);

    return STATUS_SUCCESS;

cleanup:

    if (Ctx)
        FreeItem(Ctx, TAG_PORTCLASS);

    Irp->IoStatus.Information = 0;
    Irp->IoStatus.Status = STATUS_UNSUCCESSFUL;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_UNSUCCESSFUL;

}

NTSTATUS
NTAPI
CPortPinWaveRT::QuerySecurity(
    IN PDEVICE_OBJECT DeviceObject,
    IN PIRP Irp)
{
    return KsDispatchInvalidDeviceRequest(DeviceObject, Irp);
}

NTSTATUS
NTAPI
CPortPinWaveRT::SetSecurity(
    IN PDEVICE_OBJECT DeviceObject,
    IN PIRP Irp)
{
    return KsDispatchInvalidDeviceRequest(DeviceObject, Irp);
}

BOOLEAN
NTAPI
CPortPinWaveRT::FastDeviceIoControl(
    IN PFILE_OBJECT FileObject,
    IN BOOLEAN Wait,
    IN PVOID InputBuffer,
    IN ULONG InputBufferLength,
    OUT PVOID OutputBuffer,
    IN ULONG OutputBufferLength,
    IN ULONG IoControlCode,
    OUT PIO_STATUS_BLOCK StatusBlock,
    IN PDEVICE_OBJECT DeviceObject)
{
    return FALSE;
}

BOOLEAN
NTAPI
CPortPinWaveRT::FastRead(
    IN PFILE_OBJECT FileObject,
    IN PLARGE_INTEGER FileOffset,
    IN ULONG Length,
    IN BOOLEAN Wait,
    IN ULONG LockKey,
    IN PVOID Buffer,
    OUT PIO_STATUS_BLOCK StatusBlock,
    IN PDEVICE_OBJECT DeviceObject)
{
    return FALSE;
}

BOOLEAN
NTAPI
CPortPinWaveRT::FastWrite(
    IN PFILE_OBJECT FileObject,
    IN PLARGE_INTEGER FileOffset,
    IN ULONG Length,
    IN BOOLEAN Wait,
    IN ULONG LockKey,
    IN PVOID Buffer,
    OUT PIO_STATUS_BLOCK StatusBlock,
    IN PDEVICE_OBJECT DeviceObject)
{
    return FALSE;
}

NTSTATUS
NTAPI
CPortPinWaveRT::Init(
    IN PPORTWAVERT Port,
    IN PPORTFILTERWAVERT Filter,
    IN KSPIN_CONNECT * ConnectDetails,
    IN KSPIN_DESCRIPTOR * KsPinDescriptor,
    IN PDEVICE_OBJECT DeviceObject)
{
    NTSTATUS Status;
    PKSDATAFORMAT DataFormat;
    ISubdevice *Subdevice = NULL;
    PSUBDEVICE_DESCRIPTOR SubDeviceDescriptor = NULL;

    KeInitializeMutex(&m_Mutex, 0);

    Port->AddRef();
    Filter->AddRef();

    m_Port = Port;
    m_Filter = Filter;
    m_KsPinDescriptor = KsPinDescriptor;
    m_ConnectDetails = ConnectDetails;
    m_Miniport = GetWaveRTMiniport(Port);

    DataFormat = (PKSDATAFORMAT)(ConnectDetails + 1);

    DPRINT("CPortPinWaveRT::Init entered\n");

    m_Format = (PKSDATAFORMAT)AllocateItem(NonPagedPool, DataFormat->FormatSize, TAG_PORTCLASS);
    if (!m_Format)
        return STATUS_INSUFFICIENT_RESOURCES;

    RtlMoveMemory(m_Format, DataFormat, DataFormat->FormatSize);

    Status = NewPortWaveRTStream(&m_PortStream);
    if (!NT_SUCCESS(Status))
    {
        goto cleanup;
    }
    if (KsPinDescriptor->DataFlow == KSPIN_DATAFLOW_IN)
    {
        m_Capture = FALSE;
    }
    else if (KsPinDescriptor->DataFlow == KSPIN_DATAFLOW_OUT)
    {
        m_Capture = TRUE;
    }
    else
    {
        DPRINT("Unexpected Communication %u DataFlow %u\n", KsPinDescriptor->Communication, KsPinDescriptor->DataFlow);
        KeBugCheck(0);
        while(TRUE);
    }
    Status = m_Miniport->NewStream(&m_Stream, m_PortStream, ConnectDetails->PinId, m_Capture, m_Format);
    DPRINT("CPortPinWaveRT::Init Status %x\n", Status);
    if (!NT_SUCCESS(Status))
        goto cleanup;

    // Get subdevice interface
    Status = Port->QueryInterface(IID_ISubdevice, (PVOID *)&Subdevice);

    if (!NT_SUCCESS(Status))
        goto cleanup;

    Status = Subdevice->GetDescriptor(&SubDeviceDescriptor);
    if (!NT_SUCCESS(Status))
    {
        // Failed to get descriptor
        Subdevice->Release();
        goto cleanup;
    }

    // Initialize event management
    InitializeListHead(&m_EventList);
    KeInitializeSpinLock(&m_EventListLock);

    Status = PcCreateSubdeviceDescriptor(
        &m_Descriptor, SubDeviceDescriptor->InterfaceCount, SubDeviceDescriptor->Interfaces,
        0, /* FIXME KSINTERFACE_STANDARD with KSINTERFACE_STANDARD_STREAMING / KSINTERFACE_STANDARD_LOOPED_STREAMING */
        NULL,
        sizeof(PinWaveRTPropertySet) / sizeof(KSPROPERTY_SET),
        PinWaveRTPropertySet,
        0,
        0,
        0,
        NULL,
        0,
        NULL,
        SubDeviceDescriptor->DeviceDescriptor);
    if (!NT_SUCCESS(Status))
    {
        Subdevice->Release();
        goto cleanup;
    }

    m_Descriptor->UnknownStream = (PUNKNOWN)m_Stream;
    m_Descriptor->UnknownMiniport = SubDeviceDescriptor->UnknownMiniport;
    m_Descriptor->PortPin = (PVOID)this;
    m_Descriptor->IsPin = TRUE;
    m_Descriptor->PinId = ConnectDetails->PinId;
    m_Descriptor->EventList = &m_EventList;
    m_Descriptor->EventListLock = &m_EventListLock;

    // Release subdevice descriptor
    Subdevice->Release();

    m_Stream->GetHWLatency(&m_Latency);
    DPRINT("Latency FifoSize %u ChipsetDelay %u CodecDelay %u\n", m_Latency.FifoSize, m_Latency.ChipsetDelay, m_Latency.CodecDelay);

    Status = m_Stream->QueryInterface(IID_IMiniportWaveRTStreamNotification, (PVOID*)&m_StreamNotification);
    if (!NT_SUCCESS(Status))
    {
        DPRINT("QueryInterface failed with %x\n", Status);
        goto cleanup;
    }

    if (!m_Capture)
    {
        Status = m_Stream->QueryInterface(IID_IMiniportWaveRTOutputStream, (PVOID*)&m_OutputStream);
        if (!NT_SUCCESS(Status))
            m_OutputStream = NULL;
    }
    m_State = KSSTATE_STOP;
    return STATUS_SUCCESS;

cleanup:
    if (m_Format)
    {
        FreeItem(m_Format, TAG_PORTCLASS);
        m_Format = NULL;
    }

    if (m_StreamNotification)
    {
        if (m_CommonBuffer)
        {
            m_StreamNotification->FreeBufferWithNotification(m_Mdl, m_CommonBufferSize);
            m_Mdl = NULL;
            m_CommonBufferSize = 0;
            m_CommonBuffer = NULL;
            m_CommonBufferOffset = 0;
        }
        m_StreamNotification->Release();
        m_StreamNotification = NULL;
    }
    if (m_OutputStream)
    {
        m_OutputStream->Release();
        m_OutputStream = NULL;
    }

    if (m_Stream)
    {
        m_Stream->Release();
        m_Stream = NULL;
    }
    return Status;
}

NTSTATUS
NewPortPinWaveRT(
    OUT IPortPinWaveRT ** OutPin)
{
    CPortPinWaveRT * This;

    This = new(NonPagedPool, TAG_PORTCLASS) CPortPinWaveRT(NULL);
    if (!This)
        return STATUS_INSUFFICIENT_RESOURCES;

    This->AddRef();

    // Store result
    *OutPin = (PPORTPINWAVERT)This;

    return STATUS_SUCCESS;
}
