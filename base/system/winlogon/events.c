/*
 * PROJECT:     Orosi Logon Application
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Logon and logoff events: Microsoft-Windows-User Profile Service/Operational (1, 2) and the
 *              System log events 7001 and 7002 from Microsoft-Windows-Winlogon
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "winlogon.h"
#include <evntprov.h>

/* {89B1E9F0-5AFF-44A6-9B44-0A07A4C4BD19} Microsoft-Windows-User Profile Service; Operational is channel 16 */
static const GUID ups_provider = {0x89b1e9f0, 0x5aff, 0x44a6, {0x9b, 0x44, 0x0a, 0x07, 0xa4, 0xc4, 0xbd, 0x19}};
static REGHANDLE ups_handle;

#define EVENT_WINLOGON_LOGON  0x40001B59
#define EVENT_WINLOGON_LOGOFF 0x40001B5A

static VOID
UpsEvent(USHORT Id, DWORD SessionId)
{
    EVENT_DESCRIPTOR desc;
    EVENT_DATA_DESCRIPTOR data;
    WCHAR text[16];

    if (!ups_handle && EventRegister(&ups_provider, NULL, NULL, &ups_handle) != ERROR_SUCCESS)
        ups_handle = 0;
    if (!ups_handle)
        return;

    StringCchPrintfW(text, ARRAYSIZE(text), L"%lu", SessionId);
    EventDataDescCreate(&data, text, (ULONG)((wcslen(text) + 1) * sizeof(WCHAR)));
    EventDescCreate(&desc, Id, 0, 16, 4, 0, 0, 0x8000000000000000ULL);
    EventWriteTransfer(ups_handle, &desc, NULL, NULL, 1, &data);
}

static VOID
SystemEvent(DWORD EventId, DWORD SessionId)
{
    WCHAR text[16];
    LPCWSTR strings[1];
    HANDLE log = RegisterEventSourceW(NULL, L"Microsoft-Windows-Winlogon");

    if (!log)
        return;
    StringCchPrintfW(text, ARRAYSIZE(text), L"%lu", SessionId);
    strings[0] = text;
    ReportEventW(log, EVENTLOG_INFORMATION_TYPE, 0, EventId, NULL, 1, 0, strings, NULL);
    DeregisterEventSource(log);
}

VOID
WlEventLogonReceived(DWORD SessionId)
{
    UpsEvent(1, SessionId);
    SystemEvent(EVENT_WINLOGON_LOGON, SessionId);
}

VOID
WlEventLogonFinished(DWORD SessionId)
{
    UpsEvent(2, SessionId);
}

VOID
WlEventLogoff(DWORD SessionId)
{
    SystemEvent(EVENT_WINLOGON_LOGOFF, SessionId);
}
