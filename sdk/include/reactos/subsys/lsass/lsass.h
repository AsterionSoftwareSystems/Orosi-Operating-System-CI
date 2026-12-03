/*
 * COPYRIGHT:       See COPYING in the top level directory
 * PROJECT:         ReactOS system libraries
 * FILE:            include/reactos/subsys/lsass/lsass.h
 * PURPOSE:         LSASS API declarations
 * UPDATE HISTORY:
 *                  Created 05/08/00
 */

#ifndef __INCLUDE_LSASS_LSASS_H
#define __INCLUDE_LSASS_LSASS_H

#include <ntsecapi.h>

#define LSASS_MAX_LOGON_PROCESS_NAME_LENGTH 127
#define LSASS_MAX_PACKAGE_NAME_LENGTH 127

typedef enum _LSA_API_NUMBER
{
    LSASS_REQUEST_CALL_AUTHENTICATION_PACKAGE,
    LSASS_REQUEST_DEREGISTER_LOGON_PROCESS,
    LSASS_REQUEST_LOGON_USER,
    LSASS_REQUEST_LOOKUP_AUTHENTICATION_PACKAGE,
    LSASS_REQUEST_ENUM_LOGON_SESSIONS,
    LSASS_REQUEST_GET_LOGON_SESSION_DATA,
    LSASS_REQUEST_POLICY_CHANGE_NOTIFY,
    LSASS_REQUEST_MAXIMUM
} LSA_API_NUMBER, *PLSA_API_NUMBER;

typedef enum _LSA_TRUSTED_CALLER
{
    NO,
    YES,
    CHECK
} LSA_TRUSTED_CALLER;

typedef struct _LSA_CONNECTION_INFO
{
    NTSTATUS Status;
    LSA_OPERATIONAL_MODE OperationalMode;
    ULONG Length;
    CHAR LogonProcessNameBuffer[LSASS_MAX_LOGON_PROCESS_NAME_LENGTH + 1];
    BOOL CreateContext;
    LSA_TRUSTED_CALLER TrustedCaller;
} LSA_CONNECTION_INFO, *PLSA_CONNECTION_INFO;


typedef struct _LSA_LOGON_USER_MSG
{
    union
    {
        struct
        {
            LSA_STRING OriginName;
            SECURITY_LOGON_TYPE LogonType;
            ULONG AuthenticationPackage;
            PVOID AuthenticationInformation;
            ULONG AuthenticationInformationLength;
            PTOKEN_GROUPS LocalGroups;
            ULONG LocalGroupsCount;
            TOKEN_SOURCE SourceContext;
        } Request;

        struct
        {
            PVOID ProfileBuffer;
            ULONG ProfileBufferLength;
            LUID LogonId;
            HANDLE Token;
            QUOTA_LIMITS Quotas;
            NTSTATUS SubStatus;
        } Reply;
    };
} LSA_LOGON_USER_MSG, *PLSA_LOGON_USER_MSG;


typedef struct _LSA_CALL_AUTHENTICATION_PACKAGE_MSG
{
    union
    {
        struct
        {
            ULONG AuthenticationPackage;
            PVOID ProtocolSubmitBuffer;
            ULONG SubmitBufferLength;
        } Request;
        struct
        {
            PVOID ProtocolReturnBuffer;
            ULONG ReturnBufferLength;
            NTSTATUS ProtocolStatus;
        } Reply;
    };
} LSA_CALL_AUTHENTICATION_PACKAGE_MSG, *PLSA_CALL_AUTHENTICATION_PACKAGE_MSG;


typedef struct _LSA_DEREGISTER_LOGON_PROCESS_MSG
{
    union
    {
        struct
        {
            ULONG Dummy;
        } Request;
        struct
        {
            ULONG Dummy;
        } Reply;
    };
} LSA_DEREGISTER_LOGON_PROCESS_MSG, *PLSA_DEREGISTER_LOGON_PROCESS_MSG;


typedef struct _LSA_LOOKUP_AUTHENTICATION_PACKAGE_MSG
{
    union
    {
        struct
        {
            ULONG PackageNameLength;
            CHAR PackageName[LSASS_MAX_PACKAGE_NAME_LENGTH + 1];
        } Request;
        struct
        {
            ULONG Package;
        } Reply;
    };
} LSA_LOOKUP_AUTHENTICATION_PACKAGE_MSG, *PLSA_LOOKUP_AUTHENTICATION_PACKAGE_MSG;


typedef struct _LSA_ENUM_LOGON_SESSIONS_MSG
{
    union
    {
        struct
        {
            ULONG PointerSize;
        } Request;
        struct
        {
            ULONG LogonSessionCount;
            ULONG Reserved;
            ULONGLONG LogonSessionBuffer;
        } Reply;
    };
} LSA_ENUM_LOGON_SESSIONS_MSG, *PLSA_ENUM_LOGON_SESSIONS_MSG;


typedef struct _LSA_GET_LOGON_SESSION_DATA_MSG
{
    union
    {
        struct
        {
            LUID LogonId;
            ULONG PointerSize;
        } Request;
        struct
        {
            PVOID SessionDataBuffer;
        } Reply;
    };
} LSA_GET_LOGON_SESSION_DATA_MSG, *PLSA_GET_LOGON_SESSION_DATA_MSG;


typedef struct _LSA_POLICY_CHANGE_NOTIFY_MSG
{
    union
    {
        struct
        {
            POLICY_NOTIFICATION_INFORMATION_CLASS InformationClass;
            HANDLE NotificationEventHandle;
            BOOLEAN Register;
        } Request;
        struct
        {
            ULONG Dummy;
        } Reply;
    };
} LSA_POLICY_CHANGE_NOTIFY_MSG, *PLSA_POLICY_CHANGE_NOTIFY_MSG;


typedef struct _LSA_API_MSG
{
    PORT_MESSAGE h;
    union
    {
        LSA_CONNECTION_INFO ConnectInfo;
        struct
        {
            LSA_API_NUMBER ApiNumber;
            NTSTATUS Status;
            union
            {
                LSA_LOGON_USER_MSG LogonUser;
                LSA_CALL_AUTHENTICATION_PACKAGE_MSG CallAuthenticationPackage;
                LSA_DEREGISTER_LOGON_PROCESS_MSG DeregisterLogonProcess;
                LSA_LOOKUP_AUTHENTICATION_PACKAGE_MSG LookupAuthenticationPackage;
                LSA_ENUM_LOGON_SESSIONS_MSG EnumLogonSessions;
                LSA_GET_LOGON_SESSION_DATA_MSG GetLogonSessionData;
                LSA_POLICY_CHANGE_NOTIFY_MSG PolicyChangeNotify;
            };
        };
    };
} LSA_API_MSG, *PLSA_API_MSG;

#define LSA_PORT_DATA_SIZE(c)     (sizeof(ULONG)+sizeof(NTSTATUS)+sizeof(c))
#define LSA_PORT_MESSAGE_SIZE     (sizeof(LSA_API_MSG))

NTSTATUS
NTAPI
LsapClientConnect(
    _Out_ PHANDLE PortHandle,
    _Inout_ PLSA_CONNECTION_INFO ConnectInfo);

NTSTATUS
NTAPI
LsapClientCall(
    _In_ HANDLE PortHandle,
    _Inout_ PLSA_API_MSG ApiMessage);

/*
 * WoW64 wire layout. The port header is width-independent on the wire
 * (32-bit clients connect and call successfully today), but a 32-bit
 * client builds the request PAYLOAD with 4-byte pointers, so every
 * pointer-bearing structure lands at different offsets than the native
 * union. Measured on the wave-3 image (lab leg lsaw1, 2026-12-03):
 * connect, register and the pointer-free lookup succeed from WoW64;
 * LsaLogonUser fails STATUS_NO_SUCH_PACKAGE because the server reads
 * AuthenticationPackage at the 64-bit offset. These structures describe
 * the 32-bit payload as the server receives it: it sits exactly where
 * the native union starts (offset 48: header 40 + ApiNumber 4 +
 * Status 4), and all members are 4-byte aligned, so they compile
 * identically in the 64-bit server. lsasrv/wow64.c converts to and
 * from the native layout for the pointer-bearing request kinds
 * (LOGON_USER, CALL_AUTHENTICATION_PACKAGE, POLICY_CHANGE_NOTIFY);
 * GET_LOGON_SESSION_DATA's reply pointer stays unconverted and is
 * tracked in PARITY-BACKLOG.md.
 */
typedef struct _LSA_WOW64_STRING
{
    USHORT Length;
    USHORT MaximumLength;
    ULONG Buffer;
} LSA_WOW64_STRING;

typedef struct _QUOTA_LIMITS32
{
    ULONG PagedPoolLimit;
    ULONG NonPagedPoolLimit;
    ULONG MinimumWorkingSetSize;
    ULONG MaximumWorkingSetSize;
    ULONG PagefileLimit;
    LARGE_INTEGER TimeLimit;
} QUOTA_LIMITS32;

typedef struct _LSA_LOGON_USER_MSG32
{
    union
    {
        struct
        {
            LSA_WOW64_STRING OriginName;
            ULONG LogonType;
            ULONG AuthenticationPackage;
            ULONG AuthenticationInformation;
            ULONG AuthenticationInformationLength;
            ULONG LocalGroups;
            ULONG LocalGroupsCount;
            TOKEN_SOURCE SourceContext;
        } Request;
        struct
        {
            ULONG ProfileBuffer;
            ULONG ProfileBufferLength;
            LUID LogonId;
            ULONG Token;
            QUOTA_LIMITS32 Quotas;
            NTSTATUS SubStatus;
        } Reply;
    };
} LSA_LOGON_USER_MSG32;

typedef struct _LSA_POLICY_CHANGE_NOTIFY_MSG32
{
    union
    {
        struct
        {
            ULONG InformationClass;
            ULONG NotificationEventHandle;
            BOOLEAN Register;
        } Request;
        struct
        {
            ULONG Dummy;
        } Reply;
    };
} LSA_POLICY_CHANGE_NOTIFY_MSG32;

typedef struct _LSA_CALL_AUTHENTICATION_PACKAGE_MSG32
{
    union
    {
        struct
        {
            ULONG AuthenticationPackage;
            ULONG ProtocolSubmitBuffer;
            ULONG SubmitBufferLength;
        } Request;
        struct
        {
            ULONG ProtocolReturnBuffer;
            ULONG ReturnBufferLength;
            NTSTATUS ProtocolStatus;
        } Reply;
    };
} LSA_CALL_AUTHENTICATION_PACKAGE_MSG32;

typedef struct _LSA_API_MSG32
{
    PORT_MESSAGE h;
    LSA_API_NUMBER ApiNumber;
    NTSTATUS Status;
    union
    {
        LSA_CONNECTION_INFO ConnectInfo;
        LSA_LOGON_USER_MSG32 LogonUser;
        LSA_CALL_AUTHENTICATION_PACKAGE_MSG32 CallAuthenticationPackage;
        LSA_LOOKUP_AUTHENTICATION_PACKAGE_MSG LookupAuthenticationPackage;
        LSA_POLICY_CHANGE_NOTIFY_MSG32 PolicyChangeNotify;
    };
} LSA_API_MSG32, *PLSA_API_MSG32;

/* 32-bit MSV1_0 interactive logon submit buffer, as read back by lsasrv
   for the session data of a WoW64 logon. */
typedef struct _LSA_MSV1_0_INTERACTIVE_LOGON32
{
    ULONG MessageType;
    LSA_WOW64_STRING LogonDomainName;
    LSA_WOW64_STRING UserName;
    LSA_WOW64_STRING Password;
} LSA_MSV1_0_INTERACTIVE_LOGON32, *PLSA_MSV1_0_INTERACTIVE_LOGON32;

#endif /* __INCLUDE_LSASS_LSASS_H */
