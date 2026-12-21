/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Channel logs (Applications and Services Logs): a publisher and an
 *              Operational channel registered the way a manifest install does, events
 *              written through ETW (EventWrite), read back with EvtQuery/EvtSubscribe
 * COPYRIGHT:   Copyright 2026 LeewayOpenSoftware
 *
 * Needs an administrator (it writes WINEVT\Channels and WINEVT\Publishers) and a
 * running EventLog service; it skips otherwise. The registration is removed at the
 * end; the service keeps hosting the channel log until it restarts, as on Windows.
 */

#include <apitest.h>
#include <windows.h>
#include <winevt.h>
#include <evntprov.h>
#include <stdio.h>
#include <sddl.h>

#define WINEVT          L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\WINEVT"
#define PUBLISHER_NAME  L"Orosi-Test-WevtapiChannel"
#define PUBLISHER_GUID  L"{6f1b3a52-0b7e-4c2b-9a51-3c1f0e5d7a01}"
#define CHANNEL         PUBLISHER_NAME L"/Operational"
#define CHANNEL_FILE    PUBLISHER_NAME L"%4Operational.evtx"
#define CLASSIC_KEY     L"SYSTEM\\CurrentControlSet\\Services\\EventLog\\Application"
#define HOSTILE1        L"CON"
#define HOSTILE2        L"Orosi-Test/../evil"

static const GUID PublisherGuid = { 0x6f1b3a52, 0x0b7e, 0x4c2b, { 0x9a, 0x51, 0x3c, 0x1f, 0x0e, 0x5d, 0x7a, 0x01 } };

enum { VALUE_SYSTEM = 8, VALUE_APPLICATION = 9, VALUE_OPERATIONAL = 16 };

static BOOL set_dword(HKEY key, const WCHAR *name, DWORD value)
{
    return !RegSetValueExW(key, name, 0, REG_DWORD, (BYTE *)&value, sizeof(value));
}

static BOOL set_string(HKEY key, const WCHAR *name, const WCHAR *value)
{
    return !RegSetValueExW(key, name, 0, REG_SZ, (BYTE *)value, (lstrlenW(value) + 1) * sizeof(WCHAR));
}

static BOOL register_channel(const WCHAR *name, DWORD enabled)
{
    WCHAR path[512];
    HKEY key;
    BOOL ret;

    swprintf(path, ARRAYSIZE(path), WINEVT L"\\Channels\\%s", name);
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, path, 0, NULL, 0, KEY_ALL_ACCESS, NULL, &key, NULL))
        return FALSE;
    ret = set_dword(key, L"Enabled", enabled) && set_dword(key, L"Type", 1 /* Operational */) &&
         set_string(key, L"OwningPublisher", PUBLISHER_GUID) && set_dword(key, L"Isolation", 0);
    RegCloseKey(key);
    return ret;
}

static BOOL add_reference(HKEY refs, DWORD index, const WCHAR *channel, DWORD value)
{
    WCHAR sub[16];
    HKEY key;
    BOOL ret;

    swprintf(sub, ARRAYSIZE(sub), L"%lu", index);
    if (RegCreateKeyExW(refs, sub, 0, NULL, 0, KEY_ALL_ACCESS, NULL, &key, NULL))
        return FALSE;
    ret = set_string(key, NULL, channel) && set_dword(key, L"Id", value) && set_dword(key, L"Flags", 0);
    RegCloseKey(key);
    return ret;
}

static BOOL register_publisher(void)
{
    HKEY key, refs;
    BOOL ret;

    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, WINEVT L"\\Publishers\\" PUBLISHER_GUID, 0, NULL, 0,
                        KEY_ALL_ACCESS, NULL, &key, NULL))
        return FALSE;
    ret = set_string(key, NULL, PUBLISHER_NAME) &&
         !RegCreateKeyExW(key, L"ChannelReferences", 0, NULL, 0, KEY_ALL_ACCESS, NULL, &refs, NULL);
    if (ret)
    {
        ret = add_reference(refs, 0, CHANNEL, VALUE_OPERATIONAL) &&
             add_reference(refs, 1, L"Application", VALUE_APPLICATION) &&
             add_reference(refs, 2, L"System", VALUE_SYSTEM) &&
             set_dword(refs, L"Count", 3);
        RegCloseKey(refs);
    }
    RegCloseKey(key);
    return ret;
}

static void unregister_all(void)
{
    RegDeleteTreeW(HKEY_LOCAL_MACHINE, WINEVT L"\\Publishers\\" PUBLISHER_GUID);
    RegDeleteKeyW(HKEY_LOCAL_MACHINE, WINEVT L"\\Publishers\\" PUBLISHER_GUID);
    RegDeleteKeyW(HKEY_LOCAL_MACHINE, WINEVT L"\\Channels\\" CHANNEL);
    RegDeleteKeyW(HKEY_LOCAL_MACHINE, WINEVT L"\\Channels\\" HOSTILE1);
    RegDeleteKeyW(HKEY_LOCAL_MACHINE, WINEVT L"\\Channels\\" HOSTILE2);
}

static WCHAR *render_xml(EVT_HANDLE event)
{
    DWORD used = 0, count = 0;
    WCHAR *xml;

    EvtRender(NULL, event, EvtRenderEventXml, 0, NULL, &used, &count);
    if (!used || !(xml = HeapAlloc(GetProcessHeap(), 0, used)))
        return NULL;
    if (!EvtRender(NULL, event, EvtRenderEventXml, used, xml, &used, &count))
    {
        HeapFree(GetProcessHeap(), 0, xml);
        return NULL;
    }
    return xml;
}

/* The newest event of a channel whose XML holds every needle, looking at the last few */
static BOOL find_event(const WCHAR *channel, const WCHAR *needle1, const WCHAR *needle2)
{
    EVT_HANDLE query, events[16];
    DWORD returned = 0, i;
    BOOL found = FALSE;
    WCHAR *xml;

    query = EvtQuery(NULL, channel, L"*", EvtQueryChannelPath | EvtQueryReverseDirection);
    if (!query)
        return FALSE;
    if (EvtNext(query, ARRAYSIZE(events), events, 1000, 0, &returned))
    {
        for (i = 0; i < returned; i++)
        {
            if (!found && (xml = render_xml(events[i])))
            {
                found = wcsstr(xml, needle1) && (!needle2 || wcsstr(xml, needle2));
                if (found)
                    trace("%ls: %ls\n", channel, xml);
                HeapFree(GetProcessHeap(), 0, xml);
            }
            EvtClose(events[i]);
        }
    }
    EvtClose(query);
    return found;
}

static BOOL write_event(REGHANDLE reg, USHORT id, UCHAR channel, UCHAR level, const WCHAR *text)
{
    EVENT_DESCRIPTOR desc;
    EVENT_DATA_DESCRIPTOR data;

    EventDescCreate(&desc, id, 0, channel, level, 0, 0, 0);
    EventDataDescCreate(&data, text, (lstrlenW(text) + 1) * sizeof(WCHAR));
    return EventWrite(reg, &desc, 1, &data) == ERROR_SUCCESS;
}

/* Opcode, version, keywords and the activity ids survive the channel store */
static void test_transfer(REGHANDLE reg)
{
    static const GUID activity = { 0x1c0ffee0, 0x1234, 0x4abc, { 0x8d, 0xef, 0x01, 0x23, 0x45, 0x67, 0x89, 0xab } };
    static const GUID related = { 0x2c0ffee0, 0x5678, 0x4abc, { 0x8d, 0xef, 0x01, 0x23, 0x45, 0x67, 0x89, 0xab } };
    EVENT_DESCRIPTOR desc;
    EVENT_DATA_DESCRIPTOR data;
    WCHAR tag[64];
    DWORD start;
    BOOL found = FALSE;

    swprintf(tag, ARRAYSIZE(tag), L"transfer event %lu", GetTickCount());
    EventDescCreate(&desc, 1005, 2, VALUE_OPERATIONAL, 4, 7, 1, 0x8000000000000010ULL);
    EventDataDescCreate(&data, tag, (lstrlenW(tag) + 1) * sizeof(WCHAR));
    ok(EventWriteTransfer(reg, &desc, &activity, &related, 1, &data) == ERROR_SUCCESS, "EventWriteTransfer failed\n");
    for (start = GetTickCount(); !found && GetTickCount() - start < 10000; Sleep(250))
        found = find_event(CHANNEL, tag, L">1005<");
    ok(found, "EvtQuery(%ls) did not return event 1005\n", CHANNEL);
    ok(find_event(CHANNEL, tag, L"<Version>2</Version>"), "event 1005 lost its version\n");
    ok(find_event(CHANNEL, tag, L"<Opcode>1</Opcode>"), "event 1005 lost its opcode\n");
    ok(find_event(CHANNEL, tag, L"<Keywords>0x8000000000000010</Keywords>"), "event 1005 lost its keywords\n");
    ok(find_event(CHANNEL, tag, L"ActivityID='{1C0FFEE0-1234-4ABC-8DEF-0123456789AB}'"), "event 1005 lost its activity id\n");
    ok(find_event(CHANNEL, tag, L"<Execution ProcessID='"), "event 1005 has no execution element\n");
    ok(!find_event(CHANNEL, tag, L"<Binary>"), "event 1005 shows the store's own fields as data\n");
}

static EVT_HANDLE subscribe(const WCHAR *channel, HANDLE signal)
{
    EVT_HANDLE sub = EvtSubscribe(NULL, signal, channel, L"*", NULL, NULL, NULL, EvtSubscribeToFutureEvents);
    ok(sub != NULL, "EvtSubscribe(%ls) failed: %lu\n", channel, GetLastError());
    return sub;
}

/* Pulls a subscription until an event with the needle arrives, up to the timeout */
static BOOL subscription_sees(EVT_HANDLE sub, HANDLE signal, const WCHAR *needle, DWORD timeout)
{
    DWORD start = GetTickCount(), returned, i;
    EVT_HANDLE events[8];
    BOOL found = FALSE;
    WCHAR *xml;

    while (!found && GetTickCount() - start < timeout)
    {
        WaitForSingleObject(signal, 500);
        while (!found && EvtNext(sub, ARRAYSIZE(events), events, 0, 0, &returned))
        {
            for (i = 0; i < returned; i++)
            {
                if (!found && (xml = render_xml(events[i])))
                {
                    found = wcsstr(xml, needle) != NULL;
                    HeapFree(GetProcessHeap(), 0, xml);
                }
                EvtClose(events[i]);
            }
        }
    }
    return found;
}

static void test_enum(void)
{
    WCHAR name[256], prev[256] = L"";
    BOOL channel = FALSE, application = FALSE, system = FALSE, security = FALSE, hostile = FALSE, sorted = TRUE;
    BOOL parameters = FALSE;
    EVT_HANDLE chenum;
    DWORD used;

    chenum = EvtOpenChannelEnum(NULL, 0);
    ok(chenum != NULL, "EvtOpenChannelEnum failed: %lu\n", GetLastError());
    if (!chenum) return;
    while (EvtNextChannelPath(chenum, ARRAYSIZE(name), name, &used))
    {
        if (prev[0] && lstrcmpiW(prev, name) >= 0) sorted = FALSE;
        lstrcpyW(prev, name);
        if (!lstrcmpiW(name, CHANNEL)) channel = TRUE;
        if (!lstrcmpiW(name, L"Application")) application = TRUE;
        if (!lstrcmpiW(name, L"System")) system = TRUE;
        if (!lstrcmpiW(name, L"Security")) security = TRUE;
        if (!lstrcmpiW(name, HOSTILE2)) hostile = TRUE;
        if (!lstrcmpiW(name, L"Parameters")) parameters = TRUE;
    }
    ok(GetLastError() == ERROR_NO_MORE_ITEMS, "enum ended with %lu\n", GetLastError());
    ok(channel && application && system && security, "listed: channel %d application %d system %d security %d\n",
       channel, application, system, security);
    ok(hostile, "a rejected channel name stays enumerated\n");
    ok(sorted, "channel names are not sorted and unique\n");
    ok(!parameters, "the EventLog service's Parameters key is listed as a channel\n");
    EvtClose(chenum);
    SetLastError(0xdeadbeef);
    chenum = EvtOpenChannelConfig(NULL, L"Parameters", 0);
    ok(chenum == NULL && GetLastError() == ERROR_EVT_CHANNEL_NOT_FOUND,
       "Parameters: handle %p, error %lu\n", chenum, GetLastError());
    if (chenum) EvtClose(chenum);
}

static void test_config(void)
{
    BYTE buffer[1024];
    EVT_VARIANT *v = (EVT_VARIANT *)buffer;
    EVT_HANDLE config;
    DWORD used;

    config = EvtOpenChannelConfig(NULL, CHANNEL, 0);
    ok(config != NULL, "EvtOpenChannelConfig failed: %lu\n", GetLastError());
    if (!config) return;
    ok(EvtGetChannelConfigProperty(config, EvtChannelConfigClassicEventlog, 0, sizeof(buffer), v, &used) &&
       !v->BooleanVal, "ClassicEventlog should be FALSE\n");
    ok(EvtGetChannelConfigProperty(config, EvtChannelConfigType, 0, sizeof(buffer), v, &used) &&
       v->UInt32Val == 1 /* EvtChannelTypeOperational */, "Type %u\n", v->UInt32Val);
    ok(EvtGetChannelConfigProperty(config, EvtChannelConfigEnabled, 0, sizeof(buffer), v, &used) &&
       v->BooleanVal, "Enabled should be TRUE\n");
    ok(EvtGetChannelConfigProperty(config, EvtChannelConfigOwningPublisher, 0, sizeof(buffer), v, &used) &&
       !lstrcmpiW(v->StringVal, PUBLISHER_GUID), "OwningPublisher %ls\n", v->StringVal);
    ok(EvtGetChannelConfigProperty(config, EvtChannelLoggingConfigLogFilePath, 0, sizeof(buffer), v, &used) &&
       wcsstr(v->StringVal, L"\\winevt\\Logs\\" CHANNEL_FILE), "LogFilePath %ls\n", v->StringVal);
    ok(GetFileAttributesW(v->StringVal) != INVALID_FILE_ATTRIBUTES, "channel log file %ls missing\n", v->StringVal);
    EvtClose(config);
}

static BOOL set_bool_(EVT_HANDLE config, EVT_CHANNEL_CONFIG_PROPERTY_ID id, BOOL value)
{
    EVT_VARIANT v = {0};

    v.Type = EvtVarTypeBoolean;
    v.BooleanVal = value;
    return EvtSetChannelConfigProperty(config, id, 0, &v);
}

static BOOL get_value_(EVT_HANDLE config, EVT_CHANNEL_CONFIG_PROPERTY_ID id, ULONGLONG *out)
{
    BYTE buffer[256];
    EVT_VARIANT *v = (EVT_VARIANT *)buffer;
    DWORD used;

    if (!EvtGetChannelConfigProperty(config, id, 0, sizeof(buffer), v, &used))
        return FALSE;
    *out = v->Type == EvtVarTypeBoolean ? v->BooleanVal : v->Type == EvtVarTypeUInt64 ? v->UInt64Val : v->UInt32Val;
    return TRUE;
}

static BOOL set_string_(EVT_HANDLE config, EVT_CHANNEL_CONFIG_PROPERTY_ID id, PCWSTR value)
{
    EVT_VARIANT v = {0};

    v.Type = EvtVarTypeString;
    v.StringVal = value;
    return EvtSetChannelConfigProperty(config, id, 0, &v);
}

static BOOL set_uint32_(EVT_HANDLE config, EVT_CHANNEL_CONFIG_PROPERTY_ID id, DWORD value)
{
    EVT_VARIANT v = {0};

    v.Type = EvtVarTypeUInt32;
    v.UInt32Val = value;
    return EvtSetChannelConfigProperty(config, id, 0, &v);
}

/* One value on a fresh Application handle: the set succeeds, the save fails with 87 and writes nothing */
static void check_save_refused_(PCWSTR what, EVT_CHANNEL_CONFIG_PROPERTY_ID id, const EVT_VARIANT *value)
{
    WCHAR before[1024], after[1024];
    DWORD bytes;
    EVT_HANDLE config;
    BOOL ret;

    bytes = sizeof(before);
    if (RegGetValueW(HKEY_LOCAL_MACHINE, CLASSIC_KEY, L"File", RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ | RRF_NOEXPAND, NULL, before, &bytes))
        before[0] = 0;
    config = EvtOpenChannelConfig(NULL, L"Application", 0);
    ok(config != NULL, "%ls: open Application failed: %lu\n", what, GetLastError());
    if (!config) return;
    ok(EvtSetChannelConfigProperty(config, id, 0, (EVT_VARIANT *)value), "%ls: set failed: %lu\n", what, GetLastError());
    SetLastError(0xdeadbeef);
    ret = EvtSaveChannelConfig(config, 0);
    ok(!ret && GetLastError() == ERROR_INVALID_PARAMETER, "%ls: save %d, error %lu\n", what, ret, GetLastError());
    EvtClose(config);
    bytes = sizeof(after);
    if (RegGetValueW(HKEY_LOCAL_MACHINE, CLASSIC_KEY, L"File", RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ | RRF_NOEXPAND, NULL, after, &bytes))
        after[0] = 0;
    ok(!wcscmp(before, after), "%ls: File changed from %ls to %ls\n", what, before, after);
}

static void test_classic_refusals(void)
{
    EVT_VARIANT v = {0};

    v.Type = EvtVarTypeBoolean;
    v.BooleanVal = TRUE;
    check_save_refused_(L"Enabled true", EvtChannelConfigEnabled, &v);
    v.BooleanVal = FALSE;
    check_save_refused_(L"Enabled false", EvtChannelConfigEnabled, &v);
    memset(&v, 0, sizeof(v));
    v.Type = EvtVarTypeUInt32;
    v.UInt32Val = 1;
    check_save_refused_(L"Isolation 1", EvtChannelConfigIsolation, &v);
    memset(&v, 0, sizeof(v));
    v.Type = EvtVarTypeString;
    v.StringVal = L"not an sddl";
    check_save_refused_(L"bad SDDL", EvtChannelConfigAccess, &v);
    v.StringVal = L"";
    check_save_refused_(L"empty SDDL", EvtChannelConfigAccess, &v);
    /* stricter than Win11, which stores any string: a SYSTEM service opens this file */
    v.StringVal = L"relative.evtx";
    check_save_refused_(L"relative path", EvtChannelLoggingConfigLogFilePath, &v);
    v.StringVal = L"\\\\host\\share\\x.evtx";
    check_save_refused_(L"UNC path", EvtChannelLoggingConfigLogFilePath, &v);
    v.StringVal = L"C:\\Windows\\..\\x.evtx";
    check_save_refused_(L"dot-dot path", EvtChannelLoggingConfigLogFilePath, &v);
    v.StringVal = L"";
    check_save_refused_(L"empty path", EvtChannelLoggingConfigLogFilePath, &v);
    /* the service expands the stored path itself: caller variables and devices are refused */
    v.StringVal = L"%TEMP%\\x.evtx";
    check_save_refused_(L"caller variable", EvtChannelLoggingConfigLogFilePath, &v);
    v.StringVal = L"%SystemRoot%\\System32\\winevt\\Logs\\x%.evtx";
    check_save_refused_(L"unclosed variable", EvtChannelLoggingConfigLogFilePath, &v);
    v.StringVal = L"C:\\Windows\\NUL";
    check_save_refused_(L"device NUL", EvtChannelLoggingConfigLogFilePath, &v);
    v.StringVal = L"C:\\com1.evtx";
    check_save_refused_(L"device COM1 with extension", EvtChannelLoggingConfigLogFilePath, &v);
    v.StringVal = L"C:\\aux\\x.evtx";
    check_save_refused_(L"device AUX as directory", EvtChannelLoggingConfigLogFilePath, &v);
}

/* Access and LogFilePath of a classic log: saved to CustomSD and File, read back, then restored */
static void test_classic_access_file(void)
{
    static const WCHAR sddl[] = L"O:BAG:SYD:(A;;0xf0007;;;SY)(A;;0x7;;;BA)(A;;0x3;;;BO)(A;;0x5;;;SO)(A;;0x1;;;IU)(A;;0x1;;;WD)";
    static const WCHAR file[] = L"%SystemRoot%\\System32\\winevt\\Logs\\OrosiTestMoved.evtx";
    WCHAR old_sd[2048], old_file[MAX_PATH], data[2048];
    BYTE buffer[4096];
    EVT_VARIANT *v = (EVT_VARIANT *)buffer;
    BOOL had_sd;
    DWORD bytes, used;
    EVT_HANDLE config;

    bytes = sizeof(old_sd);
    had_sd = !RegGetValueW(HKEY_LOCAL_MACHINE, CLASSIC_KEY, L"CustomSD", RRF_RT_REG_SZ, NULL, old_sd, &bytes);
    bytes = sizeof(old_file);
    if (RegGetValueW(HKEY_LOCAL_MACHINE, CLASSIC_KEY, L"File", RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ | RRF_NOEXPAND, NULL, old_file, &bytes))
    {
        skip("Application has no File value\n");
        return;
    }

    config = EvtOpenChannelConfig(NULL, L"Application", 0);
    ok(config != NULL, "open Application failed: %lu\n", GetLastError());
    if (!config) return;
    ok(set_string_(config, EvtChannelConfigAccess, sddl), "set Access: %lu\n", GetLastError());
    ok(set_string_(config, EvtChannelLoggingConfigLogFilePath, file), "set LogFilePath: %lu\n", GetLastError());
    ok(EvtSaveChannelConfig(config, 0), "save Access and LogFilePath: %lu\n", GetLastError());
    EvtClose(config);

    bytes = sizeof(data);
    ok(!RegGetValueW(HKEY_LOCAL_MACHINE, CLASSIC_KEY, L"CustomSD", RRF_RT_REG_SZ, NULL, data, &bytes) && !wcscmp(data, sddl),
       "registry CustomSD %ls\n", data);
    bytes = sizeof(data);
    ok(!RegGetValueW(HKEY_LOCAL_MACHINE, CLASSIC_KEY, L"File", RRF_RT_REG_EXPAND_SZ | RRF_NOEXPAND, NULL, data, &bytes) && !wcscmp(data, file),
       "registry File %ls\n", data);
    config = EvtOpenChannelConfig(NULL, L"Application", 0);
    ok(config != NULL, "reopen Application failed: %lu\n", GetLastError());
    if (!config) return;
    ok(EvtGetChannelConfigProperty(config, EvtChannelConfigAccess, 0, sizeof(buffer), v, &used) &&
       v->Type == EvtVarTypeString && !wcscmp(v->StringVal, sddl), "Access read back: %lu\n", GetLastError());
    ok(EvtGetChannelConfigProperty(config, EvtChannelLoggingConfigLogFilePath, 0, sizeof(buffer), v, &used) &&
       v->Type == EvtVarTypeString && !wcscmp(v->StringVal, file), "LogFilePath read back unexpanded: %ls\n",
       v->Type == EvtVarTypeString ? v->StringVal : L"?");
    ok(EvtGetChannelConfigProperty(config, EvtChannelConfigIsolation, 0, sizeof(buffer), v, &used) &&
       v->Type == EvtVarTypeUInt32 && v->UInt32Val == 0, "Isolation of Application: %lu\n", GetLastError());

    /* restore */
    ok(set_string_(config, EvtChannelLoggingConfigLogFilePath, old_file), "restore LogFilePath: %lu\n", GetLastError());
    if (had_sd)
        ok(set_string_(config, EvtChannelConfigAccess, old_sd), "restore Access: %lu\n", GetLastError());
    ok(EvtSaveChannelConfig(config, 0), "save the restore: %lu\n", GetLastError());
    EvtClose(config);
    if (!had_sd)
        RegDeleteKeyValueW(HKEY_LOCAL_MACHINE, CLASSIC_KEY, L"CustomSD");
}

/* A WINEVT channel: Isolation and Access go to its Channels key; an isolation past Custom is refused at save */
static void test_winevt_access_isolation(void)
{
    static const WCHAR sddl[] = L"O:BAG:SYD:(A;;0xf0007;;;SY)(A;;0x7;;;BA)(A;;0x1;;;IU)";
    WCHAR path[512], data[1024];
    DWORD value, bytes;
    EVT_HANDLE config;
    BOOL ret;

    swprintf(path, ARRAYSIZE(path), WINEVT L"\\Channels\\%s", CHANNEL);
    config = EvtOpenChannelConfig(NULL, CHANNEL, 0);
    ok(config != NULL, "EvtOpenChannelConfig failed: %lu\n", GetLastError());
    if (!config) return;
    ok(set_uint32_(config, EvtChannelConfigIsolation, 3), "set Isolation 3: %lu\n", GetLastError());
    SetLastError(0xdeadbeef);
    ret = EvtSaveChannelConfig(config, 0);
    ok(!ret && GetLastError() == ERROR_INVALID_PARAMETER, "save Isolation 3: %d, error %lu\n", ret, GetLastError());
    EvtClose(config);

    config = EvtOpenChannelConfig(NULL, CHANNEL, 0);
    ok(config != NULL, "reopen failed: %lu\n", GetLastError());
    if (!config) return;
    ok(set_uint32_(config, EvtChannelConfigIsolation, 1), "set Isolation 1: %lu\n", GetLastError());
    ok(set_string_(config, EvtChannelConfigAccess, sddl), "set Access: %lu\n", GetLastError());
    ok(EvtSaveChannelConfig(config, 0), "save: %lu\n", GetLastError());
    EvtClose(config);
    bytes = sizeof(value);
    ok(!RegGetValueW(HKEY_LOCAL_MACHINE, path, L"Isolation", RRF_RT_REG_DWORD, NULL, &value, &bytes) && value == 1,
       "registry Isolation %lu\n", value);
    bytes = sizeof(data);
    ok(!RegGetValueW(HKEY_LOCAL_MACHINE, path, L"ChannelAccess", RRF_RT_REG_SZ, NULL, data, &bytes) && !wcscmp(data, sddl),
       "registry ChannelAccess %ls\n", data);
    RegDeleteKeyValueW(HKEY_LOCAL_MACHINE, path, L"Isolation");
    RegDeleteKeyValueW(HKEY_LOCAL_MACHINE, path, L"ChannelAccess");
}

/* Log properties as the Event Viewer writes them: size, retention, auto-backup and enabled, read back after a reopen and in the registry */
static void test_config_write(void)
{
    EVT_VARIANT size = {0};
    WCHAR path[512];
    EVT_HANDLE config;
    ULONGLONG value;
    DWORD data, bytes;
    BOOL ret;

    config = EvtOpenChannelConfig(NULL, CHANNEL, 0);
    ok(config != NULL, "EvtOpenChannelConfig failed: %lu\n", GetLastError());
    if (!config) return;
    size.Type = EvtVarTypeUInt64;
    size.UInt64Val = 0x200000;
    ok(EvtSetChannelConfigProperty(config, EvtChannelLoggingConfigMaxSize, 0, &size), "set MaxSize: %lu\n", GetLastError());
    ok(set_bool_(config, EvtChannelLoggingConfigRetention, TRUE), "set Retention: %lu\n", GetLastError());
    ok(set_bool_(config, EvtChannelLoggingConfigAutoBackup, TRUE), "set AutoBackup: %lu\n", GetLastError());
    ok(set_bool_(config, EvtChannelConfigEnabled, FALSE), "set Enabled: %lu\n", GetLastError());
    SetLastError(0xdeadbeef);
    ret = set_bool_(config, EvtChannelLoggingConfigMaxSize, TRUE);
    ok(!ret && GetLastError() == ERROR_INVALID_PARAMETER, "a Boolean MaxSize: %d, error %lu\n", ret, GetLastError());
    ok(EvtSaveChannelConfig(config, 0), "EvtSaveChannelConfig failed: %lu\n", GetLastError());
    EvtClose(config);

    config = EvtOpenChannelConfig(NULL, CHANNEL, 0);
    ok(config != NULL, "reopen failed: %lu\n", GetLastError());
    if (!config) return;
    ok(get_value_(config, EvtChannelLoggingConfigMaxSize, &value) && value == 0x200000, "MaxSize %I64u\n", value);
    ok(get_value_(config, EvtChannelLoggingConfigRetention, &value) && value == 1, "Retention %I64u\n", value);
    ok(get_value_(config, EvtChannelLoggingConfigAutoBackup, &value) && value == 1, "AutoBackup %I64u\n", value);
    ok(get_value_(config, EvtChannelConfigEnabled, &value) && value == 0, "Enabled %I64u\n", value);

    /* the registry holds what the service reads */
    swprintf(path, ARRAYSIZE(path), WINEVT L"\\Channels\\%s", CHANNEL);
    bytes = sizeof(data);
    ok(!RegGetValueW(HKEY_LOCAL_MACHINE, path, L"Enabled", RRF_RT_REG_DWORD, NULL, &data, &bytes) && data == 0, "registry Enabled %lu\n", data);
    bytes = sizeof(data);
    ok(!RegGetValueW(HKEY_LOCAL_MACHINE, path, L"AutoBackupLogFiles", RRF_RT_REG_DWORD, NULL, &data, &bytes) && data == 1, "registry AutoBackupLogFiles %lu\n", data);
    bytes = sizeof(data);
    ok(!RegGetValueW(HKEY_LOCAL_MACHINE, path, L"MaxSize", RRF_RT_REG_DWORD, NULL, &data, &bytes) && data == 0x200000, "registry MaxSize %#lx\n", data);

    /* a classic log: Enabled and Isolation are accepted by the set and refused (87) by the save, as on Win11 */
    EvtClose(config);
    test_classic_refusals();

    /* Put the test channel back as the other checks expect it: the service hosts a channel only while it is enabled */
    config = EvtOpenChannelConfig(NULL, CHANNEL, 0);
    ok(config != NULL, "reopen to restore failed: %lu\n", GetLastError());
    if (config)
    {
        size.UInt64Val = 1052672;
        ok(EvtSetChannelConfigProperty(config, EvtChannelLoggingConfigMaxSize, 0, &size), "restore MaxSize: %lu\n", GetLastError());
        ok(set_bool_(config, EvtChannelLoggingConfigRetention, FALSE), "restore Retention: %lu\n", GetLastError());
        ok(set_bool_(config, EvtChannelLoggingConfigAutoBackup, FALSE), "restore AutoBackup: %lu\n", GetLastError());
        ok(set_bool_(config, EvtChannelConfigEnabled, TRUE), "restore Enabled: %lu\n", GetLastError());
        ok(EvtSaveChannelConfig(config, 0), "save the restore: %lu\n", GetLastError());
        EvtClose(config);
        for (data = GetTickCount(); GetTickCount() - data < 20000; Sleep(250))
        {
            EVT_HANDLE q = EvtQuery(NULL, CHANNEL, L"*", EvtQueryChannelPath);
            if (q) { EvtClose(q); break; }
        }
        ok(GetTickCount() - data < 20000, "the service hosts the channel again\n");
    }
}

static void test_hostile(void)
{
    EVT_HANDLE query;

    query = EvtQuery(NULL, HOSTILE1, L"*", EvtQueryChannelPath);
    ok(!query && GetLastError() == ERROR_EVT_CHANNEL_NOT_FOUND, "%ls: %p, error %lu\n", HOSTILE1, query, GetLastError());
    if (query) EvtClose(query);
    query = EvtQuery(NULL, HOSTILE2, L"*", EvtQueryChannelPath);
    ok(!query && GetLastError() == ERROR_EVT_CHANNEL_NOT_FOUND, "%ls: %p, error %lu\n", HOSTILE2, query, GetLastError());
    if (query) EvtClose(query);
}

/* C1: the live registry watch turns write access to WINEVT into log-file creation, so as on
 * Win11 only Administrators, SYSTEM, TrustedInstaller (and CREATOR OWNER) may write there */
static void test_acl(PCWSTR sub)
{
    const DWORD writes = KEY_SET_VALUE | KEY_CREATE_SUB_KEY | KEY_CREATE_LINK | DELETE | WRITE_DAC |
                         WRITE_OWNER | GENERIC_WRITE | GENERIC_ALL;
    WCHAR path[256];
    BYTE buffer[4096];
    DWORD size = sizeof(buffer), i;
    PSECURITY_DESCRIPTOR sd = (PSECURITY_DESCRIPTOR)buffer;
    BOOL present, defaulted;
    PACL dacl = NULL;
    HKEY key;
    LONG err;

    swprintf(path, ARRAYSIZE(path), L"%s", sub);
    err = RegOpenKeyExW(HKEY_LOCAL_MACHINE, path, 0, READ_CONTROL, &key);
    ok(err == ERROR_SUCCESS, "%ls: open %ld\n", sub, err);
    if (err)
        return;
    err = RegGetKeySecurity(key, DACL_SECURITY_INFORMATION, sd, &size);
    RegCloseKey(key);
    ok(err == ERROR_SUCCESS, "%ls: security %ld\n", sub, err);
    if (err || !GetSecurityDescriptorDacl(sd, &present, &dacl, &defaulted))
        return;
    ok(present && dacl != NULL, "%ls: no DACL (everyone may write)\n", sub);
    if (!present || !dacl)
        return;
    for (i = 0; i < dacl->AceCount; i++)
    {
        ACCESS_ALLOWED_ACE *ace;
        PSID sid;
        PWSTR text = NULL;
        BOOL trusted;

        if (!GetAce(dacl, i, (PVOID *)&ace) || ace->Header.AceType != ACCESS_ALLOWED_ACE_TYPE ||
            (ace->Header.AceFlags & INHERIT_ONLY_ACE) || !(ace->Mask & writes))
            continue;
        sid = (PSID)&ace->SidStart;
        ConvertSidToStringSidW(sid, &text);
        trusted = IsWellKnownSid(sid, WinBuiltinAdministratorsSid) || IsWellKnownSid(sid, WinLocalSystemSid) ||
                  IsWellKnownSid(sid, WinCreatorOwnerSid) ||
                  (text && !wcscmp(text, L"S-1-5-80-956008885-3418522649-1831038044-1853292631-2271478464"));
        ok(trusted, "%ls: %ls may write (mask 0x%lx)\n", sub, text ? text : L"?", ace->Mask);
        if (text) LocalFree(text);
    }
}

static BOOL write_event_keyword(REGHANDLE reg, USHORT id, UCHAR level, ULONGLONG keyword, const WCHAR *text)
{
    EVENT_DESCRIPTOR desc;
    EVENT_DATA_DESCRIPTOR data;

    EventDescCreate(&desc, id, 0, VALUE_OPERATIONAL, level, 0, 0, keyword);
    EventDataDescCreate(&data, text, (lstrlenW(text) + 1) * sizeof(WCHAR));
    return EventWrite(reg, &desc, 1, &data) == ERROR_SUCCESS;
}

/* The channel's Level and Keywords (wevtutil sl /l /k) decide which events are stored */
static void test_level_keywords(REGHANDLE reg, const WCHAR *text)
{
    ULONGLONG keywords = 0x10;
    HKEY key;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, WINEVT L"\\Channels\\" CHANNEL, 0, KEY_SET_VALUE, &key))
    {
        skip("cannot open the channel key\n");
        return;
    }
    set_dword(key, L"Level", 3);
    RegSetValueExW(key, L"Keywords", 0, REG_QWORD, (BYTE *)&keywords, sizeof(keywords));
    Sleep(3000); /* the service rescans after a quiet 500 ms */

    write_event_keyword(reg, 1011, 4, 0x10, text);  /* level above the limit */
    write_event_keyword(reg, 1012, 3, 0x10, text);  /* at the limit */
    write_event_keyword(reg, 1013, 2, 0x20, text);  /* keyword outside the mask */
    write_event_keyword(reg, 1014, 2, 0x30, text);  /* keyword intersects */
    write_event_keyword(reg, 1015, 2, 0, text);     /* no keyword always passes */
    Sleep(3000);
    ok(!find_event(CHANNEL, text, L">1011<"), "an event above the channel Level was stored\n");
    ok(find_event(CHANNEL, text, L">1012<"), "an event at the channel Level was dropped\n");
    ok(!find_event(CHANNEL, text, L">1013<"), "an event outside the channel Keywords was stored\n");
    ok(find_event(CHANNEL, text, L">1014<"), "an event inside the channel Keywords was dropped\n");
    ok(find_event(CHANNEL, text, L">1015<"), "an event without a keyword was dropped\n");

    RegDeleteValueW(key, L"Level");
    RegDeleteValueW(key, L"Keywords");
    RegCloseKey(key);
    Sleep(3000);
    write_event_keyword(reg, 1016, 5, 0x40, text);
    Sleep(3000);
    ok(find_event(CHANNEL, text, L">1016<"), "an event was dropped after the limits were removed\n");
}

START_TEST(Channel)
{
    HANDLE signals[3];
    EVT_HANDLE subs[3], query = NULL;
    REGHANDLE reg = 0;
    WCHAR text[64];
    DWORD start, i;
    HKEY key;

    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, WINEVT L"\\Channels", 0, NULL, 0, KEY_ALL_ACCESS, NULL, &key, NULL))
    {
        skip("cannot write WINEVT\\Channels (not an administrator?)\n");
        return;
    }
    RegCloseKey(key);
    /* the registry ACL is what stops a non-admin from changing a log's file or access */
    test_acl(WINEVT L"\\Channels");
    test_acl(WINEVT L"\\Publishers");
    test_acl(L"SYSTEM\\CurrentControlSet\\Services\\EventLog");
    test_acl(CLASSIC_KEY);
    test_acl(L"SYSTEM\\CurrentControlSet\\Services\\EventLog\\System");
    test_acl(L"SYSTEM\\CurrentControlSet\\Services\\EventLog\\Security");

    unregister_all();
    ok(register_channel(CHANNEL, 1), "cannot register the channel\n");
    ok(register_channel(HOSTILE1, 1) && register_channel(HOSTILE2, 1), "cannot register the hostile channels\n");
    ok(register_publisher(), "cannot register the publisher\n");

    /* the service picks the registration up live: no restart */
    for (start = GetTickCount(); GetTickCount() - start < 20000; Sleep(250))
    {
        if ((query = EvtQuery(NULL, CHANNEL, L"*", EvtQueryChannelPath)))
            break;
    }
    ok(query != NULL, "the channel was not hosted within 20 s: %lu\n", GetLastError());
    if (!query)
        goto done;
    EvtClose(query);
    trace("channel hosted after %lu ms\n", GetTickCount() - start);

    ok(EventRegister(&PublisherGuid, NULL, NULL, &reg) == ERROR_SUCCESS, "EventRegister failed\n");
    for (start = GetTickCount(); GetTickCount() - start < 20000 && !EventProviderEnabled(reg, 4, 0); Sleep(250))
        ;
    ok(EventProviderEnabled(reg, 4, 0), "the service did not enable the publisher\n");

    test_enum();
    test_config();
    test_config_write();
    test_classic_access_file();
    test_winevt_access_isolation();
    test_hostile();

    for (i = 0; i < 3; i++)
        signals[i] = CreateEventW(NULL, FALSE, FALSE, NULL);
    subs[0] = subscribe(CHANNEL, signals[0]);
    subs[1] = subscribe(L"Application", signals[1]);
    subs[2] = subscribe(L"System", signals[2]);

    swprintf(text, ARRAYSIZE(text), L"channel event %lu", GetTickCount());
    ok(write_event(reg, 1001, VALUE_OPERATIONAL, 4, text), "EventWrite(Operational) failed\n");
    ok(write_event(reg, 1002, VALUE_APPLICATION, 3, text), "EventWrite(Application) failed\n");
    ok(write_event(reg, 1003, VALUE_SYSTEM, 2, text), "EventWrite(System) failed\n");

    ok(subs[0] && subscription_sees(subs[0], signals[0], text, 10000), "EvtSubscribe(%ls) got no live event\n", CHANNEL);
    ok(subs[1] && subscription_sees(subs[1], signals[1], text, 10000), "EvtSubscribe(Application) got no live event\n");
    ok(subs[2] && subscription_sees(subs[2], signals[2], text, 10000), "EvtSubscribe(System) got no live event\n");

    ok(find_event(CHANNEL, text, L">1001<"), "EvtQuery(%ls) did not return event 1001\n", CHANNEL);
    ok(find_event(CHANNEL, L"<Channel>" CHANNEL L"</Channel>", L"Name='" PUBLISHER_NAME),
       "rendered channel event lacks its channel or provider\n");
    ok(find_event(L"Application", text, L">1002<"), "EvtQuery(Application) did not return event 1002\n");
    ok(find_event(L"Application", text, L"<Level>3</Level>"), "Application event level is not warning\n");
    ok(find_event(L"System", text, L">1003<"), "EvtQuery(System) did not return event 1003\n");
    test_transfer(reg);

    test_level_keywords(reg, text);

    /* a disabled channel stays queryable but receives nothing */
    if (!RegOpenKeyExW(HKEY_LOCAL_MACHINE, WINEVT L"\\Channels\\" CHANNEL, 0, KEY_SET_VALUE, &key))
    {
        set_dword(key, L"Enabled", 0);
        RegCloseKey(key);
    }
    Sleep(3000);
    write_event(reg, 1004, VALUE_OPERATIONAL, 4, text);
    Sleep(3000);
    ok(!find_event(CHANNEL, L">1004<", NULL), "a disabled channel received an event\n");
    query = EvtQuery(NULL, CHANNEL, L"*", EvtQueryChannelPath);
    ok(query != NULL, "a disabled channel is not queryable: %lu\n", GetLastError());
    if (query) EvtClose(query);

    for (i = 0; i < 3; i++)
    {
        if (subs[i]) EvtClose(subs[i]);
        CloseHandle(signals[i]);
    }

done:
    if (reg) EventUnregister(reg);
    unregister_all();
}
