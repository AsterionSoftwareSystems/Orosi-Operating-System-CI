/*
 * PROJECT:     Orosi Task Scheduler service
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Task history: events of the Microsoft-Windows-TaskScheduler provider for its Operational channel
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 *
 * The Event Log service hosts the channel (WINEVT\Channels\Microsoft-Windows-TaskScheduler/Operational,
 * disabled by default as on Windows); these are the events Task Scheduler's History tab lists.
 * Ids, tasks, opcodes and data fields follow the Windows 11 provider.
 */

#include <stdarg.h>
#include "windef.h"
#include "winbase.h"
#include "sddl.h"
#include "evntprov.h"
#include "objbase.h"
#include "rpc.h"
#include "wine/debug.h"

#include "schedsvc_private.h"

WINE_DEFAULT_DEBUG_CHANNEL(schedsvc);

/* {DE7B24EA-73C8-4A09-985D-5BDADCFA9017} Microsoft-Windows-TaskScheduler */
static const GUID task_scheduler_provider = { 0xde7b24ea, 0x73c8, 0x4a09, { 0x98, 0x5d, 0x5b, 0xda, 0xdc, 0xfa, 0x90, 0x17 } };
static REGHANDLE provider;

#define CHANNEL_OPERATIONAL 16
#define LEVEL_INFORMATION   4
#define OPCODE_INFO         0
#define OPCODE_START        1
#define OPCODE_STOP         2
#define KEYWORD_OPERATIONAL 0x8000000000000000ULL

void events_start(void)
{
    if (EventRegister(&task_scheduler_provider, NULL, NULL, &provider) != ERROR_SUCCESS) provider = 0;
}

void events_stop(void)
{
    if (provider) EventUnregister(provider);
    provider = 0;
}

static BOOL wanted(void)
{
    return provider != 0;
}

static void guid_text(const GUID *g, WCHAR *out)
{
    StringFromGUID2(g, out, 39);
}

static void string_data(EVENT_DATA_DESCRIPTOR *d, const WCHAR *s)
{
    if (!s) s = L"";
    EventDataDescCreate(d, s, (ULONG)((wcslen(s) + 1) * sizeof(WCHAR)));
}

static void write(USHORT id, UCHAR opcode, const GUID *activity, ULONG count, EVENT_DATA_DESCRIPTOR *data)
{
    EVENT_DESCRIPTOR desc;

    EventDescCreate(&desc, id, 0, CHANNEL_OPERATIONAL, LEVEL_INFORMATION, id, opcode, KEYWORD_OPERATIONAL);
    if (EventWriteTransfer(provider, &desc, activity, NULL, count, data) != ERROR_SUCCESS) WARN("event %u not written\n", id);
}

static const WCHAR *task_name(const WCHAR *path, WCHAR *buf, size_t cch)
{
    if (!path) path = L"";
    if (*path == '\\') return path;
    if (wcslen(path) + 2 > cch) return path;
    buf[0] = '\\';
    wcscpy(buf + 1, path);
    return buf;
}

static void token_user_name(HANDLE token, WCHAR *out, DWORD cch)
{
    BYTE buf[SECURITY_MAX_SID_SIZE + sizeof(TOKEN_USER)];
    WCHAR name[256], domain[256];
    DWORD n = ARRAY_SIZE(name), dn = ARRAY_SIZE(domain), got;
    SID_NAME_USE use;

    out[0] = 0;
    if (!token || !GetTokenInformation(token, TokenUser, buf, sizeof(buf), &got)) return;
    if (!LookupAccountSidW(NULL, ((TOKEN_USER *)buf)->User.Sid, name, &n, domain, &dn, &use)) return;
    if (*domain && wcslen(domain) + wcslen(name) + 2 <= cch) swprintf(out, cch, L"%s\\%s", domain, name);
    else if (wcslen(name) < cch) wcscpy(out, name);
}

static void account_name(const WCHAR *sid_text, WCHAR *out, DWORD cch)
{
    WCHAR name[256], domain[256];
    DWORD n = ARRAY_SIZE(name), dn = ARRAY_SIZE(domain);
    SID_NAME_USE use;
    PSID sid = NULL;
    HANDLE token = NULL;

    out[0] = 0;
    if (sid_text)
    {
        if (ConvertStringSidToSidW(sid_text, &sid))
        {
            if (LookupAccountSidW(NULL, sid, name, &n, domain, &dn, &use))
            {
                if (*domain && wcslen(domain) + wcslen(name) + 2 <= cch) swprintf(out, cch, L"%s\\%s", domain, name);
                else if (wcslen(name) < cch) wcscpy(out, name);
            }
            LocalFree(sid);
        }
        if (!*out && wcslen(sid_text) < cch) wcscpy(out, sid_text);
        return;
    }
    if (RpcImpersonateClient(NULL) != RPC_S_OK) return;
    if (OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &token))
    {
        token_user_name(token, out, cch);
        CloseHandle(token);
    }
    RpcRevertToSelf();
}

void event_task_registered(const WCHAR *path, const WCHAR *user, BOOL updated)
{
    EVENT_DATA_DESCRIPTOR d[2];
    WCHAR buf[MAX_PATH + 2];

    WCHAR name[520];

    if (!wanted()) return;
    account_name(user, name, ARRAY_SIZE(name));
    string_data(&d[0], task_name(path, buf, ARRAY_SIZE(buf)));
    string_data(&d[1], name);
    write(updated ? 140 : 106, OPCODE_INFO, NULL, 2, d);
}

void event_task_deleted(const WCHAR *path, const WCHAR *user)
{
    EVENT_DATA_DESCRIPTOR d[2];
    WCHAR buf[MAX_PATH + 2];

    WCHAR name[520];

    if (!wanted()) return;
    account_name(user, name, ARRAY_SIZE(name));
    string_data(&d[0], task_name(path, buf, ARRAY_SIZE(buf)));
    string_data(&d[1], name);
    write(141, OPCODE_INFO, NULL, 2, d);
}

void event_task_triggered(const WCHAR *path, const GUID *instance, BOOL by_user, HANDLE token)
{
    EVENT_DATA_DESCRIPTOR d[3];
    WCHAR buf[MAX_PATH + 2], user[520], id[39];

    if (!wanted()) return;
    guid_text(instance, id);
    string_data(&d[0], task_name(path, buf, ARRAY_SIZE(buf)));
    string_data(&d[1], id);
    if (!by_user)
    {
        write(107, OPCODE_INFO, instance, 2, d);
        return;
    }
    token_user_name(token, user, ARRAY_SIZE(user));
    string_data(&d[2], user);
    write(110, OPCODE_INFO, instance, 3, d);
}

void event_task_started(const WCHAR *path, const GUID *instance, HANDLE token, BOOL completed)
{
    EVENT_DATA_DESCRIPTOR d[3];
    WCHAR buf[MAX_PATH + 2], user[520], id[39];

    if (!wanted()) return;
    token_user_name(token, user, ARRAY_SIZE(user));
    guid_text(instance, id);
    string_data(&d[0], task_name(path, buf, ARRAY_SIZE(buf)));
    string_data(&d[1], user);
    string_data(&d[2], id);
    write(completed ? 102 : 100, completed ? OPCODE_STOP : OPCODE_START, instance, 3, d);
}

void event_action_started(const WCHAR *path, const GUID *instance, const WCHAR *image, DWORD pid)
{
    EVENT_DATA_DESCRIPTOR d[4];
    WCHAR buf[MAX_PATH + 2], id[39], process[16], priority[16], engine[16];

    if (!wanted()) return;
    guid_text(instance, id);
    swprintf(process, ARRAY_SIZE(process), L"%lu", pid);
    swprintf(priority, ARRAY_SIZE(priority), L"%lu", 0UL);
    swprintf(engine, ARRAY_SIZE(engine), L"%lu", GetCurrentProcessId());
    string_data(&d[0], task_name(path, buf, ARRAY_SIZE(buf)));
    string_data(&d[1], image);
    string_data(&d[2], process);
    string_data(&d[3], priority);
    write(129, OPCODE_INFO, instance, 4, d);
    string_data(&d[1], image);
    string_data(&d[2], id);
    string_data(&d[3], engine);
    write(200, OPCODE_START, instance, 4, d);
}

void event_action_completed(const WCHAR *path, const GUID *instance, const WCHAR *image, DWORD result)
{
    EVENT_DATA_DESCRIPTOR d[5];
    WCHAR buf[MAX_PATH + 2], id[39], code[16], engine[16];

    if (!wanted()) return;
    guid_text(instance, id);
    swprintf(code, ARRAY_SIZE(code), L"%lu", result);
    swprintf(engine, ARRAY_SIZE(engine), L"%lu", GetCurrentProcessId());
    string_data(&d[0], task_name(path, buf, ARRAY_SIZE(buf)));
    string_data(&d[1], id);
    string_data(&d[2], image);
    string_data(&d[3], code);
    string_data(&d[4], engine);
    write(201, OPCODE_STOP, instance, 5, d);
}
