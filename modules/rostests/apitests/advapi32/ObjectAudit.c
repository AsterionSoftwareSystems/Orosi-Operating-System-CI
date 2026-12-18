/*
 * PROJECT:     Orosi API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     A SACL on a named kernel object produces 4656, 4663 and 4658 in the Security log
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "precomp.h"
#include <ntsecapi.h>
#include <sddl.h>

#define AUDIT_SOURCE L"Microsoft-Windows-Security-Auditing"

static BOOL
EnablePrivilege(LPCWSTR Name)
{
    HANDLE hToken;
    TOKEN_PRIVILEGES Privileges;
    BOOL Ret;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES, &hToken))
        return FALSE;
    Privileges.PrivilegeCount = 1;
    Privileges.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    Ret = LookupPrivilegeValueW(NULL, Name, &Privileges.Privileges[0].Luid) &&
          AdjustTokenPrivileges(hToken, FALSE, &Privileges, 0, NULL, NULL) &&
          GetLastError() == ERROR_SUCCESS;
    CloseHandle(hToken);
    return Ret;
}

/* Object Access auditing on or off; returns the previous policy to restore */
static BOOL
SetObjectAccessAuditing(LSA_HANDLE hPolicy, BOOL On, PPOLICY_AUDIT_EVENTS_INFO *Previous)
{
    PPOLICY_AUDIT_EVENTS_INFO Info = NULL;
    POLICY_AUDIT_EVENTS_INFO New;
    DWORD Options[16] = { 0 };
    ULONG i, Count;
    NTSTATUS Status;

    Status = LsaQueryInformationPolicy(hPolicy, PolicyAuditEventsInformation, (PVOID *)&Info);
    if (!NT_SUCCESS(Status) || Info == NULL)
        return FALSE;
    Count = min(Info->MaximumAuditEventCount, _countof(Options));
    for (i = 0; i < Count; i++)
        Options[i] = Info->EventAuditingOptions[i];
    Options[AuditCategoryObjectAccess] = On ? (POLICY_AUDIT_EVENT_SUCCESS | POLICY_AUDIT_EVENT_FAILURE)
                                            : POLICY_AUDIT_EVENT_NONE;
    New.AuditingMode = TRUE;
    New.EventAuditingOptions = Options;
    New.MaximumAuditEventCount = max(Count, AuditCategoryObjectAccess + 1);
    Status = LsaSetInformationPolicy(hPolicy, PolicyAuditEventsInformation, &New);
    if (Previous != NULL)
        *Previous = Info;
    else
        LsaFreeMemory(Info);
    return NT_SUCCESS(Status);
}

/* Create a named event whose SACL audits every successful access by Everyone, open it, close it */
static BOOL
TouchAuditedEvent(LPCWSTR Name)
{
    SECURITY_ATTRIBUTES Sa = { sizeof(Sa), NULL, FALSE };
    HANDLE hCreated, hOpened;

    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:(A;;GA;;;WD)S:(AU;SA;GA;;;WD)",
                                                              SDDL_REVISION_1, &Sa.lpSecurityDescriptor, NULL))
        return FALSE;
    hCreated = CreateEventW(&Sa, TRUE, FALSE, Name);
    LocalFree(Sa.lpSecurityDescriptor);
    if (hCreated == NULL)
        return FALSE;

    hOpened = OpenEventW(EVENT_MODIFY_STATE | SYNCHRONIZE, FALSE, Name);
    if (hOpened != NULL)
        CloseHandle(hOpened);
    CloseHandle(hCreated);
    return hOpened != NULL;
}

/* Which of 4656/4663/4658 the Security log holds for this process and object, newest first */
static ULONG
FindAudits(LPCWSTR ObjectName, DWORD ProcessId)
{
    WCHAR Pid[24];
    HANDLE hLog;
    DWORD Read, Needed, Seen = 0;
    BYTE *Buffer = HeapAlloc(GetProcessHeap(), 0, 0x10000);
    ULONG Found = 0;
    BOOL Handle4658ForUs = FALSE;

    StringCchPrintfW(Pid, _countof(Pid), L"0x%lX", ProcessId);
    hLog = OpenEventLogW(NULL, L"Security");
    if (hLog == NULL || Buffer == NULL)
        goto done;

    while (Seen < 2000 &&
           ReadEventLogW(hLog, EVENTLOG_SEQUENTIAL_READ | EVENTLOG_BACKWARDS_READ, 0, Buffer, 0x10000, &Read, &Needed))
    {
        EVENTLOGRECORD *Record = (EVENTLOGRECORD *)Buffer;

        while ((BYTE *)Record < Buffer + Read)
        {
            LPCWSTR Source = (LPCWSTR)(Record + 1);
            LPCWSTR String = (LPCWSTR)((BYTE *)Record + Record->StringOffset);
            BOOL Name = FALSE, OurPid = FALSE;
            WORD i;

            for (i = 0; i < Record->NumStrings; i++, String += wcslen(String) + 1)
            {
                if (wcsstr(String, ObjectName))
                    Name = TRUE;
                if (!_wcsicmp(String, Pid))
                    OurPid = TRUE;
            }
            if (!_wcsicmp(Source, AUDIT_SOURCE) && OurPid)
            {
                if ((Record->EventID & 0xFFFF) == 4656 && Name) Found |= 1;
                if ((Record->EventID & 0xFFFF) == 4663 && Name) Found |= 2;
                if ((Record->EventID & 0xFFFF) == 4658) Handle4658ForUs = TRUE;
            }
            Seen++;
            Record = (EVENTLOGRECORD *)((BYTE *)Record + Record->Length);
        }
    }
    if (Handle4658ForUs)
        Found |= 4;

done:
    if (hLog != NULL)
        CloseEventLog(hLog);
    if (Buffer != NULL)
        HeapFree(GetProcessHeap(), 0, Buffer);
    return Found;
}

START_TEST(ObjectAudit)
{
    LSA_OBJECT_ATTRIBUTES Attributes = { sizeof(Attributes) };
    LSA_HANDLE hPolicy;
    PPOLICY_AUDIT_EVENTS_INFO Previous = NULL;
    WCHAR Audited[64], Unaudited[64];
    ULONG Found;

    if (!EnablePrivilege(L"SeSecurityPrivilege"))
    {
        skip("SeSecurityPrivilege is not held\n");
        return;
    }
    if (!NT_SUCCESS(LsaOpenPolicy(NULL, &Attributes, POLICY_VIEW_AUDIT_INFORMATION | POLICY_SET_AUDIT_REQUIREMENTS,
                                  &hPolicy)))
    {
        skip("LsaOpenPolicy failed\n");
        return;
    }

    StringCchPrintfW(Audited, _countof(Audited), L"KevAuditOn%lu", GetTickCount());
    StringCchPrintfW(Unaudited, _countof(Unaudited), L"KevAuditOff%lu", GetTickCount());

    /* Policy on: the open is audited (4656, 4663) and so is the close (4658) */
    ok(SetObjectAccessAuditing(hPolicy, TRUE, &Previous), "Enabling Object Access auditing failed\n");
    ok(TouchAuditedEvent(Audited), "Creating or opening the audited event failed: %lu\n", GetLastError());
    Sleep(3000);
    Found = FindAudits(Audited, GetCurrentProcessId());
    ok(Found & 1, "No 4656 (handle requested) for %S\n", Audited);
    ok(Found & 2, "No 4663 (object accessed) for %S\n", Audited);
    ok(Found & 4, "No 4658 (handle closed) from this process\n");

    /* Policy off: the same SACL produces nothing */
    ok(SetObjectAccessAuditing(hPolicy, FALSE, NULL), "Disabling Object Access auditing failed\n");
    ok(TouchAuditedEvent(Unaudited), "Creating or opening the second event failed: %lu\n", GetLastError());
    Sleep(3000);
    Found = FindAudits(Unaudited, GetCurrentProcessId());
    ok(!(Found & 3), "Object Access auditing is off, yet %S was audited (%lu)\n", Unaudited, Found);

    if (Previous != NULL)
    {
        LsaSetInformationPolicy(hPolicy, PolicyAuditEventsInformation, Previous);
        LsaFreeMemory(Previous);
    }
    LsaClose(hPolicy);
}

/* Two runs with a reboot between: the advanced policy set in run 1 must reach the kernel at boot */
#define BOOT_MARKER L"C:\\ObjectAuditBoot.txt"

START_TEST(ObjectAuditBoot)
{
    static const GUID KernelObjectGuid = { 0x0CCE921F, 0x69AE, 0x11D9, { 0xBE, 0xD3, 0x50, 0x50, 0x54, 0x50, 0x30, 0x30 } };
    static const GUID ObjectAccessGuid = { 0x6997984A, 0x797A, 0x11D9, { 0xBE, 0xD3, 0x50, 0x50, 0x54, 0x50, 0x30, 0x30 } };
    AUDIT_POLICY_INFORMATION Set;
    PAUDIT_POLICY_INFORMATION Now = NULL;
    WCHAR Audited[64];
    HANDLE hMarker;
    ULONG Found;

    if (!EnablePrivilege(L"SeSecurityPrivilege"))
    {
        skip("SeSecurityPrivilege is not held\n");
        return;
    }
    Set.AuditSubCategoryGuid = KernelObjectGuid;
    Set.AuditCategoryGuid = ObjectAccessGuid;

    if (GetFileAttributesW(BOOT_MARKER) == INVALID_FILE_ATTRIBUTES)
    {
        /* Run 1: the advanced setter stores the policy with its subcategory trailer */
        Set.AuditingInformation = POLICY_AUDIT_EVENT_SUCCESS | POLICY_AUDIT_EVENT_FAILURE;
        ok(AuditSetSystemPolicy(&Set, 1), "AuditSetSystemPolicy failed: %lu\n", GetLastError());
        hMarker = CreateFileW(BOOT_MARKER, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        ok(hMarker != INVALID_HANDLE_VALUE, "Creating the marker failed: %lu\n", GetLastError());
        if (hMarker != INVALID_HANDLE_VALUE)
            CloseHandle(hMarker);
        trace("Kernel Object auditing set; reboot and run ObjectAuditBoot again\n");
        return;
    }

    /* Run 2, after a reboot: nothing is set here, the kernel audits by what LSA gave it at boot */
    ok(AuditQuerySystemPolicy(&KernelObjectGuid, 1, &Now), "AuditQuerySystemPolicy failed: %lu\n", GetLastError());
    if (Now != NULL)
    {
        ok(Now->AuditingInformation == (POLICY_AUDIT_EVENT_SUCCESS | POLICY_AUDIT_EVENT_FAILURE),
           "Kernel Object auditing after the reboot is %lu\n", Now->AuditingInformation);
        AuditFree(Now);
    }
    StringCchPrintfW(Audited, _countof(Audited), L"KevAuditBoot%lu", GetTickCount());
    ok(TouchAuditedEvent(Audited), "Creating or opening the audited event failed: %lu\n", GetLastError());
    Sleep(3000);
    Found = FindAudits(Audited, GetCurrentProcessId());
    ok(Found & 1, "No 4656 (handle requested) for %S after the reboot\n", Audited);
    ok(Found & 2, "No 4663 (object accessed) for %S after the reboot\n", Audited);

    Set.AuditingInformation = POLICY_AUDIT_EVENT_NONE;
    ok(AuditSetSystemPolicy(&Set, 1), "Clearing Kernel Object auditing failed: %lu\n", GetLastError());
    DeleteFileW(BOOT_MARKER);
}
