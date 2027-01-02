/*
 * Copyright 2001, Ove Kåven, TransGaming Technologies Inc.
 * Copyright 2002 Greg Turner
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
 */

#include <stdio.h>
#include <stdarg.h>
#include <limits.h>
#include <assert.h>
#define COBJMACROS
#include "windef.h"
#include "winbase.h"
#include "winnt.h"
#include "winsvc.h"
#include "irot.h"
#include "epm.h"
#include "irpcss.h"
#ifdef __REACTOS__
#include <objbase.h>
#ifdef __REACTOS__
#include <winsock2.h>
#include <ws2tcpip.h>
#endif
#define ARRAY_SIZE(x) (sizeof(x) / sizeof((x)[0]))
#endif

#include "wine/debug.h"
#include "wine/list.h"

#ifdef __REACTOS__
#include "caller.h"
#endif

WINE_DEFAULT_DEBUG_CHANNEL(ole);

static WCHAR rpcssW[] = L"RpcSs";
static HANDLE exit_event;
static SERVICE_STATUS_HANDLE service_handle;

struct registered_class
{
    struct list entry;
    GUID clsid;
    unsigned int cookie;
    PMInterfacePointer object;
    unsigned int single_use : 1;
#ifdef __REACTOS__
    HANDLE process;
    ULONG pid;       /* the registering process */
    DWORD integrity; /* its integrity level; only callers at the same level see the class */
    unsigned int elevated : 1;      /* made by the server of an elevated activation: never in the open table */
    struct elevated_ticket *ticket; /* while its one caller has not fetched it */
#endif
};

static CRITICAL_SECTION registered_classes_cs = { NULL, -1, 0, 0, 0, 0 };
static struct list registered_classes = LIST_INIT(registered_classes);

#ifdef __REACTOS__
/* An elevated activation brokered by AppInfo: the class its server registers is handed to one
 * caller process, once. Both processes are held open, so neither pid can be reused meanwhile. */
struct elevated_ticket
{
    struct list entry;
    GUID clsid;
    HANDLE caller;
    HANDLE server;
    ULONG caller_pid;
    ULONG server_pid;
    LUID caller_logon;
    DWORD created;
    unsigned int fetched : 1;
};

#define ELEVATED_TICKET_MS 30000
#define ELEVATED_TICKETS_PER_CALLER 4

/* Under registered_classes_cs. A ticket stays after it is used or expires so that AppInfo can read
 * its state, and is freed after twice the window in any case. */
static struct list elevated_tickets = LIST_INIT(elevated_tickets);

static BOOL ticket_expired(const struct elevated_ticket *ticket)
{
    return GetTickCount() - ticket->created >= ELEVATED_TICKET_MS ||
           WaitForSingleObject(ticket->caller, 0) != WAIT_TIMEOUT ||
           WaitForSingleObject(ticket->server, 0) != WAIT_TIMEOUT;
}

static void ticket_free(struct elevated_ticket *ticket)
{
    struct registered_class *cur;

    LIST_FOR_EACH_ENTRY(cur, &registered_classes, struct registered_class, entry)
    {
        if (cur->ticket == ticket)
            cur->ticket = NULL;
    }
    list_remove(&ticket->entry);
    CloseHandle(ticket->caller);
    CloseHandle(ticket->server);
    free(ticket);
}

static void tickets_purge(void)
{
    struct elevated_ticket *ticket, *next;

    LIST_FOR_EACH_ENTRY_SAFE(ticket, next, &elevated_tickets, struct elevated_ticket, entry)
    {
        if (GetTickCount() - ticket->created >= 2 * ELEVATED_TICKET_MS)
            ticket_free(ticket);
    }
}

static BOOL token_logon_id(HANDLE token, LUID *logon)
{
    TOKEN_STATISTICS stats;
    DWORD size;

    if (!GetTokenInformation(token, TokenStatistics, &stats, sizeof(stats), &size))
        return FALSE;
    *logon = stats.AuthenticationId;
    return TRUE;
}

/* The client of this call runs as SYSTEM in the process that hosts the Appinfo service. Orosi has
 * no per-service SIDs, so the host process is the finest identity; every service in it is SYSTEM
 * already, which can create elevated processes on its own. */
static BOOL caller_is_appinfo(handle_t h)
{
    SERVICE_STATUS_PROCESS status;
    SC_HANDLE manager, service;
    BYTE buffer[SECURITY_MAX_SID_SIZE + sizeof(TOKEN_USER)];
    HANDLE token;
    DWORD size;
    ULONG pid;
    BOOL system = FALSE, host = FALSE;

    if (I_RpcBindingInqLocalClientPID(h, &pid) != RPC_S_OK || !pid)
        return FALSE;
    if (RpcImpersonateClient(h) != RPC_S_OK)
        return FALSE;
    if (OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &token))
    {
        system = GetTokenInformation(token, TokenUser, buffer, sizeof(buffer), &size) &&
                 IsWellKnownSid(((TOKEN_USER *)buffer)->User.Sid, WinLocalSystemSid);
        CloseHandle(token);
    }
    RpcRevertToSelf();
    if (!system)
        return FALSE;

    if ((manager = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT)))
    {
        if ((service = OpenServiceW(manager, L"Appinfo", SERVICE_QUERY_STATUS)))
        {
            host = QueryServiceStatusEx(service, SC_STATUS_PROCESS_INFO, (BYTE *)&status, sizeof(status), &size) &&
                   status.dwCurrentState == SERVICE_RUNNING && status.dwProcessId == pid;
            CloseServiceHandle(service);
        }
        CloseServiceHandle(manager);
    }
    return host;
}

HRESULT __cdecl irpcss_elevated_ticket(handle_t h, const GUID *clsid, DWORD caller_pid, DWORD server_pid)
{
    struct elevated_ticket *ticket, *cur;
    HANDLE token;
    unsigned int live = 0;
    HRESULT hr = S_OK;

    if (!caller_is_appinfo(h))
    {
        ERR("an elevated activation ticket was asked for by a client that is not AppInfo\n");
        return E_ACCESSDENIED;
    }
    if (!caller_pid || !server_pid || caller_pid == server_pid)
        return E_INVALIDARG;
    if (!(ticket = calloc(1, sizeof(*ticket))))
        return E_OUTOFMEMORY;
    ticket->clsid = *clsid;
    ticket->caller_pid = caller_pid;
    ticket->server_pid = server_pid;
    ticket->created = GetTickCount();

    /* RpcSs runs as Network Service: open both processes with AppInfo's token */
    if (RpcImpersonateClient(h) != RPC_S_OK)
    {
        free(ticket);
        return E_ACCESSDENIED;
    }
    ticket->caller = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, caller_pid);
    ticket->server = OpenProcess(SYNCHRONIZE, FALSE, server_pid);
    if (!ticket->caller || !ticket->server)
        hr = HRESULT_FROM_WIN32(GetLastError());
    else if (!OpenProcessToken(ticket->caller, TOKEN_QUERY, &token))
        hr = HRESULT_FROM_WIN32(GetLastError());
    else
    {
        if (!token_logon_id(token, &ticket->caller_logon))
            hr = HRESULT_FROM_WIN32(GetLastError());
        CloseHandle(token);
    }
    RpcRevertToSelf();

    EnterCriticalSection(&registered_classes_cs);
    tickets_purge();
    LIST_FOR_EACH_ENTRY(cur, &elevated_tickets, struct elevated_ticket, entry)
    {
        if (cur->caller_pid == caller_pid && !cur->fetched && !ticket_expired(cur))
            live++;
    }
    if (SUCCEEDED(hr) && live >= ELEVATED_TICKETS_PER_CALLER)
        hr = HRESULT_FROM_WIN32(ERROR_BUSY);
    if (SUCCEEDED(hr))
    {
        list_add_tail(&elevated_tickets, &ticket->entry);
        ticket = NULL;
    }
    LeaveCriticalSection(&registered_classes_cs);

    if (ticket)
    {
        if (ticket->caller) CloseHandle(ticket->caller);
        if (ticket->server) CloseHandle(ticket->server);
        free(ticket);
    }
    return hr;
}

HRESULT __cdecl irpcss_elevated_ticket_state(handle_t h, const GUID *clsid, DWORD server_pid)
{
    struct elevated_ticket *ticket;
    HRESULT hr = E_ABORT;

    if (!caller_is_appinfo(h))
        return E_ACCESSDENIED;

    EnterCriticalSection(&registered_classes_cs);
    LIST_FOR_EACH_ENTRY(ticket, &elevated_tickets, struct elevated_ticket, entry)
    {
        if (ticket->server_pid == server_pid && IsEqualGUID(&ticket->clsid, clsid))
        {
            if (ticket->fetched)
                hr = S_OK;
            else if (!ticket_expired(ticket))
                hr = S_FALSE;
            if (hr != S_FALSE)
                ticket_free(ticket);
            break;
        }
    }
    LeaveCriticalSection(&registered_classes_cs);
    return hr;
}

/* The pending ticket of the server that is registering clsid, or NULL. Under registered_classes_cs. */
static struct elevated_ticket *ticket_for_server(ULONG pid, const GUID *clsid)
{
    struct elevated_ticket *ticket;

    LIST_FOR_EACH_ENTRY(ticket, &elevated_tickets, struct elevated_ticket, entry)
    {
        if (ticket->server_pid == pid && IsEqualGUID(&ticket->clsid, clsid) && !ticket->fetched &&
            !ticket_expired(ticket))
            return ticket;
    }
    return NULL;
}

/* Whether this client is the one caller of the ticket, by its process and logon session */
static BOOL ticket_caller_matches(handle_t h, const struct elevated_ticket *ticket)
{
    HANDLE token;
    LUID logon;
    ULONG pid;
    BOOL match = FALSE;

    if (I_RpcBindingInqLocalClientPID(h, &pid) != RPC_S_OK || pid != ticket->caller_pid)
        return FALSE;
    if (RpcImpersonateClient(h) != RPC_S_OK)
        return FALSE;
    if (OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &token))
    {
        match = token_logon_id(token, &logon) && logon.LowPart == ticket->caller_logon.LowPart &&
                logon.HighPart == ticket->caller_logon.HighPart;
        CloseHandle(token);
    }
    RpcRevertToSelf();
    return match;
}
#endif

HRESULT __cdecl irpcss_server_register(handle_t h, const GUID *clsid, unsigned int flags,
        PMInterfacePointer object, unsigned int *cookie)
{
    struct registered_class *entry;
    static LONG next_cookie;

    if (!(entry = calloc(1, sizeof(*entry))))
        return E_OUTOFMEMORY;

    entry->clsid = *clsid;
    entry->single_use = !(flags & (REGCLS_MULTIPLEUSE | REGCLS_MULTI_SEPARATE | REGCLS_SURROGATE));
    if (!(entry->object = malloc(FIELD_OFFSET(MInterfacePointer, abData[object->ulCntData]))))
    {
        free(entry);
        return E_OUTOFMEMORY;
    }
    entry->object->ulCntData = object->ulCntData;
    memcpy(&entry->object->abData, object->abData, object->ulCntData);
    *cookie = entry->cookie = InterlockedIncrement(&next_cookie);
#ifdef __REACTOS__
    entry->pid = rpcss_caller_pid(h);
    entry->integrity = rpcss_caller_integrity(h);
    {
        ULONG pid;

        /* RpcSs runs as Network Service, so open the server process with its own token */
        if (I_RpcBindingInqLocalClientPID(h, &pid) == RPC_S_OK && RpcImpersonateClient(h) == RPC_S_OK)
        {
            entry->process = OpenProcess(SYNCHRONIZE, FALSE, pid);
            RpcRevertToSelf();
        }
    }
#endif

    EnterCriticalSection(&registered_classes_cs);
#ifdef __REACTOS__
    if ((entry->ticket = ticket_for_server(entry->pid, clsid)))
        entry->elevated = 1;
#endif
    list_add_tail(&registered_classes, &entry->entry);
    LeaveCriticalSection(&registered_classes_cs);

    return S_OK;
}

static void scm_revoke_class(struct registered_class *_class)
{
    list_remove(&_class->entry);
#ifdef __REACTOS__
    if (_class->process) CloseHandle(_class->process);
#endif
    free(_class->object);
    free(_class);
}

HRESULT __cdecl irpcss_server_revoke(handle_t h, unsigned int cookie)
{
    struct registered_class *cur;
#ifdef __REACTOS__
    ULONG pid = rpcss_caller_pid(h);
#endif

    EnterCriticalSection(&registered_classes_cs);

    LIST_FOR_EACH_ENTRY(cur, &registered_classes, struct registered_class, entry)
    {
#ifdef __REACTOS__
        /* only the registering process may revoke its class */
        if (cur->cookie == cookie && cur->pid == pid)
#else
        if (cur->cookie == cookie)
#endif
        {
            scm_revoke_class(cur);
            break;
        }
    }

    LeaveCriticalSection(&registered_classes_cs);

    return S_OK;
}

#ifdef __REACTOS__
/* A class registered by another integrity level is not handed out, as on Windows. The class of an
 * elevated activation never is: only irpcss_get_elevated_class_object reaches it. */
static BOOL class_visible(handle_t h, struct registered_class *cur, const GUID *clsid, DWORD integrity)
{
    return !memcmp(clsid, &cur->clsid, sizeof(*clsid)) && !cur->elevated &&
           rpcss_integrity_visible(cur->integrity, integrity);
}

/* The registration of the server whose ticket names this caller, once. An ordinary registration of
 * the same class, at any level, never answers an elevated activation. */
HRESULT __cdecl irpcss_get_elevated_class_object(handle_t h, const GUID *clsid, PMInterfacePointer *object)
{
    struct registered_class *cur;

    *object = NULL;
    EnterCriticalSection(&registered_classes_cs);
    LIST_FOR_EACH_ENTRY(cur, &registered_classes, struct registered_class, entry)
    {
        if (!cur->elevated || memcmp(clsid, &cur->clsid, sizeof(*clsid)) || !cur->ticket ||
            cur->ticket->fetched || ticket_expired(cur->ticket) || !ticket_caller_matches(h, cur->ticket))
            continue;
        *object = MIDL_user_allocate(FIELD_OFFSET(MInterfacePointer, abData[cur->object->ulCntData]));
        if (*object)
        {
            (*object)->ulCntData = cur->object->ulCntData;
            memcpy((*object)->abData, cur->object->abData, cur->object->ulCntData);
            cur->ticket->fetched = 1;
            cur->ticket = NULL;
            if (cur->single_use)
                scm_revoke_class(cur);
        }
        break;
    }
    LeaveCriticalSection(&registered_classes_cs);
    return *object ? S_OK : E_NOINTERFACE;
}
#endif

HRESULT __cdecl irpcss_get_class_object(handle_t h, const GUID *clsid,
        PMInterfacePointer *object)
{
    struct registered_class *cur;
#ifdef __REACTOS__
    struct registered_class *next;
    DWORD integrity = rpcss_caller_integrity(h);
#endif

    *object = NULL;

    EnterCriticalSection(&registered_classes_cs);

#ifdef __REACTOS__
    LIST_FOR_EACH_ENTRY_SAFE(cur, next, &registered_classes, struct registered_class, entry)
    {
        if (!memcmp(clsid, &cur->clsid, sizeof(*clsid)) && cur->process &&
            WaitForSingleObject(cur->process, 0) == WAIT_OBJECT_0)
            scm_revoke_class(cur);
    }
#endif

    LIST_FOR_EACH_ENTRY(cur, &registered_classes, struct registered_class, entry)
    {
#ifdef __REACTOS__
        if (class_visible(h, cur, clsid, integrity))
#else
        if (!memcmp(clsid, &cur->clsid, sizeof(*clsid)))
#endif
        {
            *object = MIDL_user_allocate(FIELD_OFFSET(MInterfacePointer, abData[cur->object->ulCntData]));
            if (*object)
            {
                (*object)->ulCntData = cur->object->ulCntData;
                memcpy((*object)->abData, cur->object->abData, cur->object->ulCntData);
            }

            if (cur->single_use)
                scm_revoke_class(cur);

            break;
        }
    }

    LeaveCriticalSection(&registered_classes_cs);

    return *object ? S_OK : E_NOINTERFACE;
}

HRESULT __cdecl irpcss_get_thread_seq_id(handle_t h, DWORD *id)
{
    static LONG thread_seq_id;
    *id = InterlockedIncrement(&thread_seq_id);
    return S_OK;
}

#ifdef __REACTOS__
static HKEY open_appid_key(const GUID *clsid, REGSAM view)
{
    WCHAR appid[39], path[MAX_PATH];
    DWORD type, size = sizeof(appid);
    HKEY key, result = NULL;

    swprintf(path, ARRAY_SIZE(path),
             L"Software\\Classes\\CLSID\\{%08lX-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X}",
             clsid->Data1, clsid->Data2, clsid->Data3, clsid->Data4[0], clsid->Data4[1], clsid->Data4[2],
             clsid->Data4[3], clsid->Data4[4], clsid->Data4[5], clsid->Data4[6], clsid->Data4[7]);
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, path, 0, KEY_READ | view, &key))
        return NULL;
    if (!RegQueryValueExW(key, L"AppID", NULL, &type, (BYTE *)appid, &size) && type == REG_SZ)
    {
        appid[ARRAY_SIZE(appid) - 1] = 0;
        swprintf(path, ARRAY_SIZE(path), L"Software\\Classes\\AppID\\%s", appid);
        if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, path, 0, KEY_READ | view, &result))
            result = NULL;
    }
    RegCloseKey(key);
    return result;
}

HRESULT __cdecl irpcss_start_local_service(handle_t h, const GUID *clsid)
{
    static const REGSAM views[] = { 0, KEY_WOW64_32KEY };
    WCHAR service[257], *params = NULL;
    SC_HANDLE manager, handle;
    SERVICE_STATUS status;
    RPC_STATUS rpc_status;
    DWORD type, size, error = ERROR_SUCCESS, i;
    BOOL running = FALSE;
    HKEY key = NULL;

    for (i = 0; i < ARRAY_SIZE(views) && !key; i++)
    {
        if (!(key = open_appid_key(clsid, views[i])))
            continue;
        size = sizeof(service) - sizeof(WCHAR);
        if (RegQueryValueExW(key, L"LocalService", NULL, &type, (BYTE *)service, &size) || type != REG_SZ)
        {
            RegCloseKey(key);
            key = NULL;
        }
    }
    if (!key)
        return REGDB_E_CLASSNOTREG;
    service[size / sizeof(WCHAR)] = 0;

    if (!RegQueryValueExW(key, L"ServiceParameters", NULL, &type, NULL, &size) && type == REG_SZ && size &&
        (params = calloc(1, size + sizeof(WCHAR))))
    {
        if (RegQueryValueExW(key, L"ServiceParameters", NULL, &type, (BYTE *)params, &size) || !params[0])
        {
            free(params);
            params = NULL;
        }
    }
    RegCloseKey(key);

    TRACE("starting service %s for %s\n", debugstr_w(service), debugstr_guid(clsid));

    /* A service that is already running or starting needs nothing; rpcss may read its state */
    if ((manager = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT)))
    {
        if ((handle = OpenServiceW(manager, service, SERVICE_QUERY_STATUS)))
        {
            running = QueryServiceStatus(handle, &status) && status.dwCurrentState != SERVICE_STOPPED;
            CloseServiceHandle(handle);
        }
        CloseServiceHandle(manager);
    }

    /* rpcss runs as NetworkService, which a service's default DACL does not let start it:
     * start it with the rights of the client that activates the class */
    if (!running && (rpc_status = RpcImpersonateClient(h)) != RPC_S_OK)
    {
        error = rpc_status;
    }
    else if (!running)
    {
        if ((manager = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT)))
        {
            if ((handle = OpenServiceW(manager, service, SERVICE_START)))
            {
                if (!StartServiceW(handle, params ? 1 : 0, params ? (const WCHAR **)&params : NULL))
                    error = GetLastError();
                CloseServiceHandle(handle);
            }
            else
            {
                error = GetLastError();
            }
            CloseServiceHandle(manager);
        }
        else
        {
            error = GetLastError();
        }
        RpcRevertToSelf();
    }
    free(params);

    if (error == ERROR_SERVICE_ALREADY_RUNNING)
        error = ERROR_SUCCESS;
    if (error)
        WARN("service %s for %s failed to start, error %lu\n", debugstr_w(service), debugstr_guid(clsid), error);
    return HRESULT_FROM_WIN32(error);
}
#endif

#ifdef __REACTOS__
/* As on Windows, low integrity processes reach the COM endpoints; the class table
 * and the ROT keep each integrity level apart */
static PSECURITY_DESCRIPTOR rpcss_low_label_sd(void)
{
    static SID_IDENTIFIER_AUTHORITY label_authority = {SECURITY_MANDATORY_LABEL_AUTHORITY};
    static struct
    {
        SECURITY_DESCRIPTOR sd;
        BYTE acl[sizeof(ACL) + sizeof(SYSTEM_MANDATORY_LABEL_ACE) + SECURITY_MAX_SID_SIZE];
    } low;
    PSID sid;
    BOOL ok;

    if (!AllocateAndInitializeSid(&label_authority, 1, SECURITY_MANDATORY_LOW_RID, 0, 0, 0, 0, 0, 0, 0, &sid))
        return NULL;
    ok = InitializeSecurityDescriptor(&low.sd, SECURITY_DESCRIPTOR_REVISION) &&
         InitializeAcl((PACL)low.acl, sizeof(low.acl), ACL_REVISION) &&
         AddMandatoryAce((PACL)low.acl, ACL_REVISION, 0, SYSTEM_MANDATORY_LABEL_NO_WRITE_UP, sid) &&
         SetSecurityDescriptorSacl(&low.sd, TRUE, (PACL)low.acl, FALSE);
    FreeSid(sid);
    if (!ok)
        WINE_ERR("low label failed, error %lu\n", GetLastError());
    return ok ? &low.sd : NULL;
}
#endif

#ifdef __REACTOS__
/* Offer the endpoint mapper on its own well-known port, once the transport
 * that carries it exists.
 *
 * This service is up before the network is. Asked for ncacn_ip_tcp at that
 * point, the runtime answers RPC_S_CANT_CREATE_ENDPOINT, which is not a
 * refusal of the port but a statement that there is nothing yet to open it
 * on: the same request succeeds a moment later, which is why an ordinary
 * program can bind a TCP endpoint of its own long after boot. So the first
 * answer is not taken as the final one.
 *
 * The runtime's answer covers both families at once: it is RPC_S_OK as soon
 * as one of them is bound, and once the endpoint is registered asking again
 * opens nothing. The IPv6 stack can come up after the IPv4 one, so an answer
 * taken while only IPv4 can bind would leave [::]:135 closed for good. So the
 * port is not asked for until both families can bind, and only once the
 * bound is nearly spent is IPv4 alone accepted.
 *
 * A port genuinely unavailable, held by something else, is a different
 * answer and is reported once and left alone. The machine keeps a working
 * endpoint mapper over named pipes and local RPC either way, which is why
 * none of this is allowed to stop the service from starting.
 */
static BOOL RPCSS_FamilyCanBind(int Family)
{
    struct sockaddr_storage Address;
    int Length;
    SOCKET Sock;
    BOOL Bound;

    Sock = socket(Family, SOCK_STREAM, IPPROTO_TCP);
    if (Sock == INVALID_SOCKET)
        return FALSE;

    ZeroMemory(&Address, sizeof(Address));
    Address.ss_family = (ADDRESS_FAMILY)Family;
    if (Family == AF_INET6)
    {
        DWORD V6Only = 1;
        setsockopt(Sock, IPPROTO_IPV6, IPV6_V6ONLY, (const char *)&V6Only, sizeof(V6Only));
        Length = sizeof(struct sockaddr_in6);
    }
    else
    {
        Length = sizeof(struct sockaddr_in);
    }

    /* Port 0: whether this family can take a listener at all, not whether
       135 itself is free */
    Bound = (bind(Sock, (struct sockaddr *)&Address, Length) == 0);
    closesocket(Sock);
    return Bound;
}

static DWORD WINAPI RPCSS_TcpEndpointThread(LPVOID Unused)
{
    static unsigned short protseq[] = L"ncacn_ip_tcp";
    static unsigned short endpoint[] = L"135";
    const unsigned int Tries = 120, Ipv4AloneFrom = Tries - 10;
    unsigned int Try;
    WSADATA Wsa;
    BOOL Probe;

    Probe = (WSAStartup(MAKEWORD(2, 2), &Wsa) == 0);

    for (Try = 0; Try < Tries; ++Try)
    {
        RPC_STATUS status;

        if (Probe && Try < Ipv4AloneFrom && !RPCSS_FamilyCanBind(AF_INET6))
        {
            Sleep(1000);
            continue;
        }

        status = RpcServerUseProtseqEpW(protseq,
                RPC_C_PROTSEQ_MAX_REQS_DEFAULT, endpoint, NULL);

        if (status == RPC_S_OK)
        {
            if (Try >= Ipv4AloneFrom)
                WINE_ERR("the endpoint mapper is on %s for IPv4; IPv6 never became available\n",
                         wine_dbgstr_w(endpoint));
            WINE_TRACE("the endpoint mapper is on %s after %u attempt(s)\n",
                       wine_dbgstr_w(endpoint), Try + 1);
            break;
        }

        if (status != RPC_S_CANT_CREATE_ENDPOINT)
        {
            WINE_ERR("the endpoint mapper cannot have %s: %ld\n",
                     wine_dbgstr_w(endpoint), status);
            break;
        }

        Sleep(1000);
    }

    if (Try == Tries)
        WINE_ERR("the endpoint mapper never came up on %s\n",
                 wine_dbgstr_w(endpoint));
    if (Probe)
        WSACleanup();
    return 0;
}
#endif

static RPC_STATUS RPCSS_Initialize(void)
{
    static unsigned short irot_protseq[] = IROT_PROTSEQ;
    static unsigned short irot_endpoint[] = IROT_ENDPOINT;
    static unsigned short epm_protseq[] = L"ncacn_np";
    static unsigned short epm_endpoint[] = L"\\pipe\\epmapper";
    static unsigned short epm_protseq_lrpc[] = L"ncalrpc";
    static unsigned short epm_endpoint_lrpc[] = L"epmapper";
    static unsigned short irpcss_protseq[] = IRPCSS_PROTSEQ;
    static unsigned short irpcss_endpoint[] = IRPCSS_ENDPOINT;
    static const struct protseq_map
    {
        unsigned short *protseq;
        unsigned short *endpoint;
    } protseqs[] =
    {
        { epm_protseq, epm_endpoint },
        { epm_protseq_lrpc, epm_endpoint_lrpc },
        { irot_protseq, irot_endpoint },
        { irpcss_protseq, irpcss_endpoint },
    };
    RPC_IF_HANDLE ifspecs[] =
    {
        epm_v3_0_s_ifspec,
        Irot_v0_2_s_ifspec,
        Irpcss_v0_0_s_ifspec,
    };
    RPC_STATUS status;
    int i, j;
#ifdef __REACTOS__
    PSECURITY_DESCRIPTOR low_sd = rpcss_low_label_sd();
#endif

    WINE_TRACE("\n");

    for (i = 0, j = 0; i < ARRAY_SIZE(ifspecs); ++i, j = i)
    {
#ifdef __REACTOS__
        /* The endpoint mapper must stay reachable from other machines; the private interfaces must not */
        status = RpcServerRegisterIf3(ifspecs[i], NULL, NULL,
                ifspecs[i] == epm_v3_0_s_ifspec ? 0 : RPC_IF_ALLOW_LOCAL_ONLY,
                RPC_C_LISTEN_MAX_CALLS_DEFAULT, (UINT)-1, NULL, NULL);
#else
        status = RpcServerRegisterIf(ifspecs[i], NULL, NULL);
#endif
        if (status != RPC_S_OK)
            goto fail;
    }

    for (i = 0; i < ARRAY_SIZE(protseqs); ++i)
    {
#ifdef __REACTOS__
        status = RpcServerUseProtseqEpW(protseqs[i].protseq, RPC_C_PROTSEQ_MAX_REQS_DEFAULT, protseqs[i].endpoint,
                protseqs[i].endpoint == irpcss_endpoint || protseqs[i].endpoint == irot_endpoint ? low_sd : NULL);
#else
        status = RpcServerUseProtseqEpW(protseqs[i].protseq, RPC_C_PROTSEQ_MAX_REQS_DEFAULT,
                protseqs[i].endpoint, NULL);
#endif
        if (status != RPC_S_OK)
            goto fail;
    }

    status = RpcServerListen(1, RPC_C_LISTEN_MAX_CALLS_DEFAULT, TRUE);
    if (status != RPC_S_OK)
        goto fail;

#ifdef __REACTOS__
    /* Started after the server is listening, because a protocol sequence
     * added later joins a server that is already up, and because nothing
     * below this point should wait on the network. */
    {
        HANDLE Thread = CreateThread(NULL, 0, RPCSS_TcpEndpointThread, NULL, 0, NULL);

        if (Thread)
            CloseHandle(Thread);
        else
            WINE_ERR("no thread for the endpoint mapper's TCP port: %lu\n", GetLastError());
    }
#endif

    return RPC_S_OK;

fail:
    for (i = 0; i < j; ++i)
        RpcServerUnregisterIf(ifspecs[i], NULL, FALSE);

    return status;
}

static DWORD WINAPI service_handler( DWORD ctrl, DWORD event_type, LPVOID event_data, LPVOID context )
{
    SERVICE_STATUS status;

    status.dwServiceType             = SERVICE_WIN32;
#ifdef __REACTOS__
    status.dwControlsAccepted        = 0;
#else
    status.dwControlsAccepted        = SERVICE_ACCEPT_STOP;
#endif
    status.dwWin32ExitCode           = 0;
    status.dwServiceSpecificExitCode = 0;
    status.dwCheckPoint              = 0;
    status.dwWaitHint                = 0;

    switch (ctrl)
    {
    case SERVICE_CONTROL_STOP:
    case SERVICE_CONTROL_SHUTDOWN:
        TRACE( "shutting down\n" );
        RpcMgmtStopServerListening( NULL );
        RpcServerUnregisterIf( epm_v3_0_s_ifspec, NULL, TRUE );
        RpcServerUnregisterIf( Irot_v0_2_s_ifspec, NULL, TRUE );
        status.dwCurrentState = SERVICE_STOP_PENDING;
        status.dwControlsAccepted = 0;
        SetServiceStatus( service_handle, &status );
        SetEvent( exit_event );
        return NO_ERROR;
    default:
        FIXME( "got service ctrl %lx\n", ctrl );
        status.dwCurrentState = SERVICE_RUNNING;
        SetServiceStatus( service_handle, &status );
        return NO_ERROR;
    }
}

#ifdef __REACTOS__
extern VOID DoRpcSsSetupConfiguration(VOID);
#endif

static void WINAPI ServiceMain( DWORD argc, LPWSTR *argv )
{
    SERVICE_STATUS status;
    RPC_STATUS ret;

    TRACE( "starting service\n" );

    if ((ret = RPCSS_Initialize()))
    {
        WARN("Failed to initialize rpc interfaces, status %ld.\n", ret);
        return;
    }

    exit_event = CreateEventW( NULL, TRUE, FALSE, NULL );

    service_handle = RegisterServiceCtrlHandlerExW( rpcssW, service_handler, NULL );
    if (!service_handle) return;

    status.dwServiceType             = SERVICE_WIN32;
    status.dwCurrentState            = SERVICE_RUNNING;
#ifdef __REACTOS__
    status.dwControlsAccepted        = 0;
#else
    status.dwControlsAccepted        = SERVICE_ACCEPT_STOP;
#endif
    status.dwWin32ExitCode           = 0;
    status.dwServiceSpecificExitCode = 0;
    status.dwCheckPoint              = 0;
#ifdef __REACTOS__
    status.dwWaitHint                = 0;
#else
    status.dwWaitHint                = 10000;
#endif
    SetServiceStatus( service_handle, &status );

#ifdef __REACTOS__
    DoRpcSsSetupConfiguration();
#endif

    WaitForSingleObject( exit_event, INFINITE );

    status.dwCurrentState     = SERVICE_STOPPED;
    status.dwControlsAccepted = 0;
    SetServiceStatus( service_handle, &status );
    TRACE( "service stopped\n" );
}

int __cdecl wmain( int argc, WCHAR *argv[] )
{
    static const SERVICE_TABLE_ENTRYW service_table[] =
    {
        { rpcssW, ServiceMain },
        { NULL, NULL }
    };

    StartServiceCtrlDispatcherW( service_table );
    return 0;
}
