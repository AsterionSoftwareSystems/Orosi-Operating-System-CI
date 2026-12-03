/*
 * PROJECT:     ReactOS Kernel
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Live EnableVirtualization policy global for UAC virtualization
 * COPYRIGHT:   Copyright 2026 Leeway Open Software <281492504+LeewayOpenSoftware@users.noreply.github.com>
 */

#include <ntoskrnl.h>
#define NDEBUG
#include <debug.h>

/* Win11 (26100, measured) stops registry and file virtualization the moment
 * EnableVirtualization goes 0 - no reboot, no re-logon - so the redirection
 * seams cannot work from a boot-time snapshot. The configuration manager owns
 * the answer: the CM seam and luafv read it through
 * CmpIsVirtualizationPolicyEnabled, the value is read once lazily (whatever
 * the boot order, the first consumer query runs with the hives mounted) and
 * re-read whenever a value named EnableVirtualization is written or deleted.
 * The name is rare enough that matching on it alone, then re-reading the one
 * canonical value, is the cheapest correct filter; concurrent readers of the
 * BOOLEAN can lag a flip by one operation, which the policy tolerates. */
static BOOLEAN CmpVirtualizationPolicyEnabled = TRUE;
static BOOLEAN CmpVirtualizationPolicyRead;

static
VOID
CmpReadVirtualizationPolicy(VOID)
{
    static const UNICODE_STRING PoliciesSystemPath =
        RTL_CONSTANT_STRING(L"\\REGISTRY\\MACHINE\\SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Policies\\System");
    static const UNICODE_STRING ValueName = RTL_CONSTANT_STRING(L"EnableVirtualization");
    OBJECT_ATTRIBUTES ObjectAttributes;
    HANDLE KeyHandle;
    UCHAR Buffer[sizeof(KEY_VALUE_PARTIAL_INFORMATION) + sizeof(ULONG)];
    PKEY_VALUE_PARTIAL_INFORMATION Info = (PKEY_VALUE_PARTIAL_INFORMATION)Buffer;
    ULONG Length;
    NTSTATUS Status;
    /* An open or read error keeps the last answer; only a genuinely absent
     * key or value (or a malformed value) means on, as on Windows */
    BOOLEAN Enabled = CmpVirtualizationPolicyEnabled;

    InitializeObjectAttributes(&ObjectAttributes, (PUNICODE_STRING)&PoliciesSystemPath,
                               OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    Status = ZwOpenKey(&KeyHandle, KEY_QUERY_VALUE, &ObjectAttributes);
    if (Status == STATUS_OBJECT_NAME_NOT_FOUND)
    {
        Enabled = TRUE;
    }
    else if (NT_SUCCESS(Status))
    {
        Status = ZwQueryValueKey(KeyHandle, (PUNICODE_STRING)&ValueName,
                                 KeyValuePartialInformation, Buffer, sizeof(Buffer), &Length);
        if (Status == STATUS_OBJECT_NAME_NOT_FOUND)
        {
            Enabled = TRUE;
        }
        else if (NT_SUCCESS(Status))
        {
            Enabled = (Info->Type == REG_DWORD && Info->DataLength == sizeof(ULONG)) ?
                      (*(PULONG)Info->Data != 0) : TRUE;
        }
        ZwClose(KeyHandle);
    }

    /* Changes that bypass CmSetValueKey/CmDeleteValueKey (deleting the policy key,
     * RegRestoreKey/RegReplaceKey over the hive, a hive reload) leave the answer
     * stale until the next watched write; the policy is not a security boundary */
    CmpVirtualizationPolicyEnabled = Enabled;
    CmpVirtualizationPolicyRead = TRUE;
}

BOOLEAN
NTAPI
CmpIsVirtualizationPolicyEnabled(VOID)
{
    if (!CmpVirtualizationPolicyRead)
        CmpReadVirtualizationPolicy();
    return CmpVirtualizationPolicyEnabled;
}

VOID
NTAPI
CmpVirtualizationPolicyMaybeChanged(IN PCUNICODE_STRING ValueName)
{
    static const UNICODE_STRING Watched = RTL_CONSTANT_STRING(L"EnableVirtualization");

    if (ValueName != NULL &&
        ValueName->Buffer != NULL &&
        RtlEqualUnicodeString(ValueName, (PUNICODE_STRING)&Watched, TRUE))
    {
        CmpReadVirtualizationPolicy();
    }
}
