/*
 * PROJECT:     LiberNT kernel-mode tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     I/O container (session state) notification registration tests
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include <kmt_test.h>

static
NTSTATUS
NTAPI
SessionCallback(
    _In_ PVOID SessionObject,
    _In_ PVOID IoObject,
    _In_ ULONG Event,
    _In_ PVOID Context,
    _In_reads_bytes_opt_(PayloadLength) PVOID NotificationPayload,
    _In_ ULONG PayloadLength)
{
    return STATUS_SUCCESS;
}

static
NTSTATUS
Register(
    _In_ IO_CONTAINER_NOTIFICATION_CLASS Class,
    _In_ PIO_SESSION_STATE_NOTIFICATION Information,
    _In_ ULONG Length,
    _Out_ PVOID *Registration)
{
    *Registration = NULL;
    return IoRegisterContainerNotification(Class, (PIO_CONTAINER_NOTIFICATION_FUNCTION)SessionCallback,
                                           Information, Length, Registration);
}

START_TEST(IoContainerNotification)
{
    IO_SESSION_STATE_NOTIFICATION Information;
    PVOID Registration, Second;
    NTSTATUS Status;

    RtlZeroMemory(&Information, sizeof(Information));
    Information.Size = sizeof(Information);
    Information.IoObject = KmtDriverObject;
    Information.EventMask = IO_SESSION_STATE_LOGON_EVENT | IO_SESSION_STATE_LOGOFF_EVENT;
    Information.Context = &Information;

    Status = Register(IoSessionStateNotification, &Information, sizeof(Information), &Registration);
    ok_eq_hex(Status, STATUS_SUCCESS);
    ok(Registration != NULL, "no registration handle\n");

    Information.EventMask = IO_SESSION_STATE_ALL_EVENTS;
    Status = Register(IoSessionStateNotification, &Information, sizeof(Information), &Second);
    ok_eq_hex(Status, STATUS_SUCCESS);
    ok(Second != NULL && Second != Registration, "second registration %p, first %p\n", Second, Registration);
    if (NT_SUCCESS(Status))
        IoUnregisterContainerNotification(Second);
    if (Registration != NULL)
        IoUnregisterContainerNotification(Registration);

    Information.EventMask = IO_SESSION_STATE_VALID_EVENT_MASK + 1;
    Status = Register(IoSessionStateNotification, &Information, sizeof(Information), &Registration);
    ok_eq_hex(Status, STATUS_INVALID_PARAMETER);

    Information.EventMask = IO_SESSION_STATE_LOGON_EVENT;
    Status = Register(IoMaxContainerNotificationClass, &Information, sizeof(Information), &Registration);
    ok_eq_hex(Status, STATUS_INVALID_PARAMETER);

    Status = Register(IoSessionStateNotification, &Information, sizeof(Information) - 1, &Registration);
    ok_eq_hex(Status, STATUS_INVALID_PARAMETER);

    Information.Size = sizeof(Information) - 1;
    Status = Register(IoSessionStateNotification, &Information, sizeof(Information), &Registration);
    ok_eq_hex(Status, STATUS_INVALID_PARAMETER);
    Information.Size = sizeof(Information);

    Information.Flags = 1;
    Status = Register(IoSessionStateNotification, &Information, sizeof(Information), &Registration);
    ok_eq_hex(Status, STATUS_INVALID_PARAMETER);
    Information.Flags = 0;

    Status = Register(IoSessionStateNotification, NULL, 0, &Registration);
    ok_eq_hex(Status, STATUS_INVALID_PARAMETER);
}
