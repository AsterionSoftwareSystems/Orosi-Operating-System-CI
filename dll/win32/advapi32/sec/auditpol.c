/*
 * PROJECT:     Orosi system libraries
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Advanced audit policy: AuditQuerySystemPolicy, AuditSetSystemPolicy and the
 *              category/subcategory enumeration and lookup functions
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include <advapi32.h>
#include <lsaadt_c.h>
#include <reactos/auditsubcat.h>

WINE_DEFAULT_DEBUG_CHANNEL(advapi);

/* LSA serves this interface on the same local endpoint as DPAPI */
#define LSAADT_LOCAL_ENDPOINT L"protected_storage"

static handle_t
AuditBind(VOID)
{
    RPC_WSTR StringBinding = NULL;
    handle_t Binding = NULL;
    RPC_SECURITY_QOS Qos;

    if (RpcStringBindingComposeW(NULL, (RPC_WSTR)L"ncalrpc", NULL, (RPC_WSTR)LSAADT_LOCAL_ENDPOINT,
                                 NULL, &StringBinding) != RPC_S_OK)
    {
        return NULL;
    }
    if (RpcBindingFromStringBindingW(StringBinding, &Binding) != RPC_S_OK)
        Binding = NULL;
    RpcStringFreeW(&StringBinding);
    if (Binding == NULL)
        return NULL;

    /* LSA checks the caller's own token (SeSecurityPrivilege) */
    Qos.Version = RPC_C_SECURITY_QOS_VERSION;
    Qos.Capabilities = RPC_C_QOS_CAPABILITIES_DEFAULT;
    Qos.IdentityTracking = RPC_C_QOS_IDENTITY_STATIC;
    Qos.ImpersonationType = RPC_C_IMP_LEVEL_IMPERSONATE;
    if (RpcBindingSetAuthInfoExW(Binding, NULL, RPC_C_AUTHN_LEVEL_PKT_PRIVACY, RPC_C_AUTHN_WINNT,
                                 NULL, 0, &Qos) != RPC_S_OK)
    {
        RpcBindingFree(&Binding);
        return NULL;
    }
    return Binding;
}

static BOOLEAN
AuditFail(NTSTATUS Status)
{
    SetLastError(RtlNtStatusToDosError(Status));
    return FALSE;
}

BOOLEAN
WINAPI
AuditQuerySystemPolicy(
    const GUID *pSubCategoryGuids,
    ULONG dwPolicyCount,
    PAUDIT_POLICY_INFORMATION *ppAuditPolicy)
{
    PAUDIT_POLICY_INFORMATION Result;
    unsigned long *Auditing;
    handle_t Binding;
    NTSTATUS Status;
    ULONG i;

    if (pSubCategoryGuids == NULL || ppAuditPolicy == NULL || dwPolicyCount == 0 || dwPolicyCount > 128)
        return AuditFail(STATUS_INVALID_PARAMETER);
    *ppAuditPolicy = NULL;

    Result = LocalAlloc(LMEM_ZEROINIT, dwPolicyCount * sizeof(*Result));
    Auditing = LocalAlloc(LMEM_ZEROINIT, dwPolicyCount * sizeof(*Auditing));
    Binding = (Result && Auditing) ? AuditBind() : NULL;
    if (Binding == NULL)
    {
        LocalFree(Result);
        LocalFree(Auditing);
        return AuditFail(STATUS_INSUFFICIENT_RESOURCES);
    }

    RpcTryExcept
    {
        Status = s_LsaAdtQueryPolicy(Binding, dwPolicyCount, (GUID *)pSubCategoryGuids, Auditing);
    }
    RpcExcept(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = I_RpcMapWin32Status(RpcExceptionCode());
    }
    RpcEndExcept;
    RpcBindingFree(&Binding);

    if (!NT_SUCCESS(Status))
    {
        LocalFree(Result);
        LocalFree(Auditing);
        return AuditFail(Status);
    }

    for (i = 0; i < dwPolicyCount; i++)
    {
        LONG Index = AuditFindSubCategory(&pSubCategoryGuids[i]);

        Result[i].AuditSubCategoryGuid = pSubCategoryGuids[i];
        Result[i].AuditingInformation = Auditing[i];
        if (Index >= 0)
            AuditMakeCategoryGuid(AuditSubCategories[Index].Category, &Result[i].AuditCategoryGuid);
    }
    LocalFree(Auditing);
    *ppAuditPolicy = Result;
    return TRUE;
}

BOOLEAN
WINAPI
AuditSetSystemPolicy(
    const AUDIT_POLICY_INFORMATION *pAuditPolicy,
    ULONG dwPolicyCount)
{
    LSAADT_SUBCATEGORY_POLICY *Policy;
    handle_t Binding;
    NTSTATUS Status;
    ULONG i;

    if (pAuditPolicy == NULL || dwPolicyCount == 0 || dwPolicyCount > 128)
        return AuditFail(STATUS_INVALID_PARAMETER);

    Policy = LocalAlloc(LMEM_ZEROINIT, dwPolicyCount * sizeof(*Policy));
    if (Policy == NULL)
        return AuditFail(STATUS_INSUFFICIENT_RESOURCES);
    for (i = 0; i < dwPolicyCount; i++)
    {
        Policy[i].SubCategory = pAuditPolicy[i].AuditSubCategoryGuid;
        Policy[i].Auditing = pAuditPolicy[i].AuditingInformation;
    }

    Binding = AuditBind();
    if (Binding == NULL)
    {
        LocalFree(Policy);
        return AuditFail(STATUS_INSUFFICIENT_RESOURCES);
    }
    RpcTryExcept
    {
        Status = s_LsaAdtSetPolicy(Binding, dwPolicyCount, Policy);
    }
    RpcExcept(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = I_RpcMapWin32Status(RpcExceptionCode());
    }
    RpcEndExcept;
    RpcBindingFree(&Binding);
    LocalFree(Policy);

    return NT_SUCCESS(Status) ? TRUE : AuditFail(Status);
}

VOID
WINAPI
AuditFree(PVOID Buffer)
{
    LocalFree(Buffer);
}

BOOLEAN
WINAPI
AuditEnumerateCategories(GUID **ppAuditCategoriesArray, PULONG pdwCountReturned)
{
    GUID *Array;
    ULONG i;

    if (ppAuditCategoriesArray == NULL || pdwCountReturned == NULL)
        return AuditFail(STATUS_INVALID_PARAMETER);
    Array = LocalAlloc(LMEM_ZEROINIT, AUDIT_CATEGORY_COUNT * sizeof(GUID));
    if (Array == NULL)
        return AuditFail(STATUS_INSUFFICIENT_RESOURCES);
    for (i = 0; i < AUDIT_CATEGORY_COUNT; i++)
        AuditMakeCategoryGuid((UCHAR)i, &Array[i]);
    *ppAuditCategoriesArray = Array;
    *pdwCountReturned = AUDIT_CATEGORY_COUNT;
    return TRUE;
}

BOOLEAN
WINAPI
AuditEnumerateSubCategories(
    const GUID *pAuditCategoryGuid,
    BOOLEAN bRetrieveAllSubCategories,
    GUID **ppAuditSubCategoriesArray,
    PULONG pdwCountReturned)
{
    GUID *Array;
    LONG Category = -1;
    ULONG i, Count = 0;

    if (ppAuditSubCategoriesArray == NULL || pdwCountReturned == NULL ||
        (!bRetrieveAllSubCategories &&
         (pAuditCategoryGuid == NULL || (Category = AuditFindCategory(pAuditCategoryGuid)) < 0)))
    {
        return AuditFail(STATUS_INVALID_PARAMETER);
    }
    Array = LocalAlloc(LMEM_ZEROINIT, AUDIT_SUBCATEGORY_COUNT * sizeof(GUID));
    if (Array == NULL)
        return AuditFail(STATUS_INSUFFICIENT_RESOURCES);
    for (i = 0; i < AUDIT_SUBCATEGORY_COUNT; i++)
    {
        if (bRetrieveAllSubCategories || AuditSubCategories[i].Category == (UCHAR)Category)
            AuditMakeSubCategoryGuid(AuditSubCategories[i].GuidLow, &Array[Count++]);
    }
    *ppAuditSubCategoriesArray = Array;
    *pdwCountReturned = Count;
    return TRUE;
}

BOOLEAN
WINAPI
AuditLookupCategoryGuidFromCategoryId(POLICY_AUDIT_EVENT_TYPE AuditCategoryId, GUID *pAuditCategoryGuid)
{
    if (pAuditCategoryGuid == NULL || (ULONG)AuditCategoryId >= AUDIT_CATEGORY_COUNT)
        return AuditFail(STATUS_INVALID_PARAMETER);
    AuditMakeCategoryGuid((UCHAR)AuditCategoryId, pAuditCategoryGuid);
    return TRUE;
}

BOOLEAN
WINAPI
AuditLookupCategoryIdFromCategoryGuid(const GUID *pAuditCategoryGuid, PPOLICY_AUDIT_EVENT_TYPE pAuditCategoryId)
{
    LONG Category;

    if (pAuditCategoryGuid == NULL || pAuditCategoryId == NULL ||
        (Category = AuditFindCategory(pAuditCategoryGuid)) < 0)
    {
        return AuditFail(STATUS_INVALID_PARAMETER);
    }
    *pAuditCategoryId = (POLICY_AUDIT_EVENT_TYPE)Category;
    return TRUE;
}

static BOOLEAN
AuditCopyName(PCWSTR Name, PWSTR *ppszName)
{
    SIZE_T Bytes = (wcslen(Name) + 1) * sizeof(WCHAR);

    *ppszName = LocalAlloc(LMEM_FIXED, Bytes);
    if (*ppszName == NULL)
        return AuditFail(STATUS_INSUFFICIENT_RESOURCES);
    memcpy(*ppszName, Name, Bytes);
    return TRUE;
}

BOOLEAN
WINAPI
AuditLookupCategoryNameW(const GUID *pAuditCategoryGuid, PWSTR *ppszCategoryName)
{
    LONG Category;

    if (pAuditCategoryGuid == NULL || ppszCategoryName == NULL ||
        (Category = AuditFindCategory(pAuditCategoryGuid)) < 0)
    {
        return AuditFail(STATUS_INVALID_PARAMETER);
    }
    return AuditCopyName(AuditCategoryNames[Category], ppszCategoryName);
}

BOOLEAN
WINAPI
AuditLookupSubCategoryNameW(const GUID *pAuditSubCategoryGuid, PWSTR *ppszSubCategoryName)
{
    LONG Index;

    if (pAuditSubCategoryGuid == NULL || ppszSubCategoryName == NULL ||
        (Index = AuditFindSubCategory(pAuditSubCategoryGuid)) < 0)
    {
        return AuditFail(STATUS_INVALID_PARAMETER);
    }
    return AuditCopyName(AuditSubCategories[Index].Name, ppszSubCategoryName);
}
