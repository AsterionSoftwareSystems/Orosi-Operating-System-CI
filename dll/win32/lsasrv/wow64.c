/*
 * PROJECT:         ReactOS Local Security Authority Server
 * PURPOSE:         WoW64 client message translation
 *
 * A 32-bit client sends the LSA_API_MSG payload with 4-byte pointers
 * while the port header stays width-independent, so pointer-bearing
 * request kinds arrive with 32-bit field offsets (see LSA_API_MSG32 in
 * sdk/include/reactos/subsys/lsass/lsass.h and the lsaw1 measurement
 * cited there). LsapWow64ToNative converts a received request to the
 * native layout before dispatch; LsapWow64FromNative rewrites the reply
 * in the 32-bit layout so the client reads its own wire format. Only
 * the request kinds whose payload contains pointers need conversion;
 * the lookup payload is width-clean and passes through untouched.
 */

#include "lsasrv.h"

static
PVOID
LsapWow64Ptr(
    _In_ ULONG Value)
{
    /* Client addresses live below 4GB; zero stays NULL. */
    return UlongToPtr(Value);
}

static
ULONG
LsapWow64Addr(
    _In_opt_ PVOID Value)
{
    ULONG_PTR Addr = (ULONG_PTR)Value;

    /* A client buffer allocated by lsass is below 4GB in a WoW64 process. */
    ASSERT(Addr <= MAXULONG);
    return (ULONG)(Addr & MAXULONG);
}


NTSTATUS
LsapWow64ConvertString32(
    _In_ const LSA_WOW64_STRING *Source,
    _In_ ULONG Base32,
    _In_ PVOID Buffer,
    _In_ ULONG BufferSize,
    _Out_ PUNICODE_STRING Target)
{
    ULONG Offset;

    Target->Length = Source->Length;
    Target->MaximumLength = Source->Length;

    if (Source->Length == 0)
    {
        Target->Buffer = NULL;
        return STATUS_SUCCESS;
    }

    if (Source->Buffer < Base32)
        return STATUS_INVALID_PARAMETER;

    Offset = Source->Buffer - Base32;
    if ((Offset > BufferSize) || (Source->Length > BufferSize - Offset))
        return STATUS_INVALID_PARAMETER;

    Target->Buffer = (PWCH)((ULONG_PTR)Buffer + Offset);
    return STATUS_SUCCESS;
}

BOOLEAN
LsapWow64IsWow64Request(
    _In_ PLSA_API_MSG RequestMsg,
    _In_opt_ PLSAP_LOGON_CONTEXT LogonContext)
{

    if (LogonContext == NULL || !LogonContext->ClientWow64)
        return FALSE;

    switch (RequestMsg->ApiNumber)
    {
        case LSASS_REQUEST_LOGON_USER:
        case LSASS_REQUEST_CALL_AUTHENTICATION_PACKAGE:
            return TRUE;

        default:
            return FALSE;
    }
}

VOID
LsapWow64ToNative(
    _Inout_ PLSA_API_MSG RequestMsg)
{
    LSA_API_MSG32 WireMsg;

    /* Preserve the received wire payload before the native union overwrites it. */
    RtlCopyMemory(&WireMsg, RequestMsg, sizeof(WireMsg));

    switch (RequestMsg->ApiNumber)
    {
        case LSASS_REQUEST_LOGON_USER:
        {
            PLSA_LOGON_USER_MSG Msg = &RequestMsg->LogonUser;
            const LSA_LOGON_USER_MSG32 *Wire = &WireMsg.LogonUser;

            Msg->Request.OriginName.Length = Wire->Request.OriginName.Length;
            Msg->Request.OriginName.MaximumLength = Wire->Request.OriginName.MaximumLength;
            Msg->Request.OriginName.Buffer = LsapWow64Ptr(Wire->Request.OriginName.Buffer);
            Msg->Request.LogonType = (SECURITY_LOGON_TYPE)Wire->Request.LogonType;
            Msg->Request.AuthenticationPackage = Wire->Request.AuthenticationPackage;
            Msg->Request.AuthenticationInformation = LsapWow64Ptr(Wire->Request.AuthenticationInformation);
            Msg->Request.AuthenticationInformationLength = Wire->Request.AuthenticationInformationLength;
            Msg->Request.LocalGroups = LsapWow64Ptr(Wire->Request.LocalGroups);
            Msg->Request.LocalGroupsCount = Wire->Request.LocalGroupsCount;
            Msg->Request.SourceContext = Wire->Request.SourceContext;
            break;
        }

        case LSASS_REQUEST_CALL_AUTHENTICATION_PACKAGE:
        {
            PLSA_CALL_AUTHENTICATION_PACKAGE_MSG Msg = &RequestMsg->CallAuthenticationPackage;
            const LSA_CALL_AUTHENTICATION_PACKAGE_MSG32 *Wire = &WireMsg.CallAuthenticationPackage;

            Msg->Request.AuthenticationPackage = Wire->Request.AuthenticationPackage;
            Msg->Request.ProtocolSubmitBuffer = LsapWow64Ptr(Wire->Request.ProtocolSubmitBuffer);
            Msg->Request.SubmitBufferLength = Wire->Request.SubmitBufferLength;
            break;
        }

        default:
            break;
    }
}

VOID
LsapWow64FromNative(
    _Inout_ PLSA_API_MSG RequestMsg)
{
    switch (RequestMsg->ApiNumber)
    {
        case LSASS_REQUEST_LOGON_USER:
        {
            /* Read the native reply before the 32-bit writes overlap it. */
            const LSA_LOGON_USER_MSG *Msg = &RequestMsg->LogonUser;
            PVOID ProfileBuffer = Msg->Reply.ProfileBuffer;
            ULONG ProfileBufferLength = Msg->Reply.ProfileBufferLength;
            LUID LogonId = Msg->Reply.LogonId;
            HANDLE Token = Msg->Reply.Token;
            QUOTA_LIMITS Quotas = Msg->Reply.Quotas;
            NTSTATUS SubStatus = Msg->Reply.SubStatus;
            PLSA_API_MSG32 WireMsg = (PLSA_API_MSG32)RequestMsg;

            WireMsg->LogonUser.Reply.ProfileBuffer = LsapWow64Addr(ProfileBuffer);
            WireMsg->LogonUser.Reply.ProfileBufferLength = ProfileBufferLength;
            WireMsg->LogonUser.Reply.LogonId = LogonId;
            WireMsg->LogonUser.Reply.Token = LsapWow64Addr(Token);
            WireMsg->LogonUser.Reply.Quotas.PagedPoolLimit = (ULONG)Quotas.PagedPoolLimit;
            WireMsg->LogonUser.Reply.Quotas.NonPagedPoolLimit = (ULONG)Quotas.NonPagedPoolLimit;
            WireMsg->LogonUser.Reply.Quotas.MinimumWorkingSetSize = (ULONG)Quotas.MinimumWorkingSetSize;
            WireMsg->LogonUser.Reply.Quotas.MaximumWorkingSetSize = (ULONG)Quotas.MaximumWorkingSetSize;
            WireMsg->LogonUser.Reply.Quotas.PagefileLimit = (ULONG)Quotas.PagefileLimit;
            WireMsg->LogonUser.Reply.Quotas.TimeLimit = Quotas.TimeLimit;
            WireMsg->LogonUser.Reply.SubStatus = SubStatus;
            break;
        }

        case LSASS_REQUEST_CALL_AUTHENTICATION_PACKAGE:
        {
            const LSA_CALL_AUTHENTICATION_PACKAGE_MSG *Msg = &RequestMsg->CallAuthenticationPackage;
            PVOID ReturnBuffer = Msg->Reply.ProtocolReturnBuffer;
            ULONG ReturnBufferLength = Msg->Reply.ReturnBufferLength;
            NTSTATUS ProtocolStatus = Msg->Reply.ProtocolStatus;
            PLSA_API_MSG32 WireMsg = (PLSA_API_MSG32)RequestMsg;

            WireMsg->CallAuthenticationPackage.Reply.ProtocolReturnBuffer = LsapWow64Addr(ReturnBuffer);
            WireMsg->CallAuthenticationPackage.Reply.ReturnBufferLength = ReturnBufferLength;
            WireMsg->CallAuthenticationPackage.Reply.ProtocolStatus = ProtocolStatus;
            break;
        }

        default:
            break;
    }
}
