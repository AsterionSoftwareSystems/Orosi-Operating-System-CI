/*
 * PROJECT:     Orosi Local Security Authority (LSA) Server
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Advanced (per subcategory) audit policy behind AuditQuerySystemPolicy/AuditSetSystemPolicy
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "lsasrv.h"
#include <reactos/auditsubcat.h>

/*
 * PolAdtEv keeps the legacy category record first, so readers of the 9 categories
 * are unchanged, then a versioned trailer with one success/failure byte per
 * subcategory in subcategory GUID order. Without a trailer (the policy was last set
 * through the categories) each subcategory takes its category's flags, as on Windows.
 */
#define LSAP_ADT_POLICY_MAGIC   0x32454150  /* 'PAE2' */
#define LSAP_ADT_POLICY_VERSION 2
#define LSAP_ADT_FLAGS          (POLICY_AUDIT_EVENT_SUCCESS | POLICY_AUDIT_EVENT_FAILURE)

typedef struct _LSAP_ADT_POLICY
{
    LSAP_POLICY_AUDIT_EVENTS_DATA Legacy;
    ULONG Magic;
    ULONG Version;
    ULONG SubCategoryCount;
    UCHAR SubCategory[64];
} LSAP_ADT_POLICY, *PLSAP_ADT_POLICY;

C_ASSERT(AUDIT_SUBCATEGORY_COUNT <= sizeof(((PLSAP_ADT_POLICY)0)->SubCategory));

static
NTSTATUS
LsapAdtCheckCaller(VOID)
{
    HANDLE hToken;
    LUID Luid;
    BYTE Buffer[2048];
    PTOKEN_PRIVILEGES Privileges = (PTOKEN_PRIVILEGES)Buffer;
    DWORD Size, i;
    BOOL Held = FALSE;

    if (!LookupPrivilegeValueW(NULL, SE_SECURITY_NAME, &Luid) || RpcImpersonateClient(NULL) != RPC_S_OK)
        return STATUS_ACCESS_DENIED;
    if (OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, FALSE, &hToken) ||
        OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &hToken))
    {
        if (GetTokenInformation(hToken, TokenPrivileges, Buffer, sizeof(Buffer), &Size))
        {
            for (i = 0; i < Privileges->PrivilegeCount && !Held; i++)
            {
                Held = Privileges->Privileges[i].Luid.LowPart == Luid.LowPart &&
                       Privileges->Privileges[i].Luid.HighPart == Luid.HighPart &&
                       (Privileges->Privileges[i].Attributes & SE_PRIVILEGE_ENABLED);
            }
        }
        CloseHandle(hToken);
    }
    RpcRevertToSelf();
    /* Windows: the advanced audit policy is read and written with SeSecurityPrivilege enabled */
    return Held ? STATUS_SUCCESS : STATUS_PRIVILEGE_NOT_HELD;
}

static
NTSTATUS
LsapAdtLoad(PLSA_DB_OBJECT *PolicyObject, PLSAP_ADT_POLICY Policy)
{
    ULONG Size = sizeof(*Policy);
    ULONG i;
    NTSTATUS Status;

    Status = LsapOpenDbObject(NULL, NULL, L"Policy", LsaDbPolicyObject, 0, TRUE, PolicyObject);
    if (!NT_SUCCESS(Status))
        return Status;

    RtlZeroMemory(Policy, sizeof(*Policy));
    if (!NT_SUCCESS(LsapGetObjectAttribute(*PolicyObject, L"PolAdtEv", Policy, &Size)))
        Size = 0;
    if (Size < sizeof(*Policy) || Policy->Magic != LSAP_ADT_POLICY_MAGIC ||
        Policy->Version != LSAP_ADT_POLICY_VERSION)
    {
        /* Derive the subcategories from the categories */
        for (i = 0; i < AUDIT_SUBCATEGORY_COUNT; i++)
        {
            ULONG Category = AuditSubCategories[i].Category;

            Policy->SubCategory[i] = (Category < Policy->Legacy.MaximumAuditEventCount &&
                                      Category < POLICY_AUDIT_EVENT_TYPE_COUNT)
                                     ? (UCHAR)(Policy->Legacy.AuditEvents[Category] & LSAP_ADT_FLAGS) : 0;
        }
        Policy->Magic = LSAP_ADT_POLICY_MAGIC;
        Policy->Version = LSAP_ADT_POLICY_VERSION;
        Policy->SubCategoryCount = AUDIT_SUBCATEGORY_COUNT;
    }
    return STATUS_SUCCESS;
}

long
s_LsaAdtQueryPolicy(
    handle_t HandleBinding,
    unsigned long Count,
    GUID *SubCategories,
    unsigned long *Auditing)
{
    PLSA_DB_OBJECT PolicyObject;
    LSAP_ADT_POLICY Policy;
    ULONG i;
    LONG Index;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(HandleBinding);

    Status = LsapAdtCheckCaller();
    if (!NT_SUCCESS(Status))
        return Status;
    Status = LsapAdtLoad(&PolicyObject, &Policy);
    if (!NT_SUCCESS(Status))
        return Status;

    for (i = 0; i < Count && NT_SUCCESS(Status); i++)
    {
        Index = AuditFindSubCategory(&SubCategories[i]);
        if (Index < 0)
            Status = STATUS_INVALID_PARAMETER;
        else
            Auditing[i] = Policy.SubCategory[Index] ? Policy.SubCategory[Index] : POLICY_AUDIT_EVENT_NONE;
    }
    LsapCloseDbObject(PolicyObject);
    return Status;
}

long
s_LsaAdtSetPolicy(
    handle_t HandleBinding,
    unsigned long Count,
    LSAADT_SUBCATEGORY_POLICY *Requested)
{
    PLSA_DB_OBJECT PolicyObject;
    LSAP_ADT_POLICY Policy;
    ULONG i;
    LONG Index;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(HandleBinding);

    Status = LsapAdtCheckCaller();
    if (!NT_SUCCESS(Status))
        return Status;

    /* All or nothing: an unknown subcategory or flag changes nothing */
    for (i = 0; i < Count; i++)
    {
        if (AuditFindSubCategory(&Requested[i].SubCategory) < 0 ||
            (Requested[i].Auditing & ~(LSAP_ADT_FLAGS | POLICY_AUDIT_EVENT_NONE)))
        {
            return STATUS_INVALID_PARAMETER;
        }
    }

    Status = LsapAdtLoad(&PolicyObject, &Policy);
    if (!NT_SUCCESS(Status))
        return Status;

    for (i = 0; i < Count; i++)
    {
        Index = AuditFindSubCategory(&Requested[i].SubCategory);
        /* As on Windows: NONE resets the subcategory first, and the flags given are added */
        if (Requested[i].Auditing & POLICY_AUDIT_EVENT_NONE)
            Policy.SubCategory[Index] = 0;
        Policy.SubCategory[Index] |= (UCHAR)(Requested[i].Auditing & LSAP_ADT_FLAGS);
    }

    /* The categories the kernel and the legacy API see are the union of their subcategories */
    RtlZeroMemory(Policy.Legacy.AuditEvents, sizeof(Policy.Legacy.AuditEvents));
    for (i = 0; i < AUDIT_SUBCATEGORY_COUNT; i++)
        Policy.Legacy.AuditEvents[AuditSubCategories[i].Category] |= Policy.SubCategory[i];
    Policy.Legacy.MaximumAuditEventCount = POLICY_AUDIT_EVENT_TYPE_COUNT;
    Policy.Legacy.AuditingMode = TRUE;

    Status = LsapSetObjectAttribute(PolicyObject, L"PolAdtEv", &Policy, sizeof(Policy));
    LsapCloseDbObject(PolicyObject);
    if (NT_SUCCESS(Status))
    {
        LsapRmSetAuditPolicy(Policy.Legacy.AuditingMode, Policy.Legacy.AuditEvents, POLICY_AUDIT_EVENT_TYPE_COUNT);
        LsapNotifyPolicyChange(PolicyNotifyAuditEventsInformation);
    }
    return Status;
}
