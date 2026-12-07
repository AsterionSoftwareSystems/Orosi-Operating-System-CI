/*
 * PROJECT:     Orosi API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Manifest publisher metadata, event metadata and EvtFormatMessage
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 *
 * Registers the test provider Orosi-Test-Evt4 (wevtapi_evt4prov.dll, next to this test: a
 * compiled manifest and a message table) under WINEVT\Publishers, reports two events from it
 * to the Application log and formats them. Needs an administrator; removes the registration.
 */

#include <apitest.h>
#include <windows.h>
#include <winevt.h>
#include <stdio.h>

#define PROVIDER L"Orosi-Test-Evt4"
#define PROVIDER_GUID L"{E0C9D55A-6A4F-4C3E-9E0B-0B1C8A7E4D41}"
#define PUBLISHERS L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\WINEVT\\Publishers"

static const GUID provider_guid = { 0xe0c9d55a, 0x6a4f, 0x4c3e, { 0x9e, 0x0b, 0x0b, 0x1c, 0x8a, 0x7e, 0x4d, 0x41 } };
static WCHAR dll_path[MAX_PATH];

static BOOL register_provider(void)
{
    WCHAR *slash;
    HKEY key;
    LONG err;

    GetModuleFileNameW(NULL, dll_path, MAX_PATH);
    if ((slash = wcsrchr(dll_path, '\\'))) slash[1] = 0;
    wcscat(dll_path, L"wevtapi_evt4prov.dll");
    if (GetFileAttributesW(dll_path) == INVALID_FILE_ATTRIBUTES)
    {
        skip("%S is missing\n", dll_path);
        return FALSE;
    }
    err = RegCreateKeyExW(HKEY_LOCAL_MACHINE, PUBLISHERS L"\\" PROVIDER_GUID, 0, NULL, 0, KEY_WRITE, NULL, &key, NULL);
    if (err == ERROR_ACCESS_DENIED)
    {
        skip("registering a publisher needs an administrator\n");
        return FALSE;
    }
    ok(err == ERROR_SUCCESS, "RegCreateKeyExW: %ld\n", err);
    if (err) return FALSE;
    RegSetValueExW(key, NULL, 0, REG_SZ, (const BYTE *)PROVIDER, sizeof(PROVIDER));
    RegSetValueExW(key, L"ResourceFileName", 0, REG_SZ, (const BYTE *)dll_path, (wcslen(dll_path) + 1) * sizeof(WCHAR));
    RegSetValueExW(key, L"MessageFileName", 0, REG_SZ, (const BYTE *)dll_path, (wcslen(dll_path) + 1) * sizeof(WCHAR));
    RegCloseKey(key);
    return TRUE;
}

static void unregister_provider(void)
{
    RegDeleteKeyW(HKEY_LOCAL_MACHINE, PUBLISHERS L"\\" PROVIDER_GUID);
}

static EVT_VARIANT *get_publisher_property(EVT_HANDLE pub, EVT_PUBLISHER_METADATA_PROPERTY_ID id, BYTE *buffer, DWORD size)
{
    DWORD used = 0;
    BOOL ret = EvtGetPublisherMetadataProperty(pub, id, 0, size, (EVT_VARIANT *)buffer, &used);
    ok(ret, "property %u: error %lu\n", id, GetLastError());
    return ret ? (EVT_VARIANT *)buffer : NULL;
}

static EVT_VARIANT *get_array_property(EVT_HANDLE array, DWORD id, DWORD index, BYTE *buffer, DWORD size)
{
    DWORD used = 0;
    BOOL ret = EvtGetObjectArrayProperty(array, id, index, 0, size, (EVT_VARIANT *)buffer, &used);
    ok(ret, "array property %lu[%lu]: error %lu\n", id, index, GetLastError());
    return ret ? (EVT_VARIANT *)buffer : NULL;
}

static void check_array(EVT_HANDLE pub, EVT_PUBLISHER_METADATA_PROPERTY_ID array_id, DWORD expected_size,
                        DWORD name_id, DWORD value_id, DWORD index, const WCHAR *name, ULONGLONG value)
{
    BYTE buffer[512], item[512];
    EVT_VARIANT *v = get_publisher_property(pub, array_id, buffer, sizeof(buffer)), *p;
    DWORD size = 0;

    if (!v) return;
    ok(v->Type == EvtVarTypeEvtHandle, "array %u type %lu\n", array_id, v->Type);
    ok(EvtGetObjectArraySize(v->EvtHandleVal, &size) && size == expected_size, "array %u size %lu\n", array_id, size);
    if ((p = get_array_property(v->EvtHandleVal, name_id, index, item, sizeof(item))))
        ok(p->Type == EvtVarTypeString && !wcscmp(p->StringVal, name), "array %u name %S, expected %S\n", array_id,
           p->Type == EvtVarTypeString ? p->StringVal : L"(not a string)", name);
    if ((p = get_array_property(v->EvtHandleVal, value_id, index, item, sizeof(item))))
        ok((p->Type == EvtVarTypeHexInt64 ? p->UInt64Val : p->UInt32Val) == value, "array %u value mismatch\n", array_id);
    EvtClose(v->EvtHandleVal);
}

static void test_publisher_properties(EVT_HANDLE pub)
{
    BYTE buffer[1024];
    EVT_VARIANT *v;

    if ((v = get_publisher_property(pub, EvtPublisherMetadataPublisherGuid, buffer, sizeof(buffer))))
        ok(v->Type == EvtVarTypeGuid && IsEqualGUID(v->GuidVal, &provider_guid), "publisher GUID\n");
    if ((v = get_publisher_property(pub, EvtPublisherMetadataMessageFilePath, buffer, sizeof(buffer))))
        ok(v->Type == EvtVarTypeString && !lstrcmpiW(v->StringVal, dll_path), "message file %S\n",
           v->Type == EvtVarTypeString ? v->StringVal : L"(null)");
    if ((v = get_publisher_property(pub, EvtPublisherMetadataPublisherMessageID, buffer, sizeof(buffer))))
        ok(v->Type == EvtVarTypeUInt32 && v->UInt32Val == 0x90000001, "publisher message id %#x\n", v->UInt32Val);

    check_array(pub, EvtPublisherMetadataLevels, 2, EvtPublisherMetadataLevelName, EvtPublisherMetadataLevelValue,
                0, L"Error", 2);
    check_array(pub, EvtPublisherMetadataTasks, 2, EvtPublisherMetadataTaskName, EvtPublisherMetadataTaskValue,
                1, L"Probe Task", 2);
    check_array(pub, EvtPublisherMetadataOpcodes, 3, EvtPublisherMetadataOpcodeName, EvtPublisherMetadataOpcodeValue,
                2, L"Probe Opcode", 10 << 16 | 2);
    check_array(pub, EvtPublisherMetadataKeywords, 2, EvtPublisherMetadataKeywordName,
                EvtPublisherMetadataKeywordValue, 1, L"Beta Keyword", 2);
    check_array(pub, EvtPublisherMetadataChannelReferences, 1, EvtPublisherMetadataChannelReferencePath,
                EvtPublisherMetadataChannelReferenceID, 0, L"Orosi-Test-Evt4/Operational", 16);
}

static void test_event_metadata(EVT_HANDLE pub)
{
    static const DWORD ids[] = { 100, 200, 300 }, messages[] = { 0xB0000064, 0xB00000C8, 0xFFFFFFFF };
    EVT_HANDLE en, md;
    BYTE buffer[256];
    EVT_VARIANT *v = (EVT_VARIANT *)buffer;
    DWORD used, n = 0;

    en = EvtOpenEventMetadataEnum(pub, 0);
    ok(en != NULL, "EvtOpenEventMetadataEnum: %lu\n", GetLastError());
    if (!en) return;
    while ((md = EvtNextEventMetadata(en, 0)))
    {
        if (n < ARRAYSIZE(ids))
        {
            ok(EvtGetEventMetadataProperty(md, EventMetadataEventID, 0, sizeof(buffer), v, &used) &&
               v->UInt32Val == ids[n], "event %lu id %u\n", n, v->UInt32Val);
            ok(EvtGetEventMetadataProperty(md, EventMetadataEventMessageID, 0, sizeof(buffer), v, &used) &&
               v->UInt32Val == messages[n], "event %lu message %#x\n", n, v->UInt32Val);
            if (n == 1)
                ok(EvtGetEventMetadataProperty(md, EventMetadataEventKeyword, 0, sizeof(buffer), v, &used) &&
                   v->Type == EvtVarTypeHexInt64 && v->UInt64Val == 3, "event 200 keywords\n");
        }
        EvtClose(md);
        n++;
    }
    ok(GetLastError() == ERROR_NO_MORE_ITEMS, "end of enumeration: %lu\n", GetLastError());
    ok(n == 3, "%lu events\n", n);
    EvtClose(en);
}

static WCHAR *format(EVT_HANDLE pub, EVT_HANDLE event, DWORD id, DWORD count, EVT_VARIANT *values, DWORD flags,
                     DWORD *error, DWORD *used_out)
{
    static WCHAR text[1024];
    DWORD used = 0;

    SetLastError(0xdeadbeef);
    *error = EvtFormatMessage(pub, event, id, count, values, flags, ARRAYSIZE(text), text, &used) ?
             ERROR_SUCCESS : GetLastError();
    if (used_out) *used_out = used;
    return text;
}

static void check_format(int line, EVT_HANDLE pub, EVT_HANDLE event, DWORD flags, const WCHAR *expected)
{
    DWORD error;
    WCHAR *text = format(pub, event, 0, 0, NULL, flags, &error, NULL);

    ok_(__FILE__, line)(error == ERROR_SUCCESS, "flags %lu: error %lu\n", flags, error);
    if (!error)
        ok_(__FILE__, line)(!wcscmp(text, expected), "flags %lu: %S, expected %S\n", flags, text, expected);
}

static void test_format_by_id(EVT_HANDLE pub)
{
    EVT_VARIANT values[2] = { 0 };
    DWORD error;
    WCHAR *text;

    values[0].Type = EvtVarTypeString;
    values[0].StringVal = L"Spooler";
    values[1].Type = EvtVarTypeUInt32;
    values[1].UInt32Val = 42;
    text = format(pub, NULL, 0xB0000064, 2, values, EvtFormatMessageId, &error, NULL);
    ok(!error && !wcscmp(text, L"Service Spooler started in 42 ms."), "id format: %lu %S\n", error, text);
    text = format(pub, NULL, 0x12345678, 0, NULL, EvtFormatMessageId, &error, NULL);
    ok(error == ERROR_EVT_MESSAGE_NOT_FOUND, "unknown message id: %lu\n", error);
}

/* The newest Application event of the provider with this id */
static EVT_HANDLE report_and_find(WORD type, DWORD id, WORD count, const WCHAR **strings)
{
    WCHAR query[160];
    HANDLE source;
    EVT_HANDLE result, event = NULL;
    DWORD returned = 0;

    source = RegisterEventSourceW(NULL, PROVIDER);
    ok(source != NULL, "RegisterEventSourceW: %lu\n", GetLastError());
    if (!source) return NULL;
    ok(ReportEventW(source, type, 0, id, NULL, count, 0, strings, NULL), "ReportEventW: %lu\n", GetLastError());
    DeregisterEventSource(source);

    _snwprintf(query, ARRAYSIZE(query), L"*[System[Provider[@Name='%s'] and EventID=%lu]]", PROVIDER, id);
    result = EvtQuery(NULL, L"Application", query, EvtQueryChannelPath | EvtQueryReverseDirection);
    ok(result != NULL, "EvtQuery: %lu\n", GetLastError());
    if (!result) return NULL;
    if (!EvtNext(result, 1, &event, 5000, 0, &returned) || !returned)
    {
        ok(0, "event %lu not found: %lu\n", id, GetLastError());
        event = NULL;
    }
    EvtClose(result);
    return event;
}

static void test_format_events(EVT_HANDLE pub)
{
    static const WCHAR *strings100[] = { L"Spooler", L"42" }, *strings200[] = { L"disk", L"5" };
    EVT_HANDLE event;
    DWORD error, used;
    WCHAR *text;

    if ((event = report_and_find(EVENTLOG_INFORMATION_TYPE, 100, 2, strings100)))
    {
        check_format(__LINE__, pub, event, EvtFormatMessageEvent, L"Service Spooler started in 42 ms.");
        check_format(__LINE__, pub, event, EvtFormatMessageLevel, L"Information");
        check_format(__LINE__, pub, event, EvtFormatMessageTask, L"Startup Task");
        /* opcode 1 has no entry for task 1, so the task-independent one names it */
        check_format(__LINE__, pub, event, EvtFormatMessageOpcode, L"Start");
        check_format(__LINE__, pub, event, EvtFormatMessageChannel, L"Orosi Test Operational");
        check_format(__LINE__, pub, event, EvtFormatMessageProvider, L"Orosi Test Event Provider");
        text = format(pub, event, 0, 0, NULL, EvtFormatMessageKeyword, &error, &used);
        ok(!error && !memcmp(text, L"Alpha Keyword\0", sizeof(L"Alpha Keyword\0")), "keywords 100: %lu %S\n", error, text);
        EvtClose(event);
    }
    if ((event = report_and_find(EVENTLOG_ERROR_TYPE, 200, 2, strings200)))
    {
        check_format(__LINE__, pub, event, EvtFormatMessageEvent, L"Probe failed: disk\r\nCode: 5");
        check_format(__LINE__, pub, event, EvtFormatMessageLevel, L"Error");
        check_format(__LINE__, pub, event, EvtFormatMessageOpcode, L"Probe Opcode");
        text = format(pub, event, 0, 0, NULL, EvtFormatMessageKeyword, &error, &used);
        ok(!error && used == ARRAYSIZE(L"Alpha Keyword\0Beta Keyword\0") &&
           !memcmp(text, L"Alpha Keyword\0Beta Keyword\0", sizeof(L"Alpha Keyword\0Beta Keyword\0")),
           "keywords 200: %lu used %lu\n", error, used);
        EvtClose(event);
    }
    if ((event = report_and_find(EVENTLOG_INFORMATION_TYPE, 300, 0, NULL)))
    {
        format(pub, event, 0, 0, NULL, EvtFormatMessageEvent, &error, NULL);
        ok(error == ERROR_EVT_MESSAGE_NOT_FOUND, "event without a message: %lu\n", error);
        check_format(__LINE__, pub, event, EvtFormatMessageOpcode, L"Info");
        EvtClose(event);
    }
}

static void test_publisher_enum(void)
{
    WCHAR name[256];
    EVT_HANDLE en = EvtOpenPublisherEnum(NULL, 0);
    DWORD used;
    BOOL found = FALSE;

    ok(en != NULL, "EvtOpenPublisherEnum: %lu\n", GetLastError());
    if (!en) return;
    while (EvtNextPublisherId(en, ARRAYSIZE(name), name, &used))
        if (!wcscmp(name, PROVIDER)) found = TRUE;
    ok(GetLastError() == ERROR_NO_MORE_ITEMS, "end of enumeration: %lu\n", GetLastError());
    ok(found, "%S not enumerated\n", PROVIDER);
    EvtClose(en);
}

/* A provider whose compiled manifest has counts that wrap a 32-bit count * size product */
static void test_malformed(const WCHAR *guid, const WCHAR *name, const WCHAR *dll)
{
    WCHAR path[MAX_PATH], key[160], *slash;
    EVT_HANDLE pub;
    HKEY hkey;

    GetModuleFileNameW(NULL, path, MAX_PATH);
    if ((slash = wcsrchr(path, '\\'))) slash[1] = 0;
    wcscat(path, dll);
    if (GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES)
    {
        skip("%S is missing\n", path);
        return;
    }
    _snwprintf(key, ARRAYSIZE(key), L"%s\\%s", PUBLISHERS, guid);
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, key, 0, NULL, 0, KEY_WRITE, NULL, &hkey, NULL))
        return;
    RegSetValueExW(hkey, NULL, 0, REG_SZ, (const BYTE *)name, (wcslen(name) + 1) * sizeof(WCHAR));
    RegSetValueExW(hkey, L"ResourceFileName", 0, REG_SZ, (const BYTE *)path, (wcslen(path) + 1) * sizeof(WCHAR));
    RegSetValueExW(hkey, L"MessageFileName", 0, REG_SZ, (const BYTE *)path, (wcslen(path) + 1) * sizeof(WCHAR));
    RegCloseKey(hkey);

    SetLastError(0xdeadbeef);
    pub = EvtOpenPublisherMetadata(NULL, name, NULL, 0, 0);
    ok(!pub && GetLastError() == ERROR_EVT_PUBLISHER_METADATA_NOT_FOUND, "%S: %p %lu\n", name, pub, GetLastError());
    if (pub) EvtClose(pub);
    RegDeleteKeyW(HKEY_LOCAL_MACHINE, key);
}

START_TEST(PublisherMetadata)
{
    EVT_HANDLE pub;

    if (!register_provider())
        return;

    test_malformed(L"{E0C9D55A-6A4F-4C3E-9E0B-0B1C8A7E4D42}", L"Orosi-Test-Evt4-Bad1", L"wevtapi_evt4bad1.dll");
    test_malformed(L"{E0C9D55A-6A4F-4C3E-9E0B-0B1C8A7E4D43}", L"Orosi-Test-Evt4-Bad2", L"wevtapi_evt4bad2.dll");

    pub = EvtOpenPublisherMetadata(NULL, L"Orosi-No-Such-Provider", NULL, 0, 0);
    ok(!pub && GetLastError() == ERROR_FILE_NOT_FOUND, "unknown publisher: %p %lu\n", pub, GetLastError());
    pub = EvtOpenPublisherMetadata(NULL, PROVIDER_GUID, NULL, 0, 0);
    ok(pub != NULL, "open by GUID: %lu\n", GetLastError());
    if (pub) EvtClose(pub);

    pub = EvtOpenPublisherMetadata(NULL, PROVIDER, NULL, 0, 0);
    ok(pub != NULL, "open by name: %lu\n", GetLastError());
    if (pub)
    {
        test_publisher_properties(pub);
        test_event_metadata(pub);
        test_format_by_id(pub);
        test_format_events(pub);
        EvtClose(pub);
    }
    test_publisher_enum();
    unregister_provider();
}
