/*
 * PROJECT:     LiberNT kernel-mode tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Switch the WFP enforcement mode from a system thread for the enforcement tests
 * COPYRIGHT:   Copyright 2026 LeewayOpenSoftware
 */

#pragma once

#include <drivers/wfp/wfpioctl.h>

typedef struct _WFP_TEST_MODE_REQUEST
{
    ULONG Want;
    NTSTATUS Status;
} WFP_TEST_MODE_REQUEST, *PWFP_TEST_MODE_REQUEST;

static
VOID
NTAPI
WfpTestModeThread(
    _In_ PVOID Context)
{
    PWFP_TEST_MODE_REQUEST Request = Context;
    UNICODE_STRING Name = RTL_CONSTANT_STRING(WFP_ENGINE_DEVICE_NAME);
    OBJECT_ATTRIBUTES Attributes;
    IO_STATUS_BLOCK Iosb;
    WFP_IOCTL_SET_MODE Set;
    HANDLE Handle;
    NTSTATUS Status;

    InitializeObjectAttributes(&Attributes, &Name, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = ZwCreateFile(&Handle, GENERIC_READ | GENERIC_WRITE, &Attributes, &Iosb, NULL,
                          FILE_ATTRIBUTE_NORMAL, 0, FILE_OPEN, FILE_NON_DIRECTORY_FILE, NULL, 0);
    if (NT_SUCCESS(Status))
    {
        RtlZeroMemory(&Set, sizeof(Set));
        Set.Mode = Request->Want;
        Status = ZwDeviceIoControlFile(Handle, NULL, NULL, NULL, &Iosb, IOCTL_WFP_SET_MODE,
                                       &Set, sizeof(Set), NULL, 0);
        ZwClose(Handle);
    }
    Request->Status = Status;
    PsTerminateSystemThread(STATUS_SUCCESS);
}

/* LocalSystem only: the engine checks the token, so the call runs on a system thread. The wait is on
 * the thread object so the driver cannot unload while the thread still runs its code. */
static
NTSTATUS
WfpTestSetMode(
    _In_ ULONG Want)
{
    WFP_TEST_MODE_REQUEST Request;
    PVOID ThreadObject;
    HANDLE Thread;
    NTSTATUS Status;

    Request.Want = Want;
    Request.Status = STATUS_UNSUCCESSFUL;
    Status = PsCreateSystemThread(&Thread, THREAD_ALL_ACCESS, NULL, NULL, NULL,
                                  WfpTestModeThread, &Request);
    if (!NT_SUCCESS(Status))
    {
        return Status;
    }
    Status = ObReferenceObjectByHandle(Thread, SYNCHRONIZE, *PsThreadType, KernelMode, &ThreadObject, NULL);
    ZwClose(Thread);
    if (!NT_SUCCESS(Status))
    {
        return Status;
    }
    KeWaitForSingleObject(ThreadObject, Executive, KernelMode, FALSE, NULL);
    ObDereferenceObject(ThreadObject);
    return Request.Status;
}
