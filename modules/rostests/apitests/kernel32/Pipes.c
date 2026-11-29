/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test for pipe (CORE-17376)
 * COPYRIGHT:   Copyright 2024 Simone Mario Lombardo <me@simonelombardo.com>
 *              Copyright 2024 Julen Urizar Compains <julenuri@hotmail.com>
 */

#include "precomp.h"

static PCWSTR g_PipeName = L"\\\\.\\pipe\\rostest_pipe";

#define MINBUFFERSIZE 1
#define MAXBUFFERSIZE 255
#define TEST_MESSAGE "Test"
#define TEST_MESSAGE_SIZE (sizeof(TEST_MESSAGE) - sizeof(ANSI_NULL))

static DWORD g_dwReadBufferSize;

DWORD WINAPI PipeWriter(_In_ PVOID Param)
{
    HANDLE hPipe = (HANDLE)Param;
    DWORD cbWritten = 0;
    BOOL Success = WriteFile(hPipe, TEST_MESSAGE, TEST_MESSAGE_SIZE, &cbWritten, NULL);

    ok(Success, "WriteFile() failed, last error = 0x%lx\n", GetLastError());
    ok_int(cbWritten, TEST_MESSAGE_SIZE);

    return 0;
}

DWORD WINAPI PipeReader(_In_ PVOID Param)
{
    HANDLE hPipe = (HANDLE)Param;
    CHAR outMsg[MAXBUFFERSIZE];

    DWORD cbRead = 0;
    BOOL Success = ReadFile(hPipe, outMsg, g_dwReadBufferSize, &cbRead, NULL);

    if (g_dwReadBufferSize == MINBUFFERSIZE)
        ok(!Success, "ReadFile() succeeded unexpectedly\n");
    else
        ok(Success, "ReadFile() failed, last error = 0x%lx\n", GetLastError());

    ok(cbRead != 0, "cbRead == 0\n");

    if (g_dwReadBufferSize == MINBUFFERSIZE)
        ok_hex(GetLastError(), ERROR_MORE_DATA);

    return 0;
}

VOID StartTestCORE17376(_In_ DWORD adReadBufferSize)
{
    HANDLE hPipeReader, hPipeWriter, hThreadReader, hThreadWriter;
    trace("adReadBufferSize = %lu - START\n", adReadBufferSize);

    g_dwReadBufferSize = adReadBufferSize;

    hPipeReader = CreateNamedPipeW(
        g_PipeName,
        PIPE_ACCESS_DUPLEX,
        PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE,
        1,
        MAXBUFFERSIZE,
        MAXBUFFERSIZE,
        0,
        NULL);
    ok(hPipeReader != INVALID_HANDLE_VALUE, "CreateNamedPipeW failed\n");

    if (hPipeReader == INVALID_HANDLE_VALUE)
        return;

    hPipeWriter = CreateFileW(
        g_PipeName,
        GENERIC_READ | GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE,
        NULL,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL,
        NULL);
    ok(hPipeWriter != INVALID_HANDLE_VALUE, "CreateFileW failed\n");

    hThreadReader = CreateThread(NULL, 0, PipeReader, hPipeReader, 0, NULL);
    ok(hThreadReader != INVALID_HANDLE_VALUE, "CreateThread failed\n");

    if (hPipeWriter != INVALID_HANDLE_VALUE)
    {
        hThreadWriter = CreateThread(NULL, 0, PipeWriter, hPipeWriter, 0, NULL);
        ok(hThreadWriter != INVALID_HANDLE_VALUE, "CreateThread failed\n");

        if (hThreadWriter != INVALID_HANDLE_VALUE)
        {
            WaitForSingleObject(hThreadWriter, INFINITE);
            CloseHandle(hThreadWriter);
        }
        CloseHandle(hPipeWriter);
    }

    if (hThreadReader != INVALID_HANDLE_VALUE)
    {
        WaitForSingleObject(hThreadReader, INFINITE);
        CloseHandle(hThreadReader);
    }
    CloseHandle(hPipeReader);

    trace("adReadBufferSize = %lu - COMPLETED\n", adReadBufferSize);
}

static PCWSTR g_RejectPipeName = L"\\\\.\\pipe\\rostest_pipe_reject_remote";

/* PIPE_REJECT_REMOTE_CLIENTS is accepted and a local client still connects and talks */
static
VOID
TestRejectRemoteClients(VOID)
{
    HANDLE hServer, hClient;
    CHAR Buffer[16];
    DWORD cb, Flags, OutSize, InSize, MaxInstances;
    BOOL Success;

    hServer = CreateNamedPipeW(g_RejectPipeName,
                               PIPE_ACCESS_DUPLEX,
                               PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
                               1,
                               MAXBUFFERSIZE,
                               MAXBUFFERSIZE,
                               0,
                               NULL);
    ok(hServer != INVALID_HANDLE_VALUE, "CreateNamedPipeW(PIPE_REJECT_REMOTE_CLIENTS) failed, last error = %lu\n", GetLastError());
    if (hServer == INVALID_HANDLE_VALUE)
        return;

    /* The policy does not leak into the reported pipe flags */
    Flags = OutSize = InSize = MaxInstances = 0xdeadbeef;
    Success = GetNamedPipeInfo(hServer, &Flags, &OutSize, &InSize, &MaxInstances);
    ok(Success, "GetNamedPipeInfo failed, last error = %lu\n", GetLastError());
    ok_hex(Flags, PIPE_SERVER_END | PIPE_TYPE_BYTE);
    ok_int(MaxInstances, 1);

    hClient = CreateFileW(g_RejectPipeName,
                          GENERIC_READ | GENERIC_WRITE,
                          0,
                          NULL,
                          OPEN_EXISTING,
                          FILE_ATTRIBUTE_NORMAL,
                          NULL);
    ok(hClient != INVALID_HANDLE_VALUE, "local client CreateFileW failed, last error = %lu\n", GetLastError());
    if (hClient != INVALID_HANDLE_VALUE)
    {
        cb = 0;
        Success = WriteFile(hClient, TEST_MESSAGE, TEST_MESSAGE_SIZE, &cb, NULL);
        ok(Success, "client WriteFile failed, last error = %lu\n", GetLastError());
        ok_int(cb, TEST_MESSAGE_SIZE);

        cb = 0;
        ZeroMemory(Buffer, sizeof(Buffer));
        Success = ReadFile(hServer, Buffer, sizeof(Buffer), &cb, NULL);
        ok(Success, "server ReadFile failed, last error = %lu\n", GetLastError());
        ok_int(cb, TEST_MESSAGE_SIZE);
        ok(memcmp(Buffer, TEST_MESSAGE, TEST_MESSAGE_SIZE) == 0, "server read '%.*s'\n", (int)cb, Buffer);

        CloseHandle(hClient);
    }
    CloseHandle(hServer);
}

/* Unknown mode bits and the byte-type/message-readmode mix are refused with ERROR_INVALID_PARAMETER */
static
VOID
TestPipeModeValidation(VOID)
{
    static const DWORD BadModes[] =
    {
        0x00000010,
        0x80000000,
        PIPE_TYPE_MESSAGE | 0x00000020,
        PIPE_TYPE_BYTE | PIPE_READMODE_MESSAGE,
    };
    HANDLE hServer;
    ULONG i;

    for (i = 0; i < ARRAYSIZE(BadModes); i++)
    {
        SetLastError(0xdeadbeef);
        hServer = CreateNamedPipeW(g_RejectPipeName,
                                   PIPE_ACCESS_DUPLEX,
                                   BadModes[i],
                                   1,
                                   MAXBUFFERSIZE,
                                   MAXBUFFERSIZE,
                                   0,
                                   NULL);
        ok(hServer == INVALID_HANDLE_VALUE, "mode 0x%08lx: CreateNamedPipeW succeeded\n", BadModes[i]);
        ok(GetLastError() == ERROR_INVALID_PARAMETER, "mode 0x%08lx: last error %lu\n", BadModes[i], GetLastError());
        if (hServer != INVALID_HANDLE_VALUE)
            CloseHandle(hServer);
    }
}

START_TEST(Pipes)
{
    StartTestCORE17376(MINBUFFERSIZE);
    StartTestCORE17376(MAXBUFFERSIZE);
    TestRejectRemoteClients();
    TestPipeModeValidation();
}
