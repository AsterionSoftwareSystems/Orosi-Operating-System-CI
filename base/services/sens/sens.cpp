/*
 * PROJECT:     LiberNT System Event Notification service
 * LICENSE:     GPL-2.0+ (https://spdx.org/licenses/GPL-2.0+)
 * PURPOSE:     SENS service hosted by svchost (sens.dll)
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */
#include "../svchostsvc.hpp"

#include <rpc.h>
#include <sens_s.h>

static SvchostService g_Service;

extern "C" void * __RPC_USER midl_user_allocate(SIZE_T Length)
{
    return HeapAlloc(GetProcessHeap(), 0, Length);
}

extern "C" void __RPC_USER midl_user_free(void *Pointer)
{
    HeapFree(GetProcessHeap(), 0, Pointer);
}

/* Only winlogon, which runs as LocalSystem, may report logon events */
static BOOL CallerIsLocalSystem(handle_t Binding)
{
    BYTE User[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    BYTE System[SECURITY_MAX_SID_SIZE];
    DWORD Size = sizeof(System);
    HANDLE Token = NULL;
    BOOL Result = FALSE;

    if (RpcImpersonateClient(Binding) != RPC_S_OK)
        return FALSE;

    if (OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &Token))
    {
        DWORD Returned;

        if (GetTokenInformation(Token, TokenUser, User, sizeof(User), &Returned) &&
            CreateWellKnownSid(WinLocalSystemSid, NULL, System, &Size))
        {
            Result = EqualSid(reinterpret_cast<TOKEN_USER *>(User)->User.Sid, System);
        }
        CloseHandle(Token);
    }

    RpcRevertToSelf();
    return Result;
}

static VOID DispatchEvent(DWORD, DWORD, PCWSTR, PCWSTR)
{
    /* Subscriber fan-out through EventSystem is wired here by the delivery step */
}

extern "C" DWORD __stdcall SensrWinlogonEvent(handle_t Binding, DWORD Event, DWORD SessionId, WCHAR *UserName, WCHAR *Domain)
{
    if (Event < SensEventDisconnect || Event > SensEventUnlock)
        return ERROR_INVALID_PARAMETER;

    if (!CallerIsLocalSystem(Binding))
        return ERROR_ACCESS_DENIED;

    DispatchEvent(Event, SessionId, UserName, Domain);
    return ERROR_SUCCESS;
}

static DWORD StartRpc(VOID *)
{
    RPC_STATUS Status;

    Status = RpcServerUseProtseqEpW(reinterpret_cast<RPC_WSTR>(const_cast<PWSTR>(L"ncalrpc")),
                                    RPC_C_PROTSEQ_MAX_REQS_DEFAULT,
                                    reinterpret_cast<RPC_WSTR>(const_cast<PWSTR>(L"senslogon")),
                                    NULL);
    if (Status != RPC_S_OK && Status != RPC_S_DUPLICATE_ENDPOINT)
        return Status;

    Status = RpcServerRegisterIfEx(ISensWinlogon_v1_0_s_ifspec, NULL, NULL, RPC_IF_ALLOW_LOCAL_ONLY,
                                   RPC_C_LISTEN_MAX_CALLS_DEFAULT, NULL);
    if (Status != RPC_S_OK)
        return Status;

    /* The hosting process may already be listening for other services */
    Status = RpcServerListen(1, RPC_C_LISTEN_MAX_CALLS_DEFAULT, TRUE);
    if (Status != RPC_S_OK && Status != RPC_S_ALREADY_LISTENING)
        return Status;

    return NO_ERROR;
}

static VOID StopRpc(VOID *)
{
    RpcServerUnregisterIf(ISensWinlogon_v1_0_s_ifspec, NULL, TRUE);
}

extern "C" VOID WINAPI ServiceMain(DWORD, LPWSTR *)
{
    g_Service.Run(L"SENS", StartRpc, StopRpc, NULL);
}

extern "C" BOOL WINAPI DllMain(HINSTANCE hInstance, DWORD Reason, LPVOID)
{
    if (Reason == DLL_PROCESS_ATTACH)
        DisableThreadLibraryCalls(hInstance);
    return TRUE;
}
