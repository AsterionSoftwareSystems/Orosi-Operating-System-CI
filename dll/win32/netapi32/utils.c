/*
 * COPYRIGHT:       See COPYING in the top level directory
 * PROJECT:         NetAPI DLL
 * FILE:            reactos/dll/win32/netapi32/utils.c
 * PURPOSE:         Helper functions
 *
 * PROGRAMMERS:     Eric Kohl
 */

/* INCLUDES ******************************************************************/

#include "netapi32.h"

WINE_DEFAULT_DEBUG_CHANNEL(netapi32);

/* GLOBALS *******************************************************************/

static SID_IDENTIFIER_AUTHORITY NtAuthority = {SECURITY_NT_AUTHORITY};

/* FUNCTIONS *****************************************************************/

NTSTATUS
GetAccountDomainSid(IN PUNICODE_STRING ServerName,
                    OUT PSID *AccountDomainSid)
{
    PPOLICY_ACCOUNT_DOMAIN_INFO AccountDomainInfo = NULL;
    LSA_OBJECT_ATTRIBUTES ObjectAttributes;
    LSA_HANDLE PolicyHandle = NULL;
    ULONG Length = 0;
    NTSTATUS Status;

    memset(&ObjectAttributes, 0, sizeof(LSA_OBJECT_ATTRIBUTES));

    Status = LsaOpenPolicy(ServerName,
                           &ObjectAttributes,
                           POLICY_VIEW_LOCAL_INFORMATION,
                           &PolicyHandle);
    if (!NT_SUCCESS(Status))
    {
        ERR("LsaOpenPolicy failed (Status %08lx)\n", Status);
        return Status;
    }

    Status = LsaQueryInformationPolicy(PolicyHandle,
                                       PolicyAccountDomainInformation,
                                       (PVOID *)&AccountDomainInfo);
    if (!NT_SUCCESS(Status))
    {
        ERR("LsaQueryInformationPolicy failed (Status %08lx)\n", Status);
        goto done;
    }

    Length = RtlLengthSid(AccountDomainInfo->DomainSid);

    *AccountDomainSid = RtlAllocateHeap(RtlGetProcessHeap(), 0, Length);
    if (*AccountDomainSid == NULL)
    {
        ERR("Failed to allocate SID\n");
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto done;
    }

    memcpy(*AccountDomainSid, AccountDomainInfo->DomainSid, Length);

done:
    if (AccountDomainInfo != NULL)
        LsaFreeMemory(AccountDomainInfo);

    LsaClose(PolicyHandle);

    return Status;
}


/* Whether a name is the one of the server's account domain */
BOOL
IsAccountDomainName(IN PUNICODE_STRING ServerName,
                    IN PCUNICODE_STRING DomainName)
{
    PPOLICY_ACCOUNT_DOMAIN_INFO AccountDomainInfo = NULL;
    LSA_OBJECT_ATTRIBUTES ObjectAttributes;
    LSA_HANDLE PolicyHandle = NULL;
    BOOL Match = FALSE;

    memset(&ObjectAttributes, 0, sizeof(LSA_OBJECT_ATTRIBUTES));

    if (!NT_SUCCESS(LsaOpenPolicy(ServerName, &ObjectAttributes, POLICY_VIEW_LOCAL_INFORMATION, &PolicyHandle)))
        return FALSE;

    if (NT_SUCCESS(LsaQueryInformationPolicy(PolicyHandle,
                                             PolicyAccountDomainInformation,
                                             (PVOID *)&AccountDomainInfo)))
    {
        Match = RtlEqualUnicodeString((PCUNICODE_STRING)&AccountDomainInfo->DomainName, DomainName, TRUE);
        LsaFreeMemory(AccountDomainInfo);
    }

    LsaClose(PolicyHandle);
    return Match;
}


NTSTATUS
GetBuiltinDomainSid(OUT PSID *BuiltinDomainSid)
{
    PSID Sid = NULL;
    PULONG Ptr;
    NTSTATUS Status = STATUS_SUCCESS;

    *BuiltinDomainSid = NULL;

    Sid = RtlAllocateHeap(RtlGetProcessHeap(),
                          0,
                          RtlLengthRequiredSid(1));
    if (Sid == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    Status = RtlInitializeSid(Sid,
                              &NtAuthority,
                              1);
    if (!NT_SUCCESS(Status))
        goto done;

    Ptr = RtlSubAuthoritySid(Sid, 0);
    *Ptr = SECURITY_BUILTIN_DOMAIN_RID;

    *BuiltinDomainSid = Sid;

done:
    if (!NT_SUCCESS(Status))
    {
        if (Sid != NULL)
            RtlFreeHeap(RtlGetProcessHeap(), 0, Sid);
    }

    return Status;
}


NTSTATUS
OpenAccountDomain(IN SAM_HANDLE ServerHandle,
                  IN PUNICODE_STRING ServerName,
                  IN ULONG DesiredAccess,
                  OUT PSAM_HANDLE DomainHandle)
{
    PSID DomainSid = NULL;
    NTSTATUS Status;

    Status = GetAccountDomainSid(ServerName,
                                 &DomainSid);
    if (!NT_SUCCESS(Status))
    {
        ERR("GetAccountDomainSid failed (Status %08lx)\n", Status);
        return Status;
    }

    Status = SamOpenDomain(ServerHandle,
                           DesiredAccess,
                           DomainSid,
                           DomainHandle);

    RtlFreeHeap(RtlGetProcessHeap(), 0, DomainSid);

    if (!NT_SUCCESS(Status))
    {
        ERR("SamOpenDomain failed (Status %08lx)\n", Status);
    }

    return Status;
}


NTSTATUS
OpenBuiltinDomain(IN SAM_HANDLE ServerHandle,
                  IN ULONG DesiredAccess,
                  OUT PSAM_HANDLE DomainHandle)
{
    PSID DomainSid = NULL;
    NTSTATUS Status;

    Status = GetBuiltinDomainSid(&DomainSid);
    if (!NT_SUCCESS(Status))
    {
        ERR("GetBuiltinDomainSid failed (Status %08lx)\n", Status);
        return Status;
    }

    Status = SamOpenDomain(ServerHandle,
                           DesiredAccess,
                           DomainSid,
                           DomainHandle);

    RtlFreeHeap(RtlGetProcessHeap(), 0, DomainSid);

    if (!NT_SUCCESS(Status))
    {
        ERR("SamOpenDomain failed (Status %08lx)\n", Status);
    }

    return Status;
}


NET_API_STATUS
BuildSidFromSidAndRid(IN PSID SrcSid,
                      IN ULONG RelativeId,
                      OUT PSID *DestSid)
{
    UCHAR RidCount;
    PSID DstSid;
    ULONG i;
    ULONG DstSidSize;
    PULONG p, q;
    NET_API_STATUS ApiStatus = NERR_Success;

    RidCount = *RtlSubAuthorityCountSid(SrcSid);
    if (RidCount >= 8)
        return ERROR_INVALID_PARAMETER;

    DstSidSize = RtlLengthRequiredSid(RidCount + 1);

    ApiStatus = NetApiBufferAllocate(DstSidSize,
                                     &DstSid);
    if (ApiStatus != NERR_Success)
        return ApiStatus;

    RtlInitializeSid(DstSid,
                     RtlIdentifierAuthoritySid(SrcSid),
                     RidCount + 1);

    for (i = 0; i < (ULONG)RidCount; i++)
    {
        p = RtlSubAuthoritySid(SrcSid, i);
        q = RtlSubAuthoritySid(DstSid, i);
        *q = *p;
    }

    q = RtlSubAuthoritySid(DstSid, (ULONG)RidCount);
    *q = RelativeId;

    *DestSid = DstSid;

    return NERR_Success;
}


VOID
CopySidFromSidAndRid(
    _Out_ PSID DstSid,
    _In_ PSID SrcSid,
    _In_ ULONG RelativeId)
{
    UCHAR RidCount;
    ULONG i;
    PULONG p, q;

    RidCount = *RtlSubAuthorityCountSid(SrcSid);
    if (RidCount >= 8)
        return;

    RtlInitializeSid(DstSid,
                     RtlIdentifierAuthoritySid(SrcSid),
                     RidCount + 1);

    for (i = 0; i < (ULONG)RidCount; i++)
    {
        p = RtlSubAuthoritySid(SrcSid, i);
        q = RtlSubAuthoritySid(DstSid, i);
        *q = *p;
    }

    q = RtlSubAuthoritySid(DstSid, (ULONG)RidCount);
    *q = RelativeId;
}


/* Enumeration helpers shared by the Net*Enum functions ------------------------ */

/* Resume handles are small integers that name a live enumeration context of this
 * process. A raw pointer would let a caller hand back any address. */
typedef struct _NETP_ENUM_HANDLE
{
    LIST_ENTRY ListLink;
    ULONG Handle;
    PVOID Context;
} NETP_ENUM_HANDLE, *PNETP_ENUM_HANDLE;

LIST_ENTRY g_NetpEnumHandleListHead;
CRITICAL_SECTION g_EnumContextListLock;
static LONG g_NetpEnumHandleNext = 0;

NET_API_STATUS
NetpRegisterEnumContext(
    _In_ PVOID Context,
    _Out_ PULONG Handle)
{
    PNETP_ENUM_HANDLE Entry;
    NET_API_STATUS ApiStatus;

    *Handle = 0;
    ApiStatus = NetApiBufferAllocate(sizeof(*Entry), (PVOID *)&Entry);
    if (ApiStatus != NERR_Success)
        return ApiStatus;

    Entry->Context = Context;
    Entry->Handle = InterlockedIncrement(&g_NetpEnumHandleNext);
    if (Entry->Handle == 0)
        Entry->Handle = InterlockedIncrement(&g_NetpEnumHandleNext);

    EnterCriticalSection(&g_EnumContextListLock);
    InsertTailList(&g_NetpEnumHandleListHead, &Entry->ListLink);
    LeaveCriticalSection(&g_EnumContextListLock);

    *Handle = Entry->Handle;
    return NERR_Success;
}

PVOID
NetpLookupEnumContext(
    _In_ ULONG Handle)
{
    PLIST_ENTRY ListEntry;
    PVOID Context = NULL;

    if (Handle == 0)
        return NULL;

    EnterCriticalSection(&g_EnumContextListLock);
    for (ListEntry = g_NetpEnumHandleListHead.Flink;
         ListEntry != &g_NetpEnumHandleListHead;
         ListEntry = ListEntry->Flink)
    {
        PNETP_ENUM_HANDLE Entry = CONTAINING_RECORD(ListEntry, NETP_ENUM_HANDLE, ListLink);
        if (Entry->Handle == Handle)
        {
            Context = Entry->Context;
            break;
        }
    }
    LeaveCriticalSection(&g_EnumContextListLock);

    return Context;
}

VOID
NetpUnregisterEnumContext(
    _In_ ULONG Handle)
{
    PLIST_ENTRY ListEntry;
    PNETP_ENUM_HANDLE Found = NULL;

    if (Handle == 0)
        return;

    EnterCriticalSection(&g_EnumContextListLock);
    for (ListEntry = g_NetpEnumHandleListHead.Flink;
         ListEntry != &g_NetpEnumHandleListHead;
         ListEntry = ListEntry->Flink)
    {
        PNETP_ENUM_HANDLE Entry = CONTAINING_RECORD(ListEntry, NETP_ENUM_HANDLE, ListLink);
        if (Entry->Handle == Handle)
        {
            RemoveEntryList(&Entry->ListLink);
            Found = Entry;
            break;
        }
    }
    LeaveCriticalSection(&g_EnumContextListLock);

    if (Found != NULL)
        NetApiBufferFree(Found);
}

/* Several entries of one level, each a NetApi buffer holding its structure followed by
 * its strings, go back as one array with every entry's data after the array. Pointers
 * holds the offsets of the pointer fields inside the structure. */
NET_API_STATUS
NetpPackInfoBuffers(
    _In_ ULONG StructSize,
    _In_reads_(PointerCount) const ULONG *Pointers,
    _In_ ULONG PointerCount,
    _In_reads_(Count) LPVOID *Buffers,
    _In_ ULONG Count,
    _Out_ LPVOID *Packed)
{
    ULONG Index, Field;
    DWORD Size, Total;
    PBYTE Output, Tail, Source;
    PVOID *Slot;
    NET_API_STATUS ApiStatus;

    *Packed = NULL;

    Total = Count * StructSize;
    for (Index = 0; Index < Count; Index++)
    {
        if (NetApiBufferSize(Buffers[Index], &Size) != NERR_Success || Size < StructSize)
            return ERROR_INVALID_DATA;
        Total += Size - StructSize;
    }

    ApiStatus = NetApiBufferAllocate(Total, (LPVOID *)&Output);
    if (ApiStatus != NERR_Success)
        return ApiStatus;

    Tail = Output + (SIZE_T)Count * StructSize;
    for (Index = 0; Index < Count; Index++)
    {
        Source = Buffers[Index];
        NetApiBufferSize(Source, &Size);
        memcpy(Output + (SIZE_T)Index * StructSize, Source, StructSize);
        memcpy(Tail, Source + StructSize, Size - StructSize);

        for (Field = 0; Field < PointerCount; Field++)
        {
            Slot = (PVOID *)(Output + (SIZE_T)Index * StructSize + Pointers[Field]);
            if (*Slot == NULL)
                continue;
            /* Only pointers into the entry's own data are relocated */
            if ((PBYTE)*Slot < Source + StructSize || (PBYTE)*Slot >= Source + Size)
            {
                NetApiBufferFree(Output);
                return ERROR_INVALID_DATA;
            }
            *Slot = Tail + ((PBYTE)*Slot - (Source + StructSize));
        }

        Tail += Size - StructSize;
    }

    *Packed = Output;
    return NERR_Success;
}

/* EOF */
