/*
 * PROJECT:         ReactOS kernel-mode tests
 * LICENSE:         LGPLv2+ - See COPYING.LIB in the top level directory
 * PURPOSE:         Kernel-Mode Test Suite NPFS Create test
 * PROGRAMMER:      Thomas Faber <thomas.faber@reactos.org>
 */

#include <kmt_test.h>
#include "npfs.h"

static
VOID
TestCreateNamedPipe(VOID)
{
    NTSTATUS Status;
    HANDLE ServerHandle;
    ULONG MaxInstances;
    ULONG InQuota, OutQuota;
    ULONG Quotas[] = { 0, 1, 2, 1024, PAGE_SIZE - 1, PAGE_SIZE, PAGE_SIZE + 1, 2 * PAGE_SIZE, 8 * PAGE_SIZE, 64 * PAGE_SIZE, 64 * PAGE_SIZE + 1, 128 * PAGE_SIZE };
    ULONG i;
    LARGE_INTEGER Timeout;

    /* Invalid pipe name */
    MaxInstances = 1;
    InQuota = 4096;
    OutQuota = 4096;
    ServerHandle = INVALID_HANDLE_VALUE;
    Status = NpCreatePipe(&ServerHandle,
                          DEVICE_NAMED_PIPE L"",
                          BYTE_STREAM, QUEUE, BYTE_STREAM, DUPLEX,
                          MaxInstances,
                          InQuota,
                          OutQuota);
    ok_eq_hex(Status, STATUS_OBJECT_NAME_INVALID);
    ok_eq_pointer(ServerHandle, INVALID_HANDLE_VALUE);
    if (ServerHandle != NULL && ServerHandle != INVALID_HANDLE_VALUE)
        ObCloseHandle(ServerHandle, KernelMode);

    ServerHandle = INVALID_HANDLE_VALUE;
    Status = NpCreatePipe(&ServerHandle,
                          DEVICE_NAMED_PIPE L"\\",
                          BYTE_STREAM, QUEUE, BYTE_STREAM, DUPLEX,
                          MaxInstances,
                          InQuota,
                          OutQuota);
    ok_eq_hex(Status, STATUS_OBJECT_NAME_INVALID);
    ok_eq_pointer(ServerHandle, INVALID_HANDLE_VALUE);
    if (ServerHandle != NULL && ServerHandle != INVALID_HANDLE_VALUE)
        ObCloseHandle(ServerHandle, KernelMode);

    ServerHandle = INVALID_HANDLE_VALUE;
    Status = NpCreatePipe(&ServerHandle,
                          DEVICE_NAMED_PIPE L"\\\\",
                          BYTE_STREAM, QUEUE, BYTE_STREAM, DUPLEX,
                          MaxInstances,
                          InQuota,
                          OutQuota);
    if (GetNTVersion() >= _WIN32_WINNT_VISTA)
    {
        ok_eq_hex(Status, STATUS_SUCCESS);
        ok(ServerHandle != NULL && ServerHandle != INVALID_HANDLE_VALUE, "ServerHandle = %p\n", ServerHandle);
    }
    else
    {
        ok_eq_hex(Status, STATUS_OBJECT_NAME_INVALID);
        ok_eq_pointer(ServerHandle, INVALID_HANDLE_VALUE);
    }
    if (ServerHandle != NULL && ServerHandle != INVALID_HANDLE_VALUE)
        ObCloseHandle(ServerHandle, KernelMode);

    /* Test in-quota */
    MaxInstances = 1;
    OutQuota = 4096;
    for (i = 0; i < RTL_NUMBER_OF(Quotas); i++)
    {
        InQuota = Quotas[i];
        ServerHandle = INVALID_HANDLE_VALUE;
        Status = NpCreatePipe(&ServerHandle,
                              DEVICE_NAMED_PIPE L"\\KmtestNpfsCreateTestPipe",
                              BYTE_STREAM, QUEUE, BYTE_STREAM, DUPLEX,
                              MaxInstances,
                              InQuota,
                              OutQuota);
        ok_eq_hex(Status, STATUS_SUCCESS);
        ok(ServerHandle != NULL && ServerHandle != INVALID_HANDLE_VALUE, "ServerHandle = %p\n", ServerHandle);
        if (!skip(NT_SUCCESS(Status) && ServerHandle != NULL && ServerHandle != INVALID_HANDLE_VALUE, "No pipe\n"))
        {
            NpCheckServerPipe(ServerHandle,
                              BYTE_STREAM, QUEUE, BYTE_STREAM, DUPLEX,
                              MaxInstances, 1,
                              InQuota, 0,
                              OutQuota, OutQuota,
                              FILE_PIPE_LISTENING_STATE);
            ObCloseHandle(ServerHandle, KernelMode);
            Timeout.QuadPart = -100 * 1000 * 10;
            Status = KeDelayExecutionThread(KernelMode, FALSE, &Timeout);
            ok_eq_hex(Status, STATUS_SUCCESS);
        }
    }
}

/* FILE_PIPE_REJECT_REMOTE_CLIENTS is a valid type bit; a local client still connects; other bits are refused */
static
VOID
TestCreate(VOID)
{
    NTSTATUS Status;
    HANDLE ServerHandle, ClientHandle;

    ServerHandle = INVALID_HANDLE_VALUE;
    Status = NpCreatePipe(&ServerHandle,
                          DEVICE_NAMED_PIPE L"\\KmtestNpfsRejectRemote",
                          BYTE_STREAM, QUEUE, BYTE_STREAM | FILE_PIPE_REJECT_REMOTE_CLIENTS, DUPLEX,
                          1,
                          4096,
                          4096);
    ok_eq_hex(Status, STATUS_SUCCESS);
    ok(ServerHandle != NULL && ServerHandle != INVALID_HANDLE_VALUE, "ServerHandle = %p\n", ServerHandle);
    if (NT_SUCCESS(Status))
    {
        ClientHandle = INVALID_HANDLE_VALUE;
        Status = NpOpenPipe(&ClientHandle,
                            DEVICE_NAMED_PIPE L"\\KmtestNpfsRejectRemote",
                            FILE_PIPE_FULL_DUPLEX);
        ok_eq_hex(Status, STATUS_SUCCESS);
        if (ClientHandle != NULL && ClientHandle != INVALID_HANDLE_VALUE)
            ObCloseHandle(ClientHandle, KernelMode);
        ObCloseHandle(ServerHandle, KernelMode);
    }

    ServerHandle = INVALID_HANDLE_VALUE;
    Status = NpCreatePipe(&ServerHandle,
                          DEVICE_NAMED_PIPE L"\\KmtestNpfsRejectRemote",
                          BYTE_STREAM, QUEUE, FILE_PIPE_TYPE_VALID_MASK + 1, DUPLEX,
                          1,
                          4096,
                          4096);
    ok_eq_hex(Status, STATUS_INVALID_PARAMETER);
    if (ServerHandle != NULL && ServerHandle != INVALID_HANDLE_VALUE)
        ObCloseHandle(ServerHandle, KernelMode);
}

/* The SMB server marks the opens it performs for remote clients with the network open ECP; mimic one */
static const GUID KmtNetworkOpenEcpGuid =
    {0xc584edbf, 0x00df, 0x4d28, {0xb8, 0x84, 0x35, 0xba, 0xca, 0x89, 0x11, 0xe8}};

static
NTSTATUS
NpOpenPipeAsRemoteClient(
    OUT PHANDLE ClientHandle,
    IN PCWSTR PipePath)
{
    UNICODE_STRING ObjectName;
    OBJECT_ATTRIBUTES ObjectAttributes;
    IO_STATUS_BLOCK IoStatusBlock;
    IO_DRIVER_CREATE_CONTEXT DriverContext;
    PECP_LIST EcpList = NULL;
    PVOID EcpContext = NULL;
    NTSTATUS Status;

    Status = FsRtlAllocateExtraCreateParameterList(0, &EcpList);
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = FsRtlAllocateExtraCreateParameter(&KmtNetworkOpenEcpGuid,
                                               sizeof(NETWORK_OPEN_ECP_CONTEXT),
                                               0,
                                               NULL,
                                               'pEmK',
                                               &EcpContext);
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
    {
        FsRtlFreeExtraCreateParameterList(EcpList);
        return Status;
    }
    RtlZeroMemory(EcpContext, sizeof(NETWORK_OPEN_ECP_CONTEXT));

    Status = FsRtlInsertExtraCreateParameter(EcpList, EcpContext);
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
    {
        FsRtlFreeExtraCreateParameter(EcpContext);
        FsRtlFreeExtraCreateParameterList(EcpList);
        return Status;
    }

    IoInitializeDriverCreateContext(&DriverContext);
    DriverContext.ExtraCreateParameter = EcpList;

    RtlInitUnicodeString(&ObjectName, PipePath);
    InitializeObjectAttributes(&ObjectAttributes,
                               &ObjectName,
                               OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE,
                               NULL,
                               NULL);
    Status = IoCreateFileEx(ClientHandle,
                            SYNCHRONIZE | GENERIC_READ | GENERIC_WRITE,
                            &ObjectAttributes,
                            &IoStatusBlock,
                            NULL,
                            0,
                            FILE_SHARE_READ | FILE_SHARE_WRITE,
                            FILE_OPEN,
                            FILE_SYNCHRONOUS_IO_NONALERT,
                            NULL,
                            0,
                            CreateFileTypeNone,
                            NULL,
                            0,
                            &DriverContext);

    /* The list stays ours: the I/O manager only frees what a file system added to it */
    FsRtlFreeExtraCreateParameterList(EcpList);
    return Status;
}

/* A client tagged as remote is turned away by a REJECT pipe and let in by an ACCEPT pipe */
static
VOID
TestRemoteClient(VOID)
{
    NTSTATUS Status;
    HANDLE ServerHandle, ClientHandle;

    /* REJECT: the remote open fails and leaves the instance free for a local client */
    ServerHandle = INVALID_HANDLE_VALUE;
    Status = NpCreatePipe(&ServerHandle,
                          DEVICE_NAMED_PIPE L"\\KmtestNpfsRejectRemote",
                          BYTE_STREAM, QUEUE, BYTE_STREAM | FILE_PIPE_REJECT_REMOTE_CLIENTS, DUPLEX,
                          1,
                          4096,
                          4096);
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status))
    {
        ClientHandle = INVALID_HANDLE_VALUE;
        Status = NpOpenPipeAsRemoteClient(&ClientHandle, DEVICE_NAMED_PIPE L"\\KmtestNpfsRejectRemote");
        ok_eq_hex(Status, STATUS_ACCESS_DENIED);
        if (NT_SUCCESS(Status))
            ObCloseHandle(ClientHandle, KernelMode);

        ClientHandle = INVALID_HANDLE_VALUE;
        Status = NpOpenPipe(&ClientHandle,
                            DEVICE_NAMED_PIPE L"\\KmtestNpfsRejectRemote",
                            FILE_PIPE_FULL_DUPLEX);
        ok_eq_hex(Status, STATUS_SUCCESS);
        if (NT_SUCCESS(Status))
            ObCloseHandle(ClientHandle, KernelMode);

        ObCloseHandle(ServerHandle, KernelMode);
    }

    /* ACCEPT, the default: the same remote open connects */
    ServerHandle = INVALID_HANDLE_VALUE;
    Status = NpCreatePipe(&ServerHandle,
                          DEVICE_NAMED_PIPE L"\\KmtestNpfsAcceptRemote",
                          BYTE_STREAM, QUEUE, BYTE_STREAM, DUPLEX,
                          1,
                          4096,
                          4096);
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status))
    {
        ClientHandle = INVALID_HANDLE_VALUE;
        Status = NpOpenPipeAsRemoteClient(&ClientHandle, DEVICE_NAMED_PIPE L"\\KmtestNpfsAcceptRemote");
        ok_eq_hex(Status, STATUS_SUCCESS);
        if (NT_SUCCESS(Status))
            ObCloseHandle(ClientHandle, KernelMode);

        ObCloseHandle(ServerHandle, KernelMode);
    }
}

static KSTART_ROUTINE RunTest;
static
VOID
NTAPI
RunTest(
    IN PVOID Context)
{
    UNREFERENCED_PARAMETER(Context);
    TestCreateNamedPipe();
    TestCreate();
    TestRemoteClient();
}

START_TEST(NpfsCreate)
{
    PKTHREAD Thread;

    Thread = KmtStartThread(RunTest, NULL);
    KmtFinishThread(Thread, NULL);
}
