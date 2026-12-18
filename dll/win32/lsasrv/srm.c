/*
 * COPYRIGHT:   See COPYING in the top level directory
 * PROJECT:     Local Security Authority Server DLL
 * FILE:        dll/win32/lsasrv/srm.c
 * PURPOSE:     Security Reference Monitor Server
 *
 * PROGRAMMERS: Timo Kreuzer (timo.kreuzer@reactos.org)
 */

/* INCLUDES ****************************************************************/

#include "lsasrv.h"
#include <ndk/ntndk.h>
#include <strsafe.h>

/* GLOBALS *****************************************************************/

HANDLE SeLsaCommandPort;
HANDLE SeRmCommandPort;

/* FUNCTIONS ***************************************************************/

static
VOID
LsapComponentTest(
    PLSAP_RM_API_MESSAGE Message)
{
    ERR("Security: LSA Component Test Command Received\n");
}

/* Audit records from the kernel wait here for the writer thread; the RM thread never waits on the event log */
#define LSAP_ADT_MAX_QUEUED 256

typedef struct _LSAP_ADT_ENTRY
{
    LIST_ENTRY Entry;
    LSAP_AUDIT_RECORD Record;   /* followed by the rest of Record.Data */
} LSAP_ADT_ENTRY, *PLSAP_ADT_ENTRY;

static CRITICAL_SECTION LsapAdtLock;
static LIST_ENTRY LsapAdtList;
static HANDLE LsapAdtEvent;
static ULONG LsapAdtQueued;
static ULONG LsapAdtDropped;
static BOOL LsapAdtStarted;

/* Learn's task categories: File System (12800) for files, Kernel Object (12802) otherwise */
#define LSAP_ADT_CATEGORY_FILE_SYSTEM   12800
#define LSAP_ADT_CATEGORY_KERNEL_OBJECT 12802

static
VOID
LsapAdtCopyName(PWSTR Buffer, SIZE_T Count, const UCHAR *Data, USHORT Bytes, BOOL Truncated)
{
    size_t Chars = min((size_t)Bytes / sizeof(WCHAR), Count - 1);

    if (Bytes == 0)
    {
        StringCchCopyW(Buffer, Count, L"-");
        return;
    }
    memcpy(Buffer, Data, Chars * sizeof(WCHAR));
    Buffer[Chars] = UNICODE_NULL;
    if (Truncated)
        StringCchCatW(Buffer, Count, L"...");
}

/* One record as a Microsoft-Windows-Security-Auditing event, insertion strings in Learn's order */
static
VOID
LsapAdtReport(HANDLE hSource, const LSAP_AUDIT_RECORD *Record)
{
    PSID Sid = (PSID)Record->Data;
    LPWSTR SidString = NULL;
    WCHAR User[256] = L"-", Domain[256] = L"-", LogonId[24], HandleId[24], Mask[16], ProcessId[24];
    WCHAR TypeName[64], ObjectName[512], ProcessName[MAX_PATH] = L"-";
    DWORD UserLen = RTL_NUMBER_OF(User), DomainLen = RTL_NUMBER_OF(Domain), NameLen = RTL_NUMBER_OF(ProcessName);
    SID_NAME_USE Use;
    HANDLE hProcess;
    LPCWSTR Strings[17];
    WORD Count = 0, Category;
    BOOL Truncated = (Record->Flags & LSAP_AUDIT_NAME_TRUNCATED) != 0;

    if (!IsValidSid(Sid) || !ConvertSidToStringSidW(Sid, &SidString))
        return;
    if (!LookupAccountSidW(NULL, Sid, User, &UserLen, Domain, &DomainLen, &Use))
    {
        StringCchCopyW(User, RTL_NUMBER_OF(User), L"-");
        StringCchCopyW(Domain, RTL_NUMBER_OF(Domain), L"-");
    }
    StringCchPrintfW(LogonId, RTL_NUMBER_OF(LogonId), L"0x%I64X",
                     ((ULONGLONG)(ULONG)Record->LogonId.HighPart << 32) | Record->LogonId.LowPart);
    StringCchPrintfW(HandleId, RTL_NUMBER_OF(HandleId), L"0x%IX", Record->HandleId);
    StringCchPrintfW(Mask, RTL_NUMBER_OF(Mask), L"0x%X", Record->AccessMask);
    StringCchPrintfW(ProcessId, RTL_NUMBER_OF(ProcessId), L"0x%IX", Record->ProcessId);
    LsapAdtCopyName(TypeName, RTL_NUMBER_OF(TypeName), Record->Data + Record->SidLength, Record->TypeLength, FALSE);
    LsapAdtCopyName(ObjectName, RTL_NUMBER_OF(ObjectName), Record->Data + Record->SidLength + Record->TypeLength,
                    Record->NameLength, Truncated);
    hProcess = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, (DWORD)Record->ProcessId);
    if (hProcess != NULL)
    {
        if (!QueryFullProcessImageNameW(hProcess, 0, ProcessName, &NameLen))
            StringCchCopyW(ProcessName, RTL_NUMBER_OF(ProcessName), L"-");
        CloseHandle(hProcess);
    }

    Strings[Count++] = SidString;
    Strings[Count++] = User;
    Strings[Count++] = Domain;
    Strings[Count++] = LogonId;
    Strings[Count++] = L"Security";             /* ObjectServer */
    if (Record->EventId == 4658)
    {
        Strings[Count++] = HandleId;
        Strings[Count++] = ProcessId;
        Strings[Count++] = ProcessName;
    }
    else
    {
        Strings[Count++] = TypeName;
        Strings[Count++] = ObjectName;
        Strings[Count++] = HandleId;
        if (Record->EventId == 4656)
            Strings[Count++] = L"{00000000-0000-0000-0000-000000000000}";   /* TransactionId */
        Strings[Count++] = Mask;                 /* AccessList, as the mask */
        if (Record->EventId == 4656)
            Strings[Count++] = L"-";             /* AccessReason */
        Strings[Count++] = Mask;                 /* AccessMask */
        if (Record->EventId == 4656)
        {
            Strings[Count++] = L"-";             /* PrivilegeList */
            Strings[Count++] = L"0";             /* RestrictedSidCount */
        }
        Strings[Count++] = ProcessId;
        Strings[Count++] = ProcessName;
        Strings[Count++] = L"-";                 /* ResourceAttributes */
    }

    Category = (Record->TypeLength == 8 && !_wcsnicmp((PCWSTR)(Record->Data + Record->SidLength), L"File", 4))
               ? LSAP_ADT_CATEGORY_FILE_SYSTEM : LSAP_ADT_CATEGORY_KERNEL_OBJECT;
    if (!ReportEventW(hSource,
                      (Record->Flags & LSAP_AUDIT_SUCCESS) ? EVENTLOG_AUDIT_SUCCESS : EVENTLOG_AUDIT_FAILURE,
                      Category, Record->EventId, Sid, Count, 0, Strings, NULL))
    {
        WARN("Audit %lu was not written: %lu\n", Record->EventId, GetLastError());
    }
    LocalFree(SidString);
}

static
DWORD
WINAPI
LsapAdtWriterThread(LPVOID Context)
{
    HANDLE hSource = NULL;
    PLSAP_ADT_ENTRY Entry;

    UNREFERENCED_PARAMETER(Context);

    for (;;)
    {
        WaitForSingleObject(LsapAdtEvent, INFINITE);

        /* The event log may start after LSA: keep the records until it answers */
        while (hSource == NULL)
        {
            hSource = RegisterEventSourceW(NULL, L"Microsoft-Windows-Security-Auditing");
            if (hSource == NULL)
                Sleep(5000);
        }

        for (;;)
        {
            EnterCriticalSection(&LsapAdtLock);
            if (IsListEmpty(&LsapAdtList))
            {
                LeaveCriticalSection(&LsapAdtLock);
                break;
            }
            Entry = CONTAINING_RECORD(RemoveHeadList(&LsapAdtList), LSAP_ADT_ENTRY, Entry);
            LsapAdtQueued--;
            LeaveCriticalSection(&LsapAdtLock);

            LsapAdtReport(hSource, &Entry->Record);
            RtlFreeHeap(RtlGetProcessHeap(), 0, Entry);
        }
    }
}

static
VOID
LsapAdtWriteLog(
    PLSAP_RM_API_MESSAGE Message)
{
    const LSAP_AUDIT_RECORD *Record = &Message->u.AuditRecord;
    ULONG DataLength, Received;
    PLSAP_ADT_ENTRY Entry;

    /* Only the kernel connects here, but the record is still checked against what arrived */
    Received = Message->Header.u1.s1.TotalLength;
    DataLength = (ULONG)Record->SidLength + Record->TypeLength + Record->NameLength;
    if (Received < FIELD_OFFSET(LSAP_RM_API_MESSAGE, u.AuditRecord.Data) ||
        DataLength > LSAP_AUDIT_RECORD_DATA_MAX ||
        Received < FIELD_OFFSET(LSAP_RM_API_MESSAGE, u.AuditRecord.Data) + DataLength ||
        (Record->TypeLength | Record->NameLength) & 1)
    {
        WARN("Malformed audit record dropped\n");
        return;
    }
    /* The SID must be exactly as long as its sub-authority count says, or the lookups read past it */
    if (Record->SidLength != 0 &&
        (Record->SidLength < RtlLengthRequiredSid(0) ||
         RtlLengthRequiredSid(((const SID *)Record->Data)->SubAuthorityCount) != Record->SidLength))
    {
        WARN("Audit record with a malformed SID dropped\n");
        return;
    }

    if (!LsapAdtStarted)
    {
        HANDLE hThread;

        InitializeCriticalSection(&LsapAdtLock);
        InitializeListHead(&LsapAdtList);
        LsapAdtEvent = CreateEventW(NULL, FALSE, FALSE, NULL);
        hThread = LsapAdtEvent ? CreateThread(NULL, 0, LsapAdtWriterThread, NULL, 0, NULL) : NULL;
        if (hThread == NULL)
        {
            ERR("The audit writer could not start\n");
            return;
        }
        CloseHandle(hThread);
        LsapAdtStarted = TRUE;
    }

    EnterCriticalSection(&LsapAdtLock);
    if (LsapAdtQueued >= LSAP_ADT_MAX_QUEUED)
    {
        /* Logged at 1, 2, 4, 8... drops so a flood stays visible without flooding the debug log */
        LsapAdtDropped++;
        if (!(LsapAdtDropped & (LsapAdtDropped - 1)))
            ERR("Audit queue full: %lu records dropped\n", LsapAdtDropped);
        LeaveCriticalSection(&LsapAdtLock);
        return;
    }
    LeaveCriticalSection(&LsapAdtLock);

    Entry = RtlAllocateHeap(RtlGetProcessHeap(), 0, FIELD_OFFSET(LSAP_ADT_ENTRY, Record.Data) + DataLength);
    if (Entry == NULL)
        return;
    memcpy(&Entry->Record, Record, FIELD_OFFSET(LSAP_AUDIT_RECORD, Data) + DataLength);

    EnterCriticalSection(&LsapAdtLock);
    InsertTailList(&LsapAdtList, &Entry->Entry);
    LsapAdtQueued++;
    LeaveCriticalSection(&LsapAdtLock);
    SetEvent(LsapAdtEvent);
}

static
VOID
LsapAsync(
    PLSAP_RM_API_MESSAGE Message)
{
    ERR("LsapAsync\n");
}

static
VOID
LsapLogonSessionDeleted(
    PLSAP_RM_API_MESSAGE Message)
{
    static const LUID SystemLuid = SYSTEM_LUID;
    PLUID LogonId = &Message->u.LogonLuid;

    /* The well-known sessions, the system's own and the service accounts', stay */
    if (LogonId->HighPart == 0 && LogonId->LowPart <= SystemLuid.LowPart)
        return;

    LsapLockLogonSessions();
    LsapDeleteLogonSession(LogonId);
    LsapUnlockLogonSessions();
}

static
HANDLE
LsapRmAcceptKernel(VOID)
{
    LSAP_RM_API_MESSAGE Message;
    HANDLE MessagePort;
    SIZE_T BufferLength;
    NTSTATUS Status;

    for (;;)
    {
        BufferLength = sizeof(Message);
        Status = NtAlpcSendWaitReceivePort(SeLsaCommandPort,
                                           0,
                                           NULL,
                                           NULL,
                                           &Message.Header,
                                           &BufferLength,
                                           NULL,
                                           NULL);
        if (!NT_SUCCESS(Status))
        {
            ERR("LsapRmAcceptKernel - Port Listen failed 0x%lx\n", Status);
            return NULL;
        }

        if ((Message.Header.u2.s2.Type & ~(LPC_CONTINUATION_REQUIRED | LPC_NO_IMPERSONATE | LPC_KERNELMODE_MESSAGE)) !=
            LPC_CONNECTION_REQUEST)
        {
            continue;
        }

        Status = NtAlpcAcceptConnectPort(&MessagePort,
                                         SeLsaCommandPort,
                                         0,
                                         NULL,
                                         NULL,
                                         NULL,
                                         &Message.Header,
                                         NULL,
                                         TRUE);
        if (NT_SUCCESS(Status)) return MessagePort;

        ERR("LsapRmAcceptKernel - Port Accept Connect failed 0x%lx\n", Status);
    }
}

static
DWORD
WINAPI
LsapRmServerThread(
    PVOID StartContext)
{
    LSAP_RM_API_MESSAGE Message;
    PPORT_MESSAGE ReplyMessage = NULL;
    HANDLE MessagePort = NULL, DummyPortHandle;
    SIZE_T BufferLength;
    ULONG MessageType;
    NTSTATUS Status;

    for (;;)
    {
        /* Only the kernel can connect, and it connects again after losing the port */
        if (MessagePort == NULL)
        {
            MessagePort = LsapRmAcceptKernel();
            if (MessagePort == NULL) return STATUS_PORT_DISCONNECTED;

            ReplyMessage = NULL;
        }

        BufferLength = sizeof(Message);
        Status = NtAlpcSendWaitReceivePort(MessagePort,
                                           ReplyMessage ? ALPC_MSGFLG_REPLY_MESSAGE : 0,
                                           ReplyMessage,
                                           NULL,
                                           &Message.Header,
                                           &BufferLength,
                                           NULL,
                                           NULL);
        if (!NT_SUCCESS(Status))
        {
            ERR("LsapRmServerThread - Failed to get message: 0x%lx\n", Status);
            if (ReplyMessage == NULL)
            {
                NtClose(MessagePort);
                MessagePort = NULL;
            }
            ReplyMessage = NULL;
            continue;
        }

        ReplyMessage = NULL;
        MessageType = Message.Header.u2.s2.Type &
                      ~(LPC_CONTINUATION_REQUIRED | LPC_NO_IMPERSONATE | LPC_KERNELMODE_MESSAGE);

        switch (MessageType)
        {
            case LPC_CONNECTION_REQUEST:
                NtAlpcAcceptConnectPort(&DummyPortHandle,
                                        SeLsaCommandPort,
                                        0,
                                        NULL,
                                        NULL,
                                        NULL,
                                        &Message.Header,
                                        NULL,
                                        FALSE);
                break;

            case LPC_PORT_CLOSED:
            case LPC_CLIENT_DIED:
                NtClose(MessagePort);
                MessagePort = NULL;
                break;

            case LPC_REQUEST:
                ReplyMessage = &Message.Header;

                switch (Message.ApiNumber)
                {
                    case LsapAdtWriteLogApi:
                        LsapAdtWriteLog(&Message);
                        break;

                    case LsapAsyncApi:
                        LsapAsync(&Message);
                        break;

                    case LsapComponentTestApi:
                        LsapComponentTest(&Message);
                        break;

                    case LsapLogonSessionDeletedApi:
                        LsapLogonSessionDeleted(&Message);
                        break;

                    default:
                        ERR("LsapRmServerThread - invalid API number: 0x%lx\n",
                            Message.ApiNumber);
                        ReplyMessage = NULL;
                }
                break;

            default:
                ERR("LsapRmServerThread - unexpected message type: 0x%lx\n",
                    Message.Header.u2.s2.Type);
                break;
        }
    }
}

NTSTATUS
LsapRmInitializeServer(VOID)
{
    UNICODE_STRING Name;
    OBJECT_ATTRIBUTES ObjectAttributes;
    ALPC_PORT_ATTRIBUTES PortAttributes;
    SECURITY_DESCRIPTOR PortSd;
    ACL PortDacl;
    HANDLE InitEvent;
    HANDLE ThreadHandle;
    DWORD ThreadId;
    NTSTATUS Status;

    /* Create the LSA command port, which only the kernel may connect to */
    RtlCreateSecurityDescriptor(&PortSd, SECURITY_DESCRIPTOR_REVISION);
    RtlCreateAcl(&PortDacl, sizeof(PortDacl), ACL_REVISION);
    RtlSetDaclSecurityDescriptor(&PortSd, TRUE, &PortDacl, FALSE);
    RtlInitUnicodeString(&Name, L"\\SeLsaCommandPort");
    InitializeObjectAttributes(&ObjectAttributes, &Name, 0, NULL, &PortSd);
    RtlZeroMemory(&PortAttributes, sizeof(PortAttributes));
    PortAttributes.MaxMessageLength = PORT_MAXIMUM_MESSAGE_LENGTH;
    PortAttributes.MaxPoolUsage = 2 * PAGE_SIZE;
    PortAttributes.SecurityQos.Length = sizeof(PortAttributes.SecurityQos);
    PortAttributes.SecurityQos.ImpersonationLevel = SecurityIdentification;
    PortAttributes.SecurityQos.ContextTrackingMode = SECURITY_DYNAMIC_TRACKING;
    Status = NtAlpcCreatePort(&SeLsaCommandPort, &ObjectAttributes, &PortAttributes);
    if (!NT_SUCCESS(Status))
    {
        ERR("LsapRmInitializeServer - Port Create failed 0x%lx\n", Status);
        return Status;
    }

    /* Open the LSA init event */
    RtlInitUnicodeString(&Name, L"\\SeLsaInitEvent");
    InitializeObjectAttributes(&ObjectAttributes, &Name, 0, NULL, NULL);
    Status = NtOpenEvent(&InitEvent, 2, &ObjectAttributes);
    if (!NT_SUCCESS(Status))
    {
        ERR("LsapRmInitializeServer - Lsa Init Event Open failed 0x%lx\n", Status);
        return Status;
    }

    /* Signal the kernel, that we are ready */
    Status = NtSetEvent(InitEvent, 0);
    if (!NT_SUCCESS(Status))
    {
        ERR("LsapRmInitializeServer - Set Init Event failed 0x%lx\n", Status);
        return Status;
    }

    /* Setup the QoS structure */
    RtlZeroMemory(&PortAttributes, sizeof(PortAttributes));
    PortAttributes.MaxMessageLength = PORT_MAXIMUM_MESSAGE_LENGTH;
    PortAttributes.SecurityQos.Length = sizeof(PortAttributes.SecurityQos);
    PortAttributes.SecurityQos.ImpersonationLevel = SecurityIdentification;
    PortAttributes.SecurityQos.ContextTrackingMode = SECURITY_DYNAMIC_TRACKING;
    PortAttributes.SecurityQos.EffectiveOnly = TRUE;

    /* Connect to the kernel server */
    RtlInitUnicodeString(&Name, L"\\SeRmCommandPort");
    Status = NtAlpcConnectPort(&SeRmCommandPort,
                               &Name,
                               NULL,
                               &PortAttributes,
                               ALPC_SYNC_CONNECTION,
                               NULL,
                               NULL,
                               NULL,
                               NULL,
                               NULL,
                               NULL);
    if (!NT_SUCCESS(Status))
    {
        ERR("LsapRmInitializeServer - Connect to Rm Command Port failed 0x%lx\n", Status);
        return Status;
    }

    /* Create the server thread */
    ThreadHandle = CreateThread(NULL, 0, LsapRmServerThread, NULL, 0, &ThreadId);
    if (ThreadHandle == NULL)
    {
        ERR("LsapRmInitializeServer - Create Thread  failed 0x%lx\n", Status);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    /* Close the server thread handle */
    CloseHandle(ThreadHandle);

    return STATUS_SUCCESS;
}

NTSTATUS
LsapRmCreateLogonSession(
    PLUID LogonId)
{
    SEP_RM_API_MESSAGE RequestMessage;
    SEP_RM_API_MESSAGE ReplyMessage;
    SIZE_T BufferLength;
    NTSTATUS Status;

    TRACE("LsapRmCreateLogonSession(%p)\n", LogonId);

    RtlZeroMemory(&RequestMessage.Header, sizeof(RequestMessage.Header));
    RequestMessage.Header.u1.s1.TotalLength =
        (CSHORT)(sizeof(PORT_MESSAGE) + sizeof(ULONG) + sizeof(LUID));
    RequestMessage.Header.u1.s1.DataLength =
        RequestMessage.Header.u1.s1.TotalLength -
        (CSHORT)sizeof(PORT_MESSAGE);

    RequestMessage.ApiNumber = (ULONG)RmCreateLogonSession;
    RtlCopyLuid(&RequestMessage.u.LogonLuid, LogonId);

    ReplyMessage.Header.u2.ZeroInit = 0;
    ReplyMessage.Header.u1.s1.TotalLength =
        (CSHORT)(sizeof(PORT_MESSAGE) + sizeof(ULONG) + sizeof(NTSTATUS));
    ReplyMessage.Header.u1.s1.DataLength =
        ReplyMessage.Header.u1.s1.TotalLength -
        (CSHORT)sizeof(PORT_MESSAGE);

    ReplyMessage.u.ResultStatus = STATUS_SUCCESS;

    BufferLength = sizeof(ReplyMessage);
    Status = NtAlpcSendWaitReceivePort(SeRmCommandPort,
                                       ALPC_MSGFLG_SYNC_REQUEST,
                                       (PPORT_MESSAGE)&RequestMessage,
                                       NULL,
                                       (PPORT_MESSAGE)&ReplyMessage,
                                       &BufferLength,
                                       NULL,
                                       NULL);
    if (NT_SUCCESS(Status))
    {
        Status = ReplyMessage.u.ResultStatus;
    }

    return Status;
}

/* The kernel decides what to audit from this copy of the policy (RmAuditSetCommand) */
NTSTATUS
LsapRmSetAuditPolicy(
    BOOLEAN AuditingMode,
    const DWORD *Options,
    ULONG Count)
{
    SEP_RM_API_MESSAGE RequestMessage;
    SEP_RM_API_MESSAGE ReplyMessage;
    SIZE_T BufferLength;
    ULONG i;
    NTSTATUS Status;

    TRACE("LsapRmSetAuditPolicy(%u, %lu)\n", AuditingMode, Count);

    RtlZeroMemory(&RequestMessage, sizeof(RequestMessage));
    RequestMessage.Header.u1.s1.TotalLength =
        (CSHORT)(sizeof(PORT_MESSAGE) + sizeof(ULONG) + sizeof(RequestMessage.u.SetAuditEvent));
    RequestMessage.Header.u1.s1.DataLength =
        RequestMessage.Header.u1.s1.TotalLength - (CSHORT)sizeof(PORT_MESSAGE);
    RequestMessage.ApiNumber = (ULONG)RmAuditSetCommand;
    RequestMessage.u.SetAuditEvent.Enabled = AuditingMode;
    /* POLICY_AUDIT_EVENT_NONE and _UNCHANGED carry no success or failure bit */
    for (i = 0; i < min(Count, RTL_NUMBER_OF(RequestMessage.u.SetAuditEvent.Flags)); i++)
    {
        RequestMessage.u.SetAuditEvent.Flags[i] =
            Options[i] & (POLICY_AUDIT_EVENT_SUCCESS | POLICY_AUDIT_EVENT_FAILURE);
    }

    RtlZeroMemory(&ReplyMessage, sizeof(ReplyMessage));
    ReplyMessage.Header.u1.s1.TotalLength =
        (CSHORT)(sizeof(PORT_MESSAGE) + sizeof(ULONG) + sizeof(NTSTATUS));
    ReplyMessage.Header.u1.s1.DataLength =
        ReplyMessage.Header.u1.s1.TotalLength - (CSHORT)sizeof(PORT_MESSAGE);
    ReplyMessage.u.ResultStatus = STATUS_SUCCESS;

    BufferLength = sizeof(ReplyMessage);
    Status = NtAlpcSendWaitReceivePort(SeRmCommandPort,
                                       ALPC_MSGFLG_SYNC_REQUEST,
                                       (PPORT_MESSAGE)&RequestMessage,
                                       NULL,
                                       (PPORT_MESSAGE)&ReplyMessage,
                                       &BufferLength,
                                       NULL,
                                       NULL);
    if (NT_SUCCESS(Status))
        Status = ReplyMessage.u.ResultStatus;
    return Status;
}

NTSTATUS
LsapRmDeleteLogonSession(
    PLUID LogonId)
{
    SEP_RM_API_MESSAGE RequestMessage;
    SEP_RM_API_MESSAGE ReplyMessage;
    SIZE_T BufferLength;
    NTSTATUS Status;

    TRACE("LsapRmDeleteLogonSession(%p)\n", LogonId);

    RtlZeroMemory(&RequestMessage.Header, sizeof(RequestMessage.Header));
    RequestMessage.Header.u1.s1.TotalLength =
        (CSHORT)(sizeof(PORT_MESSAGE) + sizeof(ULONG) + sizeof(LUID));
    RequestMessage.Header.u1.s1.DataLength =
        RequestMessage.Header.u1.s1.TotalLength -
        (CSHORT)sizeof(PORT_MESSAGE);

    RequestMessage.ApiNumber = (ULONG)RmDeleteLogonSession;
    RtlCopyLuid(&RequestMessage.u.LogonLuid, LogonId);

    ReplyMessage.Header.u2.ZeroInit = 0;
    ReplyMessage.Header.u1.s1.TotalLength =
        (CSHORT)(sizeof(PORT_MESSAGE) + sizeof(ULONG) + sizeof(NTSTATUS));
    ReplyMessage.Header.u1.s1.DataLength =
        ReplyMessage.Header.u1.s1.TotalLength -
        (CSHORT)sizeof(PORT_MESSAGE);

    ReplyMessage.u.ResultStatus = STATUS_SUCCESS;

    BufferLength = sizeof(ReplyMessage);
    Status = NtAlpcSendWaitReceivePort(SeRmCommandPort,
                                       ALPC_MSGFLG_SYNC_REQUEST,
                                       (PPORT_MESSAGE)&RequestMessage,
                                       NULL,
                                       (PPORT_MESSAGE)&ReplyMessage,
                                       &BufferLength,
                                       NULL,
                                       NULL);
    if (NT_SUCCESS(Status))
    {
        Status = ReplyMessage.u.ResultStatus;
    }

    return Status;
}
