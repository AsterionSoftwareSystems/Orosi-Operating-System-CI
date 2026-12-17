#ifndef __AUTHZ_PRECOMP_H
#define __AUTHZ_PRECOMP_H

#define _AUTHZ_

#include <stdarg.h>

#define WIN32_NO_STATUS
#define _INC_WINDOWS
#define COM_NO_WINDOWS_H

#include <windef.h>
#include <winbase.h>

#include <ndk/setypes.h>
#include <authz.h>

#if DBG

#define RESMAN_TAG  0x89ABCDEF
#define CLIENTCTX_TAG  0x789ABCDE
#define VALIDATE_RESMAN_HANDLE(handle) ASSERT(((PAUTHZ_RESMAN)handle)->Tag == RESMAN_TAG)
#define VALIDATE_CLIENTCTX_HANDLE(handle) ASSERT(((PAUTHZ_CLIENT_CONTEXT)handle)->Tag == CLIENTCTX_TAG)

#else

#define VALIDATE_RESMAN_HANDLE(handle)
#define VALIDATE_CLIENTCTX_HANDLE(handle)

#endif

typedef struct _AUTHZ_RESMAN
{
#if DBG
    DWORD Tag;
#endif

    PFN_AUTHZ_DYNAMIC_ACCESS_CHECK pfnAccessCheck;
    PFN_AUTHZ_COMPUTE_DYNAMIC_GROUPS pfnComputeDynamicGroups;
    PFN_AUTHZ_FREE_DYNAMIC_GROUPS pfnFreeDynamicGroups;

    DWORD flags;
    PSID UserSid;
    LUID AuthenticationId;

    WCHAR ResourceManagerName[1];
} AUTHZ_RESMAN, *PAUTHZ_RESMAN;

typedef struct _AUTHZ_CLIENT_CONTEXT
{
#if DBG
    DWORD Tag;
#endif

    PSID UserSid;
    ULONG UserAttributes;

    AUTHZ_RESOURCE_MANAGER_HANDLE AuthzResourceManager;
    LUID Luid;
    LARGE_INTEGER ExpirationTime;
    AUTHZ_CLIENT_CONTEXT_HANDLE ServerContext;
    PVOID DynamicGroupArgs;

    /* Access-check state (all heap-owned by the context) */
    PTOKEN_GROUPS Groups;
    PTOKEN_GROUPS RestrictedSids;
    PTOKEN_PRIVILEGES Privileges;
    ULONG IntegrityRid;
    ULONG MandatoryPolicy;
    HANDLE Token;
} AUTHZ_CLIENT_CONTEXT, *PAUTHZ_CLIENT_CONTEXT;

/* Result of one AuthzAccessCheck, kept for AuthzCachedAccessCheck. */
typedef struct _AUTHZ_ACCESS_RESULTS
{
#if DBG
    DWORD Tag;
#endif
    AUTHZ_CLIENT_CONTEXT_HANDLE ClientContext;
    ACCESS_MASK GrantedAccess;
    DWORD GrantedAccessListLength;
} AUTHZ_ACCESS_RESULTS, *PAUTHZ_ACCESS_RESULTS;

#define ACCESSRESULTS_TAG 0x9ABCDEF0

BOOL
AuthzpCopySid(
    _In_ PSID Source,
    _Out_ PSID *Copy);

SIZE_T
AuthzpTokenGroupsLength(
    _In_ PTOKEN_GROUPS Source);

VOID
AuthzpPackTokenGroups(
    _In_ PTOKEN_GROUPS Source,
    _Out_ PTOKEN_GROUPS Dest);

BOOL
AuthzpCopyTokenGroups(
    _In_ PTOKEN_GROUPS Source,
    _Out_ PTOKEN_GROUPS *Copy);

BOOL
AuthzpCopyTokenPrivileges(
    _In_ PTOKEN_PRIVILEGES Source,
    _Out_ PTOKEN_PRIVILEGES *Copy);

VOID
AuthzpFreeClientContextState(
    _Inout_ PAUTHZ_CLIENT_CONTEXT ClientCtx);

#endif /* __AUTHZ_PRECOMP_H */
