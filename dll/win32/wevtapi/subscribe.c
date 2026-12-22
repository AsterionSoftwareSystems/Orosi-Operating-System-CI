/*
 * PROJECT:     LiberNT wevtapi
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Event subscriptions (pull and push models)
 * COPYRIGHT:   Copyright 2026 LeewayOpenSoftware
 *
 * Each subscription has a thread that wakes when the service reports a change
 * of the log (NotifyChangeEventLog), with a slow look at the log range as a
 * safety net. Where the service cannot notify (an older or remote one) the
 * thread looks every EVT_POLL_MS instead. Push subscriptions read and deliver
 * from that thread; pull subscriptions only signal the caller's event and
 * EvtNext reads.
 */

#include "wevtapi_private.h"

WINE_DEFAULT_DEBUG_CHANNEL(wevtapi);

#define EVT_POLL_MS     250
#define EVT_FALLBACK_MS 5000

static DWORD reader_count(const struct evt_subscription *sub)
{
    return sub->reader.merged ? sub->reader.part_count : 1;
}

/* The reader of each channel: the subscription's own, or one per channel of a QueryList */
static struct evt_result_set *reader_at(struct evt_subscription *sub, DWORD i)
{
    return sub->reader.merged ? sub->reader.parts[i] : &sub->reader;
}

static void free_subscription(struct evt_subscription *sub)
{
    DWORD i;

    evt_free_result_set(&sub->reader);
    for (i = 0; i < sub->change_count; i++)
        CloseHandle(sub->changes[i]);
    if (sub->stop) CloseHandle(sub->stop);
    if (sub->thread) CloseHandle(sub->thread);
    sub->hdr.magic = 0;
    heap_free(sub);
}

static BOOL reader_pending(struct evt_result_set *reader)
{
    DWORD oldest, count;

    return evt_log_range(reader->classic, &oldest, &count) && count &&
           (!reader->started || reader->next <= oldest + count - 1);
}

/* TRUE when a channel has at least one record the subscription has not read yet */
static BOOL records_pending(struct evt_subscription *sub)
{
    BOOL pending = FALSE;
    DWORD i;

    EnterCriticalSection(&sub->reader.cs);
    for (i = 0; i < reader_count(sub) && !pending; i++)
        pending = (sub->reader.merged && sub->reader.pending[i]) || reader_pending(reader_at(sub, i));
    LeaveCriticalSection(&sub->reader.cs);
    return pending;
}

static void deliver_push(struct evt_subscription *sub)
{
    const EVENTLOGRECORD *r;
    const WCHAR *channel;
    EVT_HANDLE event;
    DWORD err;

    EnterCriticalSection(&sub->reader.cs);
    evt_set_refresh(&sub->reader);
    LeaveCriticalSection(&sub->reader.cs);
    while (!sub->closing)
    {
        EnterCriticalSection(&sub->reader.cs);
        r = evt_set_next(&sub->reader, evt_now_filetime(), &channel);
        err = r ? ERROR_SUCCESS : GetLastError();
        event = r ? evt_create_event(r, channel, NULL) : NULL;
        if (r && !event) err = GetLastError();
        LeaveCriticalSection(&sub->reader.cs);

        if (err == ERROR_NO_MORE_ITEMS || err == ERROR_CANCELLED)
            return;
        if (err != ERROR_SUCCESS)
        {
            sub->callback(EvtSubscribeActionError, sub->context, (EVT_HANDLE)(ULONG_PTR)err);
            return;
        }
        sub->callback(EvtSubscribeActionDeliver, sub->context, event);
        EvtClose(event);
    }
}

static DWORD WINAPI subscription_thread(void *arg)
{
    struct evt_subscription *sub = arg;
    HANDLE waits[MAXIMUM_WAIT_OBJECTS];
    DWORD n = 0, i, ret;

    waits[n++] = sub->stop;
    for (i = 0; i < sub->change_count; i++)
        waits[n++] = sub->changes[i];

    for (;;)
    {
        if (sub->closing)
            break;
        if (records_pending(sub))
        {
            if (sub->callback)
                deliver_push(sub);
            else
                SetEvent(sub->signal);
        }
        if (sub->closing)
            break;
        ret = WaitForMultipleObjects(n, waits, FALSE, sub->change_count ? EVT_FALLBACK_MS : EVT_POLL_MS);
        if (ret != WAIT_TIMEOUT && (ret <= WAIT_OBJECT_0 || ret >= WAIT_OBJECT_0 + n))
            break;
    }
    /* EvtClose called from inside a callback left the object to this thread */
    if (InterlockedCompareExchange(&sub->closing, 0, 0) == 2)
        free_subscription(sub);
    return 0;
}

/* Where a channel's reader starts */
static DWORD position_reader(struct evt_result_set *reader, DWORD origin, const struct evt_bookmark *bm)
{
    DWORD oldest, count;

    if (!evt_log_range(reader->classic, &oldest, &count))
        return GetLastError();
    /* A bookmark positions the channel it was taken on; the others start at their oldest record */
    if (origin == EvtSubscribeStartAfterBookmark && lstrcmpiW(bm->channel, reader->channel))
        origin = EvtSubscribeStartAtOldestRecord;
    switch (origin)
    {
    case EvtSubscribeToFutureEvents:
        /* An empty log: the first record that appears is a future one */
        reader->started = (count != 0);
        reader->next = oldest + count;
        break;
    case EvtSubscribeStartAfterBookmark:
        if (bm->record_id < 0xFFFFFFFF)
        {
            reader->started = TRUE;
            reader->next = (DWORD)bm->record_id + 1;
            break;
        }
        /* fall through */
    default:
        reader->started = FALSE;   /* starts at the oldest record */
        break;
    }
    return ERROR_SUCCESS;
}

EVT_HANDLE WINAPI EvtSubscribe(EVT_HANDLE session, HANDLE signal, const WCHAR *channel, const WCHAR *query,
                               EVT_HANDLE bookmark, void *context, EVT_SUBSCRIBE_CALLBACK callback, DWORD flags)
{
    struct evt_subscription *sub;
    struct evt_session *s = NULL;
    struct evt_bookmark *bm = NULL;
    struct evt_query_plan plan;
    DWORD origin = flags & EvtSubscribeOriginMask, err, i;
    BOOL tolerate = !!(flags & EvtSubscribeTolerateQueryErrors), bm_found;
    const WCHAR *server;

    TRACE("(%p %p %s %s %p %p %p %#lx)\n", session, signal, debugstr_w(channel), debugstr_w(query), bookmark,
          context, callback, flags);

    if (session && !(s = evt_get_object(session, EVT_TYPE_SESSION)))
        return NULL;
    if ((!signal && !callback) || !origin ||
        (flags & ~(EvtSubscribeOriginMask | EvtSubscribeTolerateQueryErrors | EvtSubscribeStrict)) ||
        ((origin == EvtSubscribeStartAfterBookmark) != (bookmark != NULL)))
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return NULL;
    }
    if (bookmark && (!(bm = evt_get_object(bookmark, EVT_TYPE_BOOKMARK)) || !bm->valid))
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return NULL;
    }
    if (!evt_parse_query(query, channel, tolerate, &plan))
        return NULL;
    if (!plan.query_list && !plan.parts[0].channel)
    {
        evt_free_query_plan(&plan);
        SetLastError(ERROR_EVT_INVALID_CHANNEL_PATH);
        return NULL;
    }
    if (!(sub = evt_alloc_object(EVT_TYPE_SUBSCRIPTION, sizeof(*sub))))
    {
        evt_free_query_plan(&plan);
        return NULL;
    }
    InitializeCriticalSection(&sub->reader.cs);
    sub->signal = signal;
    sub->callback = callback;
    sub->context = context;
    server = s ? s->server : NULL;

    /* One channel: the subscription's own reader. Several (a QueryList): one each. */
    if (plan.count == 1)
    {
        if ((err = evt_open_reader(&sub->reader, &plan.parts[0], server, FALSE)))
        {
            if (!(plan.query_list && tolerate))
                goto fail;
            heap_free(sub->reader.channel);
            evt_free_filter(sub->reader.filter);
            sub->reader.channel = NULL;
            sub->reader.filter = NULL;
            sub->reader.merged = TRUE;
        }
    }
    else if ((err = evt_open_merged(&sub->reader, &plan, server, FALSE, tolerate)))
        goto fail;

    bm_found = FALSE;
    for (i = 0; bm && i < reader_count(sub); i++)
        bm_found = bm_found || !lstrcmpiW(bm->channel, reader_at(sub, i)->channel);
    if (bm && !bm_found && (flags & EvtSubscribeStrict))
    {
        err = ERROR_NOT_FOUND;
        goto fail;
    }
    for (i = 0; i < reader_count(sub); i++)
        if ((err = position_reader(reader_at(sub, i), origin, bm)))
            goto fail;

    /* Change notification from the service for every channel; without it the thread polls */
    for (i = 0; i < reader_count(sub) && reader_count(sub) <= ARRAY_SIZE(sub->changes); i++)
    {
        if (!(sub->changes[i] = CreateEventW(NULL, FALSE, FALSE, NULL)))
            break;
        sub->change_count++;
        if (!NotifyChangeEventLog(reader_at(sub, i)->classic, sub->changes[i]))
        {
            TRACE("no change notification (error %lu): polling\n", GetLastError());
            break;
        }
    }
    if (i < reader_count(sub))
    {
        while (sub->change_count)
            CloseHandle(sub->changes[--sub->change_count]);
    }

    if (!(sub->stop = CreateEventW(NULL, TRUE, FALSE, NULL)) ||
        !(sub->thread = CreateThread(NULL, 0, subscription_thread, sub, 0, &sub->thread_id)))
    {
        err = GetLastError();
        goto fail;
    }
    evt_free_query_plan(&plan);
    return sub;

fail:
    evt_free_query_plan(&plan);
    free_subscription(sub);
    SetLastError(err);
    return NULL;
}

BOOL evt_subscription_next(struct evt_subscription *sub, DWORD size, EVT_HANDLE *events, DWORD *returned)
{
    const EVENTLOGRECORD *r;
    const WCHAR *channel;
    ULONGLONG now = evt_now_filetime();
    DWORD n = 0, err = ERROR_SUCCESS;

    if (sub->callback)
    {
        /* Push subscriptions deliver through the callback only */
        SetLastError(ERROR_INVALID_OPERATION);
        return FALSE;
    }
    EnterCriticalSection(&sub->reader.cs);
    evt_set_refresh(&sub->reader);
    while (n < size)
    {
        if (!(r = evt_set_next(&sub->reader, now, &channel)))
        {
            err = GetLastError();
            break;
        }
        if (!(events[n] = evt_create_event(r, channel, NULL)))
        {
            err = GetLastError();
            break;
        }
        n++;
    }
    LeaveCriticalSection(&sub->reader.cs);

    *returned = n;
    if (n)
        return TRUE;
    SetLastError(err == ERROR_SUCCESS ? ERROR_NO_MORE_ITEMS : err);
    return FALSE;
}

BOOL evt_close_subscription(struct evt_subscription *sub)
{
    if (GetCurrentThreadId() == sub->thread_id)
    {
        /* From inside a push callback: the thread frees the object when it returns */
        InterlockedExchange(&sub->closing, 2);
        SetEvent(sub->stop);
        return TRUE;
    }
    InterlockedExchange(&sub->closing, 1);
    SetEvent(sub->stop);
    WaitForSingleObject(sub->thread, INFINITE);
    free_subscription(sub);
    return TRUE;
}

BOOL evt_cancel_subscription(struct evt_subscription *sub)
{
    EnterCriticalSection(&sub->reader.cs);
    sub->reader.cancelled = TRUE;
    LeaveCriticalSection(&sub->reader.cs);
    return TRUE;
}
