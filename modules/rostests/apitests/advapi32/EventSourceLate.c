/*
 * PROJECT:     Orosi API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     An event source registered after the event log service started writes to its own log
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "precomp.h"

#define LATE_SOURCE L"OrosiLateSourceTest"
#define LATE_EVENT  0x2A11

static const WCHAR LateSourceKey[] = L"SYSTEM\\CurrentControlSet\\Services\\EventLog\\System\\" LATE_SOURCE;

/* Whether one of the newest records of a log has this source and event ID */
static BOOL
NewestHasEvent(LPCWSTR Log)
{
    static BYTE Buffer[0x10000];
    HANDLE hLog;
    DWORD Read, Needed, Seen = 0;
    BOOL Found = FALSE;

    hLog = OpenEventLogW(NULL, Log);
    if (hLog == NULL)
        return FALSE;
    while (!Found && Seen < 64 &&
           ReadEventLogW(hLog, EVENTLOG_SEQUENTIAL_READ | EVENTLOG_BACKWARDS_READ, 0,
                         Buffer, sizeof(Buffer), &Read, &Needed))
    {
        DWORD Offset = 0;

        while (!Found && Offset + sizeof(EVENTLOGRECORD) <= Read)
        {
            PEVENTLOGRECORD Record = (PEVENTLOGRECORD)(Buffer + Offset);

            if (Record->Length == 0)
                break;
            Found = (Record->EventID & 0xFFFF) == LATE_EVENT &&
                    !_wcsicmp((LPCWSTR)(Record + 1), LATE_SOURCE);
            Offset += Record->Length;
            Seen++;
        }
    }
    CloseEventLog(hLog);
    return Found;
}

START_TEST(EventSourceLate)
{
    LPCWSTR Strings[1] = { L"late source probe" };
    HKEY hKey;
    HANDLE hSource;
    LONG Error;

    Error = RegCreateKeyExW(HKEY_LOCAL_MACHINE, LateSourceKey, 0, NULL, 0, KEY_WRITE, NULL, &hKey, NULL);
    if (Error == ERROR_ACCESS_DENIED)
    {
        skip("Registering an event source needs an administrator\n");
        return;
    }
    ok(Error == ERROR_SUCCESS, "RegCreateKeyExW: %ld\n", Error);
    if (Error != ERROR_SUCCESS)
        return;
    RegCloseKey(hKey);

    hSource = RegisterEventSourceW(NULL, LATE_SOURCE);
    ok(hSource != NULL, "RegisterEventSourceW: %lu\n", GetLastError());
    if (hSource != NULL)
    {
        ok(ReportEventW(hSource, EVENTLOG_WARNING_TYPE, 0, LATE_EVENT, NULL, 1, 0, Strings, NULL),
           "ReportEventW: %lu\n", GetLastError());
        DeregisterEventSource(hSource);

        /* Windows resolves the source from the registry: the event is in System, not in Application */
        ok(NewestHasEvent(L"System"), "the event is not among the newest System records\n");
        ok(!NewestHasEvent(L"Application"), "the event went to Application\n");
    }

    RegDeleteKeyW(HKEY_LOCAL_MACHINE, LateSourceKey);
}
