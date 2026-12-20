/*
 * PROJECT:     LiberNT Kernel
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     I/O container notifications
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include <ntoskrnl.h>
#define NDEBUG
#include <debug.h>

#define TAG_IO_CONTAINER 'nCoI'

typedef struct _IOP_SESSION_REGISTRATION
{
    LIST_ENTRY Link;
    PIO_SESSION_NOTIFICATION_FUNCTION Callback;
    PVOID IoObject;
    ULONG EventMask;
    PVOID Context;
} IOP_SESSION_REGISTRATION, *PIOP_SESSION_REGISTRATION;

static LIST_ENTRY IopSessionRegistrationList = { &IopSessionRegistrationList, &IopSessionRegistrationList };
static EX_PUSH_LOCK IopSessionRegistrationLock;

NTSTATUS
NTAPI
IoRegisterContainerNotification(
    _In_ IO_CONTAINER_NOTIFICATION_CLASS NotificationClass,
    _In_ PIO_CONTAINER_NOTIFICATION_FUNCTION CallbackFunction,
    _In_reads_bytes_opt_(NotificationInformationLength) PVOID NotificationInformation,
    _In_ ULONG NotificationInformationLength,
    _Out_ PVOID CallbackRegistration)
{
    PIO_SESSION_STATE_NOTIFICATION Information = NotificationInformation;
    PIOP_SESSION_REGISTRATION Registration;

    PAGED_CODE();

    if (NotificationClass != IoSessionStateNotification ||
        CallbackFunction == NULL ||
        CallbackRegistration == NULL ||
        Information == NULL ||
        NotificationInformationLength < sizeof(IO_SESSION_STATE_NOTIFICATION) ||
        Information->Size != sizeof(IO_SESSION_STATE_NOTIFICATION) ||
        Information->Flags != 0 ||
        Information->IoObject == NULL ||
        (Information->EventMask != IO_SESSION_STATE_ALL_EVENTS &&
         (Information->EventMask & ~IO_SESSION_STATE_VALID_EVENT_MASK) != 0))
    {
        return STATUS_INVALID_PARAMETER;
    }

    Registration = ExAllocatePoolZero(PagedPool, sizeof(*Registration), TAG_IO_CONTAINER);
    if (Registration == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    Registration->Callback = (PIO_SESSION_NOTIFICATION_FUNCTION)CallbackFunction;
    Registration->IoObject = Information->IoObject;
    Registration->EventMask = Information->EventMask;
    Registration->Context = Information->Context;
    ObReferenceObject(Registration->IoObject);

    KeEnterCriticalRegion();
    ExAcquirePushLockExclusive(&IopSessionRegistrationLock);
    InsertTailList(&IopSessionRegistrationList, &Registration->Link);
    ExReleasePushLockExclusive(&IopSessionRegistrationLock);
    KeLeaveCriticalRegion();

    /* TODO: deliver session events (created, terminated, connected, disconnected, logon, logoff) to the registered callbacks */
    *(PVOID *)CallbackRegistration = Registration;
    return STATUS_SUCCESS;
}

VOID
NTAPI
IoUnregisterContainerNotification(
    _In_ PVOID CallbackRegistration)
{
    PIOP_SESSION_REGISTRATION Registration = CallbackRegistration;

    PAGED_CODE();

    if (Registration == NULL)
        return;

    KeEnterCriticalRegion();
    ExAcquirePushLockExclusive(&IopSessionRegistrationLock);
    RemoveEntryList(&Registration->Link);
    ExReleasePushLockExclusive(&IopSessionRegistrationLock);
    KeLeaveCriticalRegion();

    ObDereferenceObject(Registration->IoObject);
    ExFreePoolWithTag(Registration, TAG_IO_CONTAINER);
}
