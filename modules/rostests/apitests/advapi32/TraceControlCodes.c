/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     NtTraceControl function codes: the LiberNT-internal codes sit in a
 *              private range, so the Windows numbers they used to share do nothing
 * COPYRIGHT:   Copyright 2026 LeewayOpenSoftware
 *
 * Windows numbers NtTraceControl codes 17-19 as its reply and notification
 * data-block codes. A real-time session is started and each of those numbers is
 * sent with the input the real-time receive code takes: none of them may deliver
 * a buffer or wait for one. On Orosi the private receive code must still work.
 */

#include "precomp.h"

#include <wmistr.h>
#include <evntrace.h>
#include <ndk/exfuncs.h>
#include <ntwmi.h>

#define SESSION_NAME L"LiberNT TraceControlCodes test"

START_TEST(TraceControlCodes)
{
    PEVENT_TRACE_PROPERTIES Properties;
    ETW_REALTIME_RECEIVE Request;
    TRACEHANDLE Session = 0;
    PUCHAR Buffer;
    ULONG Size, Status, Returned, Code;
    NTSTATUS NtStatus;
    const ULONG BufferSize = 64 * 1024;

    Size = sizeof(*Properties) + MAX_PATH * sizeof(WCHAR);
    Properties = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Size);
    Buffer = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, BufferSize);
    if (!Properties || !Buffer)
    {
        skip("out of memory\n");
        goto cleanup;
    }

    /* the private codes are out of the Windows range and keep their order */
    ok(EtwEnableGuidCode > 0xFFFF && EtwQueryEnableCode > 0xFFFF && EtwRealtimeReceiveCode > 0xFFFF,
       "a LiberNT-internal code is in the Windows range: %lu %lu %lu\n",
       (ULONG)EtwEnableGuidCode, (ULONG)EtwQueryEnableCode, (ULONG)EtwRealtimeReceiveCode);

    Properties->Wnode.BufferSize = Size;
    Properties->Wnode.Flags = WNODE_FLAG_TRACED_GUID;
    Properties->Wnode.ClientContext = 1;
    Properties->BufferSize = 4;
    Properties->MinimumBuffers = 2;
    Properties->MaximumBuffers = 4;
    Properties->LogFileMode = EVENT_TRACE_REAL_TIME_MODE;
    Properties->LoggerNameOffset = sizeof(*Properties);
    ControlTraceW(0, SESSION_NAME, Properties, EVENT_TRACE_CONTROL_STOP);

    ZeroMemory(Properties, Size);
    Properties->Wnode.BufferSize = Size;
    Properties->Wnode.Flags = WNODE_FLAG_TRACED_GUID;
    Properties->Wnode.ClientContext = 1;
    Properties->BufferSize = 4;
    Properties->MinimumBuffers = 2;
    Properties->MaximumBuffers = 4;
    Properties->LogFileMode = EVENT_TRACE_REAL_TIME_MODE;
    Properties->LoggerNameOffset = sizeof(*Properties);
    Status = StartTraceW(&Session, SESSION_NAME, Properties);
    if (Status == ERROR_ACCESS_DENIED)
    {
        skip("Starting a trace session needs administrator rights\n");
        goto cleanup;
    }
    ok_long(Status, ERROR_SUCCESS);
    if (Status != ERROR_SUCCESS)
        goto cleanup;

    Request.LoggerId = (USHORT)Properties->Wnode.HistoricalContext;
    Request.Timeout = 0;

    /* the numbers the internal codes used to have deliver nothing and never wait */
    for (Code = 17; Code <= 19; Code++)
    {
        Returned = 0xDEADBEEF;
        Buffer[0] = 0xA5;
        NtStatus = NtTraceControl(Code, &Request, sizeof(Request), Buffer, BufferSize, &Returned);
        ok(NtStatus != STATUS_SUCCESS && NtStatus != STATUS_TIMEOUT,
           "code %lu on a real-time session returned 0x%08lx\n", Code, NtStatus);
        ok(Buffer[0] == 0xA5, "code %lu wrote a buffer\n", Code);
    }

    /* Orosi: the private receive code is the one that works (no event yet: a timeout).
       Windows has no such code and fails it. */
    Returned = 0xDEADBEEF;
    NtStatus = NtTraceControl(EtwRealtimeReceiveCode, &Request, sizeof(Request), Buffer, BufferSize, &Returned);
    ok(NtStatus == STATUS_TIMEOUT || NtStatus == STATUS_SUCCESS || broken(!NT_SUCCESS(NtStatus)),
       "EtwRealtimeReceiveCode returned 0x%08lx\n", NtStatus);
    if (NtStatus == STATUS_TIMEOUT)
        ok_long(Returned, 0);

    ZeroMemory(Properties, Size);
    Properties->Wnode.BufferSize = Size;
    Properties->LoggerNameOffset = sizeof(*Properties);
    ok_long(ControlTraceW(Session, NULL, Properties, EVENT_TRACE_CONTROL_STOP), ERROR_SUCCESS);

cleanup:
    if (Buffer)
        HeapFree(GetProcessHeap(), 0, Buffer);
    if (Properties)
        HeapFree(GetProcessHeap(), 0, Properties);
}
