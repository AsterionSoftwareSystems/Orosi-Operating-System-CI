/*
 * PROJECT:     LiberNT wevtapi
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Private definitions shared by the wevtapi sources
 * COPYRIGHT:   Copyright 2026 LeewayOpenSoftware
 */

#ifndef __WEVTAPI_PRIVATE_H
#define __WEVTAPI_PRIVATE_H

#include <stdarg.h>

#include "windef.h"
#include "winbase.h"
#include "winreg.h"
#include "winnls.h"
#include "sddl.h"
#include "winevt.h"
#include "evtchannel.h"
#include "wine/debug.h"
#include "wine/heap.h"

#define EVT_MAGIC 0x45767448   /* 'HtvE' */

enum
{
    EVT_TYPE_ANY = 0,
    EVT_TYPE_SESSION,
    EVT_TYPE_LOG,
    EVT_TYPE_CHANNEL_ENUM,
    EVT_TYPE_CHANNEL_CONFIG,
    EVT_TYPE_RESULT_SET,
    EVT_TYPE_EVENT,
    EVT_TYPE_RENDER_CONTEXT,
    EVT_TYPE_BOOKMARK,
    EVT_TYPE_SUBSCRIPTION,
    EVT_TYPE_PUBLISHER,
    EVT_TYPE_PUBLISHER_ENUM,
    EVT_TYPE_EVENT_METADATA_ENUM,
    EVT_TYPE_EVENT_METADATA,
    EVT_TYPE_OBJECT_ARRAY
};

/* The tables of a compiled manifest (WEVT_TEMPLATE) that the metadata functions read */
enum evt_manifest_table
{
    EVT_TABLE_CHAN,
    EVT_TABLE_LEVL,
    EVT_TABLE_OPCO,
    EVT_TABLE_TASK,
    EVT_TABLE_KEYW,
    EVT_TABLE_EVNT,
    EVT_MANIFEST_TABLES
};

struct evt_manifest
{
    LONG refs;
    GUID guid;
    WCHAR guid_str[39];
    WCHAR *name;
    WCHAR *resource_file;
    WCHAR *message_file;
    WCHAR *parameter_file;
    HMODULE resource_module;     /* loaded as data; crim points into it */
    HMODULE message_module;
    const BYTE *crim;
    DWORD size;
    DWORD message_id;            /* the provider's display name, ~0u if none */
    DWORD table[EVT_MANIFEST_TABLES];   /* offset of each table, 0 if absent */
    DWORD count[EVT_MANIFEST_TABLES];
};

struct evt_manifest *evt_open_manifest(const WCHAR *identity);
void evt_free_manifest(struct evt_manifest *m);
const BYTE *evt_manifest_entry(const struct evt_manifest *m, enum evt_manifest_table t, DWORD index);
WCHAR *evt_manifest_name(const struct evt_manifest *m, DWORD offset);
const BYTE *evt_manifest_event(const struct evt_manifest *m, DWORD id);
DWORD evt_manifest_message_id(const struct evt_manifest *m, enum evt_manifest_table t, DWORD value);
WCHAR *evt_manifest_message(const struct evt_manifest *m, DWORD id, LANGID lang);

struct evt_object
{
    DWORD magic;
    DWORD type;
};

struct evt_session
{
    struct evt_object hdr;
    WCHAR *server;               /* NULL = local */
};

struct evt_log
{
    struct evt_object hdr;
    HANDLE classic;
    WCHAR *path;
    BOOL is_file;
    BOOL remote;
};

struct evt_channel_enum
{
    struct evt_object hdr;
    WCHAR **names;               /* classic logs and WINEVT channels, sorted, unique */
    DWORD count;
    DWORD index;
};

struct evt_channel_config
{
    struct evt_object hdr;
    WCHAR *name;
    WCHAR *keyname;
    DWORD max_size;
    DWORD retention;
    BOOL dirty;
    BOOL winevt;                 /* a WINEVT channel, not a classic log */
    DWORD type;                  /* EVT_CHANNEL_TYPE */
    BOOL enabled;
    BOOL auto_backup;            /* AutoBackupLogFiles: archive the log when full */
    BOOL enabled_dirty;
    WCHAR *file;                 /* pending LogFilePath, saved as File */
    WCHAR *access;               /* pending SDDL, saved as CustomSD (classic) or ChannelAccess */
    DWORD isolation;
    BOOL isolation_set;
    BOOL classic_enabled_set;    /* Enabled on a classic log: refused at save, as on Win11 */
    DWORD level;                 /* pending publishing Level, saved as Level (WINEVT channels) */
    ULONGLONG keywords;          /* pending publishing Keywords, saved as Keywords */
    BOOL level_set, keywords_set;
};

/* query.c: parsed structured query (XPath subset) */
struct evt_filter;

/* A query resolved per channel: a plain XPath gives one part (channel = the path
 * argument, possibly NULL); a QueryList gives one part per distinct channel, with
 * every Query's Select and Suppress for that channel folded into one filter. */
struct evt_query_part
{
    WCHAR *channel;
    struct evt_filter *filter;
};

struct evt_query_plan
{
    BOOL query_list;
    DWORD count;
    struct evt_query_part *parts;
};

BOOL evt_parse_query(const WCHAR *query, const WCHAR *path, BOOL tolerate, struct evt_query_plan *plan);
void evt_free_query_plan(struct evt_query_plan *plan);
BOOL evt_filter_match(const struct evt_filter *filter, const EVENTLOGRECORD *record, ULONGLONG now);
void evt_free_filter(struct evt_filter *filter);

/* One event: a private copy of the classic record */
struct evt_event
{
    struct evt_object hdr;
    EVENTLOGRECORD *record;
    WCHAR *channel;
    WCHAR *xml;                  /* the stored Event element of a .evtx record, else NULL */
};

/* evtx.c: a whole .evtx file, loaded as classic records */
struct evtx_log
{
    EVENTLOGRECORD **records;
    WCHAR **channels;            /* the Channel each record names */
    WCHAR **xmls;                /* each record's Event element as stored, or NULL */
    DWORD count;
    DWORD capacity;
};

struct evt_result_set
{
    struct evt_object hdr;
    CRITICAL_SECTION cs;
    HANDLE classic;
    WCHAR *channel;              /* channel name, or file path for a file query */
    struct evt_filter *filter;
    BOOL reverse;
    BOOL cancelled;
    BOOL started;
    DWORD next;                  /* record number read next */
    BYTE *buffer;                /* last ReadEventLog block */
    DWORD buffer_size;
    DWORD buffer_len;
    DWORD buffer_pos;
    struct evtx_log *evtx;       /* a .evtx file query: next/started index records[] */
    const WCHAR *record_channel; /* channel of the record evt_reader_next returned (evtx) */
    const WCHAR *record_xml;     /* its stored Event element (evtx), or NULL */
    /* A QueryList over several channels: one reader per channel, merged by time */
    BOOL merged;
    DWORD part_count;
    struct evt_result_set **parts;
    const EVENTLOGRECORD **pending;  /* each part's next matching record, not yet returned */
    BOOL *drained;                   /* the part had nothing more when last read */
    DWORD last_part;                 /* the part of the record returned last */
    ULONGLONG consumed;              /* results EvtNext/EvtSeek have moved past: the cursor EvtSeek counts from */
};

struct evt_render_context
{
    struct evt_object hdr;
    DWORD flags;
    DWORD count;
    WCHAR **paths;
};

struct evt_bookmark
{
    struct evt_object hdr;
    WCHAR *channel;
    ULONGLONG record_id;
    BOOL valid;
};

struct evt_publisher
{
    struct evt_object hdr;
    WCHAR *name;                 /* NULL when opened without an identity */
    WCHAR *channel;              /* the classic log that registers the source */
    LCID locale;
    struct evt_manifest *manifest;   /* a manifest publisher; NULL for a classic source */
};

struct evt_publisher_enum
{
    struct evt_object hdr;
    WCHAR **names;
    DWORD count;
    DWORD index;
};

/* Event metadata enumerations, event metadata and the publisher's object arrays hold a
 * reference on the manifest, so they outlive the publisher handle as on Windows */
struct evt_event_metadata_enum
{
    struct evt_object hdr;
    struct evt_manifest *manifest;
    DWORD index;
};

struct evt_event_metadata
{
    struct evt_object hdr;
    struct evt_manifest *manifest;
    const BYTE *entry;           /* the 48-byte EVNT definition */
};

struct evt_object_array
{
    struct evt_object hdr;
    struct evt_manifest *manifest;
    enum evt_manifest_table table;
    LANGID lang;
};

void evt_free_publisher_enum(struct evt_publisher_enum *e);
void evt_release_manifest(struct evt_manifest *m);

struct evt_subscription
{
    struct evt_object hdr;
    struct evt_result_set reader;      /* forward reader over the channel; reader.cs guards it */
    HANDLE signal;                     /* pull model */
    EVT_SUBSCRIBE_CALLBACK callback;   /* push model */
    void *context;
    HANDLE thread;
    DWORD thread_id;
    HANDLE stop;
    HANDLE changes[MAXIMUM_WAIT_OBJECTS - 1];  /* NotifyChangeEventLog event per channel */
    DWORD change_count;                /* 0: polling */
    volatile LONG closing;
};

void *evt_alloc_object(DWORD type, SIZE_T size);
void *evt_get_object(EVT_HANDLE handle, DWORD type);
WCHAR *evt_strdupW(const WCHAR *src);
BOOL evt_channel_exists(const WCHAR *server, const WCHAR *channel);
HANDLE evt_open_classic(const WCHAR *server, const WCHAR *path, BOOL is_file);

/* query.c */
EVT_HANDLE evt_create_event(const EVENTLOGRECORD *record, const WCHAR *channel, const WCHAR *xml);
const WCHAR *evt_set_last_xml(const struct evt_result_set *set);
void evt_free_event(struct evt_event *event);
void evt_free_result_set(struct evt_result_set *set);
BOOL evt_log_range(HANDLE log, DWORD *oldest, DWORD *count);
const EVENTLOGRECORD *evt_reader_next(struct evt_result_set *set, ULONGLONG now);
const EVENTLOGRECORD *evt_set_next(struct evt_result_set *set, ULONGLONG now, const WCHAR **channel);
void evt_set_unread(struct evt_result_set *set, const EVENTLOGRECORD *record);
void evt_set_refresh(struct evt_result_set *set);
DWORD evt_open_reader(struct evt_result_set *set, struct evt_query_part *part, const WCHAR *server, BOOL is_file);
DWORD evt_open_merged(struct evt_result_set *set, struct evt_query_plan *plan, const WCHAR *server, BOOL is_file,
                      BOOL tolerate);
ULONGLONG evt_now_filetime(void);

WCHAR *evt_xml_attr(const WCHAR *tag_start, const WCHAR *tag_end, const WCHAR *name);
BOOL evt_record_valid(const EVENTLOGRECORD *record, DWORD avail);
BYTE evt_record_level(const EVENTLOGRECORD *record);
ULONGLONG evt_record_keywords(const EVENTLOGRECORD *record);
BOOL evt_record_extra(const EVENTLOGRECORD *record, EVT_CHANNEL_EXTRA *extra);
DWORD evt_record_data_length(const EVENTLOGRECORD *record);
ULONGLONG evt_record_filetime(const EVENTLOGRECORD *record);

/* evtx.c */
BOOL evtx_is_file(const WCHAR *path);
struct evtx_log *evtx_open(const WCHAR *path);
void evtx_free_log(struct evtx_log *log);
BOOL evtx_write(HANDLE file, const EVENTLOGRECORD * const *records, const WCHAR * const *channels, DWORD count);

/* render.c */
void evt_free_render_context(struct evt_render_context *context);
const WCHAR *evt_record_source_name(const EVENTLOGRECORD *r);
const WCHAR *evt_record_string_at(const EVENTLOGRECORD *r, DWORD n);
WCHAR *evt_event_xml(const struct evt_event *event);

/* publisher.c */
void evt_free_publisher(struct evt_publisher *pub);

/* subscribe.c */
BOOL evt_subscription_next(struct evt_subscription *sub, DWORD size, EVT_HANDLE *events, DWORD *returned);
BOOL evt_close_subscription(struct evt_subscription *sub);
BOOL evt_cancel_subscription(struct evt_subscription *sub);

#define EVT_FILETIME_1970 ((ULONGLONG)116444736000000000)

#endif /* __WEVTAPI_PRIVATE_H */
