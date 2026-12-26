/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     EvtQuery and EvtSubscribe with QueryLists: several Select and
 *              Suppress elements, several Queries and several channels
 * COPYRIGHT:   Copyright 2026 LeewayOpenSoftware
 *
 * Behaviour reference: Windows 11 26100. The test writes five events, three
 * to Application (an unregistered source lands there) and two to System
 * (through the EventLog source, registered under System), each in its own
 * second so the order of a query merged across both channels is exact.
 * Only records newer than the ones present at the start are looked at.
 */

#include <apitest.h>
#include <windows.h>
#include <winevt.h>
#include <stdio.h>

#define APP_SOURCE  L"WevtapiQueryList"
#define SYS_SOURCE  L"EventLog"
#define MAX_IDS     16

static ULONGLONG base_app, base_sys;
static WCHAR app_filter[160], sys_filter[200];

/* The newest record id of a channel, 0 when it is empty */
static ULONGLONG newest_record(const WCHAR *channel)
{
    EVT_HANDLE set, event, context;
    EVT_VARIANT values[EvtSystemPropertyIdEND];
    DWORD returned, used, count;
    ULONGLONG id = 0;

    set = EvtQuery(NULL, channel, L"*", EvtQueryChannelPath | EvtQueryReverseDirection);
    ok(set != NULL, "EvtQuery(%s) failed: %lu\n", wine_dbgstr_w(channel), GetLastError());
    if (!set) return 0;
    context = EvtCreateRenderContext(0, NULL, EvtRenderContextSystem);
    if (EvtNext(set, 1, &event, INFINITE, 0, &returned))
    {
        if (EvtRender(context, event, EvtRenderEventValues, sizeof(values), values, &used, &count))
            id = values[EvtSystemEventRecordId].UInt64Val;
        EvtClose(event);
    }
    EvtClose(context);
    EvtClose(set);
    return id;
}

static BOOL report(const WCHAR *source, DWORD id, WORD type)
{
    const WCHAR *strings[1] = { L"querylist" };
    HANDLE h = RegisterEventSourceW(NULL, source);
    BOOL ret;

    ok(h != NULL, "RegisterEventSource(%s) failed: %lu\n", wine_dbgstr_w(source), GetLastError());
    if (!h) return FALSE;
    ret = ReportEventW(h, type, 0, 0x40000000 | id, NULL, 1, 0, strings, NULL);
    ok(ret, "ReportEvent(%lu) failed: %lu\n", id, GetLastError());
    DeregisterEventSource(h);
    return ret;
}

/* Event ids (and the channel's first letter) of every event of a set or subscription */
static int collect(EVT_HANDLE set, USHORT *ids, WCHAR *channels)
{
    EVT_HANDLE event, context = EvtCreateRenderContext(0, NULL, EvtRenderContextSystem);
    EVT_VARIANT values[EvtSystemPropertyIdEND + 8];
    DWORD returned, used, count;
    int n = 0;

    while (EvtNext(set, 1, &event, 2000, 0, &returned) && returned == 1)
    {
        if (n < MAX_IDS && EvtRender(context, event, EvtRenderEventValues, sizeof(values), values, &used, &count))
        {
            ids[n] = values[EvtSystemEventID].UInt16Val;
            channels[n] = values[EvtSystemChannel].Type == EvtVarTypeString ? values[EvtSystemChannel].StringVal[0] : '?';
            n++;
        }
        EvtClose(event);
    }
    EvtClose(context);
    return n;
}

static void format_ids(char *out, size_t size, const USHORT *ids, const WCHAR *channels, int n)
{
    int i, len = 0;

    out[0] = 0;
    for (i = 0; i < n && len < (int)size - 16; i++)
        len += sprintf(out + len, "%s%c%u", i ? "," : "", channels ? (char)channels[i] : ' ', ids[i]);
}

/* Runs the query and checks the event ids it returns, in order; the channels when given ('A'/'S') */
static void check_query_(int line, const WCHAR *path, const WCHAR *query, DWORD flags,
                         const USHORT *want, int want_n, const char *want_channels)
{
    USHORT ids[MAX_IDS];
    WCHAR channels[MAX_IDS];
    char got[160];
    EVT_HANDLE set;
    int n, i, same;

    set = EvtQuery(NULL, path, query, flags);
    ok_(__FILE__, line)(set != NULL, "EvtQuery failed: %lu\n", GetLastError());
    if (!set) return;
    n = collect(set, ids, channels);
    EvtClose(set);
    same = (n == want_n);
    for (i = 0; same && i < n; i++)
        same = ids[i] == want[i] && (!want_channels || channels[i] == (WCHAR)want_channels[i]);
    format_ids(got, sizeof(got), ids, channels, n);
    ok_(__FILE__, line)(same, "got %d events [%s], expected %d\n", n, got, want_n);
}
#define check_query(p, q, f, w, c) check_query_(__LINE__, p, q, f, w, ARRAYSIZE(w), c)

static void check_error_(int line, const WCHAR *path, const WCHAR *query, DWORD flags, DWORD error)
{
    EVT_HANDLE set;

    SetLastError(0xdeadbeef);
    set = EvtQuery(NULL, path, query, flags);
    ok_(__FILE__, line)(!set && GetLastError() == error, "%s: %p, error %lu, expected %lu\n",
                        wine_dbgstr_w(query), set, GetLastError(), error);
    if (set) EvtClose(set);
}
#define check_error(p, q, f, e) check_error_(__LINE__, p, q, f, e)

static WCHAR *ql(WCHAR *buf, size_t size, const WCHAR *fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    _vsnwprintf(buf, size - 1, fmt, args);
    buf[size - 1] = 0;
    va_end(args);
    return buf;
}

static void test_errors(void)
{
    static const DWORD CH = EvtQueryChannelPath | EvtQueryReverseDirection;

    /* Malformed XML is reported before the schema */
    check_error(NULL, L"<QueryList><Query Id='0'><Select Path='Application'>*</Select></Query>", CH,
                ERROR_EVT_MALFORMED_XML_TEXT);
    check_error(NULL, L"<QueryList><Query Id='0' Path='Application'><Select>*</Suppress></Query></QueryList>", CH,
                ERROR_EVT_MALFORMED_XML_TEXT);
    /* Schema: names are case-sensitive, a Select belongs in a Query, a Query needs a Select */
    check_error(NULL, L"<querylist><query Id='0' Path='Application'><select>*</select></query></querylist>", CH,
                ERROR_EVT_INVALID_QUERY);
    check_error(NULL, L"<QueryList><Select Path='Application'>*</Select></QueryList>", CH, ERROR_EVT_INVALID_QUERY);
    check_error(NULL, L"<QueryList><Query Id='0' Path='Application'><Suppress>*</Suppress></Query></QueryList>", CH,
                ERROR_EVT_INVALID_QUERY);
    check_error(NULL, L"<QueryList><Query Id='0' Path='Application'><Select/></Query></QueryList>", CH,
                ERROR_EVT_INVALID_QUERY);
    check_error(NULL, L"<QueryList><Query Id='0' Path='Application'><Select><![CDATA[*]]></Select></Query></QueryList>",
                CH, ERROR_EVT_INVALID_QUERY);
    check_error(NULL, L"<QueryList>text<Query Id='0' Path='Application'><Select>*</Select></Query></QueryList>", CH,
                ERROR_EVT_INVALID_QUERY);
    /* No channel for a Select or a Suppress */
    check_error(NULL, L"<QueryList><Query Id='0'><Select>*</Select></Query></QueryList>", CH, ERROR_EVT_INVALID_QUERY);
    check_error(NULL, L"<QueryList><Query Id='0'><Select Path='Application'>*</Select><Select Path='System'>*</Select>"
                      L"<Suppress>*[System[Level=4]]</Suppress></Query></QueryList>", CH, ERROR_EVT_INVALID_QUERY);
    /* Nothing to select: an empty QueryList or an empty Select */
    check_error(NULL, L"<QueryList></QueryList>", CH, ERROR_INVALID_PARAMETER);
    check_error(NULL, L"<QueryList><Query Id='0' Path='Application'><Select></Select></Query></QueryList>", CH,
                ERROR_INVALID_PARAMETER);
    /* An invalid XPath and an unknown channel fail the query unless errors are tolerated */
    check_error(NULL, L"<QueryList><Query Id='0'><Select Path='Application'>*</Select>"
                      L"<Select Path='System'>*[Bogus=]</Select></Query></QueryList>", CH, ERROR_EVT_INVALID_QUERY);
    check_error(NULL, L"<QueryList><Query Id='0'><Select Path='Application'>*</Select>"
                      L"<Select Path='Orosi-NoSuch/Channel'>*</Select></Query></QueryList>", CH,
                ERROR_EVT_CHANNEL_NOT_FOUND);
}

static void test_queries(void)
{
    static const DWORD FWD = EvtQueryChannelPath | EvtQueryForwardDirection;
    static const DWORD REV = EvtQueryChannelPath | EvtQueryReverseDirection;
    static const USHORT app_all[] = { 4201, 4202, 4203 }, app_13[] = { 4201, 4203 }, app_23[] = { 4202, 4203 };
    static const USHORT sys_4[] = { 4204 }, app_3[] = { 4203 };
    static const USHORT merged[] = { 4201, 4204, 4202, 4205, 4203 }, merged_rev[] = { 4203, 4205, 4202, 4204, 4201 };
    WCHAR q[1024];

    /* Two Selects on one channel: their union */
    check_query(NULL, ql(q, ARRAYSIZE(q), L"<QueryList><Query Id='0' Path='Application'>"
                L"<Select>*[System[%s and EventID=4201]]</Select><Select>*[System[%s and EventID=4203]]</Select>"
                L"</Query></QueryList>", app_filter, app_filter), FWD, app_13, "AA");
    /* A Suppress takes out what it matches, before or after the Select */
    check_query(NULL, ql(q, ARRAYSIZE(q), L"<QueryList><Query Id='0' Path='Application'>"
                L"<Select>*[System[%s]]</Select><Suppress>*[System[Level=2]]</Suppress></Query></QueryList>",
                app_filter), FWD, app_23, NULL);
    check_query(NULL, ql(q, ARRAYSIZE(q), L"<QueryList><Query Id='0' Path='Application'>"
                L"<Suppress>*[System[Level=2]]</Suppress><Select>*[System[%s]]</Select></Query></QueryList>",
                app_filter), FWD, app_23, NULL);
    /* A Suppress applies to its own Query; the union returns each record once */
    check_query(NULL, ql(q, ARRAYSIZE(q), L"<QueryList>"
                L"<Query Id='0' Path='Application'><Select>*[System[%s and Level=2]]</Select></Query>"
                L"<Query Id='1' Path='Application'><Select>*[System[%s]]</Select>"
                L"<Suppress>*[System[Level=2]]</Suppress></Query></QueryList>", app_filter, app_filter),
                FWD, app_all, NULL);
    /* A Suppress for another channel does nothing */
    check_query(NULL, ql(q, ARRAYSIZE(q), L"<QueryList><Query Id='0'><Select Path='Application'>*[System[%s]]</Select>"
                L"<Suppress Path='System'>*</Suppress></Query></QueryList>", app_filter), FWD, app_all, NULL);
    /* Two channels: merged by time, either direction */
    check_query(NULL, ql(q, ARRAYSIZE(q), L"<QueryList><Query Id='0'><Select Path='Application'>*[System[%s]]</Select>"
                L"<Select Path='System'>*[System[%s]]</Select></Query></QueryList>", app_filter, sys_filter),
                FWD, merged, "ASASA");
    check_query(NULL, ql(q, ARRAYSIZE(q), L"<QueryList><Query Id='0' Path='Application'><Select>*[System[%s]]</Select>"
                L"</Query><Query Id='1' Path='System'><Select>*[System[%s]]</Select></Query></QueryList>",
                app_filter, sys_filter), REV, merged_rev, "ASASA");
    /* The path argument stands in for a missing Path; a Path wins over it */
    check_query(L"System", ql(q, ARRAYSIZE(q), L"<QueryList><Query Id='0'><Select>*[System[%s]]</Select>"
                L"<Suppress>*[System[Level=4]]</Suppress></Query></QueryList>", sys_filter), FWD, sys_4, "S");
    check_query(L"System", ql(q, ARRAYSIZE(q), L"<QueryList><Query Id='0' Path='Application'>"
                L"<Select>*[System[%s]]</Select></Query></QueryList>", app_filter), FWD, app_all, "AAA");
    /* Tolerated errors leave out the bad Select and the unknown channel */
    check_query(NULL, ql(q, ARRAYSIZE(q), L"<QueryList><Query Id='0'><Select Path='Application'>*[System[%s]]</Select>"
                L"<Select Path='System'>*[Bogus=]</Select><Select Path='Orosi-NoSuch/Channel'>*</Select>"
                L"</Query></QueryList>", app_filter), FWD | EvtQueryTolerateQueryErrors, app_all, "AAA");
    check_query_(__LINE__, NULL, L"<QueryList><Query Id='0'><Select Path='Orosi-NoSuch/Channel'>*</Select></Query></QueryList>",
                 FWD | EvtQueryTolerateQueryErrors, app_3, 0, NULL);
    /* Comments inside a Select are dropped */
    check_query(NULL, ql(q, ARRAYSIZE(q), L"<QueryList><!-- custom view --><Query Id='0' Path='Application'>"
                L"<Select>*[System[<!-- c -->%s and EventID=4203]]</Select></Query></QueryList>", app_filter),
                FWD, app_3, NULL);
}

/* The event id of the next event, or 0 with the error left in GetLastError() */
static USHORT next_id(EVT_HANDLE set, EVT_HANDLE *keep)
{
    EVT_HANDLE event, context = EvtCreateRenderContext(0, NULL, EvtRenderContextSystem);
    EVT_VARIANT values[EvtSystemPropertyIdEND + 8];
    DWORD returned, used, count;
    USHORT id = 0;

    if (EvtNext(set, 1, &event, 2000, 0, &returned) && returned == 1)
    {
        if (EvtRender(context, event, EvtRenderEventValues, sizeof(values), values, &used, &count))
            id = values[EvtSystemEventID].UInt16Val;
        if (keep) *keep = event; else EvtClose(event);
    }
    EvtClose(context);
    return id;
}

static void check_seek_(int line, EVT_HANDLE set, LONGLONG pos, EVT_HANDLE bookmark, DWORD origin, DWORD seek_error,
                        USHORT want_id, DWORD next_error)
{
    USHORT id;
    BOOL ret;

    SetLastError(0xdeadbeef);
    ret = EvtSeek(set, pos, bookmark, 0, origin);
    ok_(__FILE__, line)(seek_error ? !ret && GetLastError() == seek_error : ret,
                        "EvtSeek(%I64d, %#lx): %d, error %lu, expected error %lu\n", pos, origin, ret, GetLastError(), seek_error);
    if (seek_error) return;
    SetLastError(0xdeadbeef);
    id = next_id(set, NULL);
    ok_(__FILE__, line)(id == want_id, "after EvtSeek(%I64d, %#lx) the next event is %u, expected %u\n", pos, origin, id, want_id);
    if (!want_id)
        ok_(__FILE__, line)(GetLastError() == next_error, "EvtNext error %lu, expected %lu\n", GetLastError(), next_error);
}
#define check_seek(s, p, b, o, e, id) check_seek_(__LINE__, s, p, b, o, e, id, ERROR_NO_MORE_ITEMS)

/* Positions count the matching events of a set merged across channels, in the direction of the set */
static void test_seek(void)
{
    static const DWORD FWD = EvtQueryChannelPath | EvtQueryForwardDirection;
    static const DWORD REV = EvtQueryChannelPath | EvtQueryReverseDirection;
    WCHAR q[1024];
    EVT_HANDLE set, event = NULL, bookmark;
    DWORD returned;
    BOOL ret;

    ql(q, ARRAYSIZE(q), L"<QueryList><Query Id='0'><Select Path='Application'>*[System[%s]]</Select>"
       L"<Select Path='System'>*[System[%s]]</Select></Query></QueryList>", app_filter, sys_filter);

    /* Forward: 4201 4204 4202 4205 4203 */
    set = EvtQuery(NULL, NULL, q, FWD);
    ok(set != NULL, "EvtQuery failed: %lu\n", GetLastError());
    if (!set) return;
    check_seek(set, 0, NULL, EvtSeekRelativeToFirst, 0, 4201);
    check_seek(set, 3, NULL, EvtSeekRelativeToFirst, 0, 4205);
    check_seek(set, 0, NULL, EvtSeekRelativeToLast, 0, 4203);
    check_seek(set, -2, NULL, EvtSeekRelativeToLast, 0, 4202);
    check_seek(set, 100, NULL, EvtSeekRelativeToFirst, 0, 0);       /* past the end: the next read finds nothing */
    check_seek(set, -100, NULL, EvtSeekRelativeToLast, 0, 4201);    /* before the start: the start */
    check_seek(set, -1, NULL, EvtSeekRelativeToFirst, ERROR_INVALID_PARAMETER, 0);
    check_seek(set, 1, NULL, EvtSeekRelativeToLast, ERROR_INVALID_PARAMETER, 0);
    check_seek(set, 0, NULL, 99, ERROR_INVALID_PARAMETER, 0);
    /* Current counts from the next event to be read */
    check_seek(set, 1, NULL, EvtSeekRelativeToFirst, 0, 4204);      /* read 4204: the cursor is at index 2 */
    check_seek(set, 2, NULL, EvtSeekRelativeToCurrent, 0, 4203);    /* index 4 */
    check_seek(set, -3, NULL, EvtSeekRelativeToCurrent, 0, 4202);   /* the cursor was at 5 */

    /* Forward seeks continue from the cursor; going back and past the end still land on the same events */
    check_seek(set, 0, NULL, EvtSeekRelativeToFirst, 0, 4201);      /* the cursor is at index 1 */
    check_seek(set, 2, NULL, EvtSeekRelativeToFirst, 0, 4202);      /* index 2, the cursor is at 3 */
    check_seek(set, 3, NULL, EvtSeekRelativeToFirst, 0, 4205);      /* the cursor is at 4 */
    check_seek(set, 0, NULL, EvtSeekRelativeToCurrent, 0, 4203);    /* the cursor is at the end */
    check_seek(set, 1, NULL, EvtSeekRelativeToFirst, 0, 4204);      /* back, the cursor is at 2 */
    check_seek(set, 1, NULL, EvtSeekRelativeToCurrent, 0, 4205);
    check_seek(set, 100, NULL, EvtSeekRelativeToFirst, 0, 0);
    check_seek(set, 0, NULL, EvtSeekRelativeToCurrent, 0, 0);
    check_seek(set, 4, NULL, EvtSeekRelativeToFirst, 0, 4203);      /* back from the end */

    /* A bookmark on 4202 */
    ok(EvtSeek(set, 2, NULL, 0, EvtSeekRelativeToFirst), "EvtSeek failed: %lu\n", GetLastError());
    ret = EvtNext(set, 1, &event, 2000, 0, &returned);
    ok(ret, "EvtNext failed: %lu\n", GetLastError());
    bookmark = EvtCreateBookmark(NULL);
    ok(bookmark != NULL, "EvtCreateBookmark failed: %lu\n", GetLastError());
    if (ret && bookmark)
    {
        ok(EvtUpdateBookmark(bookmark, event), "EvtUpdateBookmark failed: %lu\n", GetLastError());
        check_seek(set, 0, bookmark, EvtSeekRelativeToBookmark, 0, 4202);
        check_seek(set, 2, bookmark, EvtSeekRelativeToBookmark, 0, 4203);
        check_seek(set, -2, bookmark, EvtSeekRelativeToBookmark, 0, 4201);
        check_seek(set, 0, NULL, EvtSeekRelativeToFirst, 0, 4201);
        check_seek(set, 1, bookmark, EvtSeekRelativeToBookmark, 0, 4205);
        check_seek(set, 0, NULL, EvtSeekRelativeToBookmark, ERROR_INVALID_PARAMETER, 0);
    }
    if (bookmark) EvtClose(bookmark);
    if (event) EvtClose(event);
    EvtClose(set);

    /* Reverse: 4203 4205 4202 4204 4201 */
    set = EvtQuery(NULL, NULL, q, REV);
    ok(set != NULL, "EvtQuery failed: %lu\n", GetLastError());
    if (!set) return;
    check_seek(set, 1, NULL, EvtSeekRelativeToFirst, 0, 4205);
    check_seek(set, 0, NULL, EvtSeekRelativeToLast, 0, 4201);
    check_seek(set, -1, NULL, EvtSeekRelativeToLast, 0, 4204);
    EvtClose(set);
}

static void test_subscribe(void)
{
    USHORT ids[MAX_IDS];
    WCHAR channels[MAX_IDS], q[1024], q2[1024];
    char got[160];
    EVT_HANDLE sub;
    HANDLE signal = CreateEventW(NULL, TRUE, FALSE, NULL);
    int n, i, mask;

    ql(q, ARRAYSIZE(q), L"<QueryList><Query Id='0'><Select Path='Application'>*[System[%s]]</Select>"
       L"<Select Path='System'>*[System[%s]]</Select><Suppress Path='Application'>*[System[EventID=4202]]</Suppress>"
       L"</Query></QueryList>", app_filter, sys_filter);

    /* From the oldest record: everything already written, from both channels */
    sub = EvtSubscribe(NULL, signal, NULL, q, NULL, NULL, NULL, EvtSubscribeStartAtOldestRecord);
    ok(sub != NULL, "EvtSubscribe(oldest) failed: %lu\n", GetLastError());
    if (sub)
    {
        ok(WaitForSingleObject(signal, 10000) == WAIT_OBJECT_0, "no signal\n");
        n = collect(sub, ids, channels);
        for (i = 0, mask = 0; i < n; i++)
            if (ids[i] >= 4201 && ids[i] <= 4205) mask |= 1 << (ids[i] - 4201);
        format_ids(got, sizeof(got), ids, channels, n);
        ok(n == 4 && mask == 0x1d, "subscription (oldest) got %d events [%s]\n", n, got);
        EvtClose(sub);
    }

    /* Future events: one new event on each channel */
    ql(q2, ARRAYSIZE(q2), L"<QueryList><Query Id='0'><Select Path='Application'>"
       L"*[System[Provider[@Name='%s'] and EventID=4206]]</Select></Query><Query Id='1' Path='System'>"
       L"<Select>*[System[Provider[@Name='%s'] and EventID=4207]]</Select></Query></QueryList>", APP_SOURCE, SYS_SOURCE);
    ResetEvent(signal);
    sub = EvtSubscribe(NULL, signal, NULL, q2, NULL, NULL, NULL, EvtSubscribeToFutureEvents);
    ok(sub != NULL, "EvtSubscribe(future) failed: %lu\n", GetLastError());
    if (sub)
    {
        DWORD start = GetTickCount();

        report(APP_SOURCE, 4206, EVENTLOG_INFORMATION_TYPE);
        report(SYS_SOURCE, 4207, EVENTLOG_INFORMATION_TYPE);
        for (n = 0, mask = 0; mask != 3 && GetTickCount() - start < 10000; )
        {
            int k, got_n;
            if (WaitForSingleObject(signal, 1000) != WAIT_OBJECT_0)
                continue;
            ResetEvent(signal);
            got_n = collect(sub, ids + n, channels + n);
            for (k = n; k < n + got_n; k++)
            {
                if (ids[k] == 4206 && channels[k] == 'A') mask |= 1;
                if (ids[k] == 4207 && channels[k] == 'S') mask |= 2;
            }
            n += got_n;
            if (n >= MAX_IDS - 4) break;
        }
        format_ids(got, sizeof(got), ids, channels, n);
        ok(mask == 3, "subscription (future) got [%s]\n", got);
        EvtClose(sub);
    }
    CloseHandle(signal);
}

START_TEST(QueryList)
{
    test_errors();

    base_app = newest_record(L"Application");
    base_sys = newest_record(L"System");
    _snwprintf(app_filter, ARRAYSIZE(app_filter) - 1, L"Provider[@Name='%s'] and EventRecordID&gt;%I64u and EventID&gt;=4201 and EventID&lt;=4203",
             APP_SOURCE, base_app);
    _snwprintf(sys_filter, ARRAYSIZE(sys_filter) - 1, L"Provider[@Name='%s'] and EventRecordID&gt;%I64u and EventID&gt;=4204 and EventID&lt;=4205",
             SYS_SOURCE, base_sys);

    /* One event per second, alternating channels */
    if (!report(APP_SOURCE, 4201, EVENTLOG_ERROR_TYPE)) return;
    Sleep(1100);
    if (!report(SYS_SOURCE, 4204, EVENTLOG_WARNING_TYPE)) return;
    Sleep(1100);
    report(APP_SOURCE, 4202, EVENTLOG_WARNING_TYPE);
    Sleep(1100);
    report(SYS_SOURCE, 4205, EVENTLOG_INFORMATION_TYPE);
    Sleep(1100);
    report(APP_SOURCE, 4203, EVENTLOG_INFORMATION_TYPE);

    test_queries();
    test_seek();
    test_subscribe();
}
