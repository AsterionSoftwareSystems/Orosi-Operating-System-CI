/*
 * PROJECT:     LiberNT wevtapi
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Windows Event Log API over the classic event log service
 * COPYRIGHT:   Copyright 2012 André Hentschel (original Wine stubs)
 *              Copyright 2026 LeewayOpenSoftware
 *
 * The modern API is layered on the classic event log (advapi32 OpenEventLog,
 * ReadEventLog and friends). Channels are the classic logs registered under
 * HKLM\SYSTEM\CurrentControlSet\Services\EventLog; records are rendered in the
 * Event XML schema (http://schemas.microsoft.com/win/2004/08/events/event) the
 * way classic events appear on Windows. Queries accept the XPath 1.0 subset the
 * event log documents for structured queries (see query.c).
 *
 * Handles are pointers to tagged objects, as in Wine: a handle that was never
 * returned, or one used after EvtClose, is undefined behaviour, as is closing
 * a handle while another thread still uses it.
 */

#include <stdlib.h>

#include "wevtapi_private.h"
#include <evtchannel.h>

WINE_DEFAULT_DEBUG_CHANNEL(wevtapi);

static const WCHAR eventlog_keyW[] = L"SYSTEM\\CurrentControlSet\\Services\\EventLog";
static const WCHAR channels_keyW[] = EVT_WINEVT_KEY L"\\Channels";

/* --------------------------------------------------------------------------
 * Handle objects
 * -------------------------------------------------------------------------- */

void *evt_alloc_object(DWORD type, SIZE_T size)
{
    struct evt_object *obj = heap_alloc_zero(size);
    if (!obj)
    {
        SetLastError(ERROR_OUTOFMEMORY);
        return NULL;
    }
    obj->magic = EVT_MAGIC;
    obj->type = type;
    return obj;
}

void *evt_get_object(EVT_HANDLE handle, DWORD type)
{
    struct evt_object *obj = handle;
    if (!obj || obj->magic != EVT_MAGIC || (type != EVT_TYPE_ANY && obj->type != type))
    {
        SetLastError(ERROR_INVALID_HANDLE);
        return NULL;
    }
    return obj;
}

WCHAR *evt_strdupW(const WCHAR *src)
{
    WCHAR *dst;
    if (!src) return NULL;
    dst = heap_alloc((lstrlenW(src) + 1) * sizeof(WCHAR));
    if (dst) lstrcpyW(dst, src);
    return dst;
}

/* --------------------------------------------------------------------------
 * Sessions, channels, classic log handles
 * -------------------------------------------------------------------------- */

static const WCHAR *session_server(EVT_HANDLE session, BOOL *ok)
{
    struct evt_session *s;
    *ok = TRUE;
    if (!session) return NULL;
    if (!(s = evt_get_object(session, EVT_TYPE_SESSION)))
    {
        *ok = FALSE;
        return NULL;
    }
    return s->server;
}

static BOOL open_eventlog_key(const WCHAR *server, HKEY *root, HKEY *key)
{
    LONG err;

    *root = NULL;
    if (server && *server)
    {
        err = RegConnectRegistryW(server, HKEY_LOCAL_MACHINE, root);
        if (err)
        {
            SetLastError(err);
            return FALSE;
        }
    }
    err = RegOpenKeyExW(*root ? *root : HKEY_LOCAL_MACHINE, eventlog_keyW, 0, KEY_READ, key);
    if (err)
    {
        if (*root) RegCloseKey(*root);
        *root = NULL;
        SetLastError(err);
        return FALSE;
    }
    return TRUE;
}

static void close_eventlog_key(HKEY root, HKEY key)
{
    RegCloseKey(key);
    if (root) RegCloseKey(root);
}

static BOOL classic_log_exists(const WCHAR *server, const WCHAR *channel)
{
    HKEY root, key, sub;
    LONG err;

    if (wcschr(channel, '/') || !open_eventlog_key(server, &root, &key))
        return FALSE;
    err = RegOpenKeyExW(key, channel, 0, KEY_READ, &sub);
    close_eventlog_key(root, key);
    if (err)
        return FALSE;
    RegCloseKey(sub);
    return TRUE;
}

/* The WINEVT\Channels registration of a channel (manifest install), with its type and state */
static BOOL winevt_channel(const WCHAR *server, const WCHAR *channel, DWORD *type, BOOL *enabled)
{
    HKEY root = NULL, key, sub;
    DWORD value, size;
    LONG err;

    if (server && *server && RegConnectRegistryW(server, HKEY_LOCAL_MACHINE, &root))
        return FALSE;
    err = RegOpenKeyExW(root ? root : HKEY_LOCAL_MACHINE, channels_keyW, 0, KEY_READ, &key);
    if (!err)
    {
        err = RegOpenKeyExW(key, channel, 0, KEY_READ, &sub);
        RegCloseKey(key);
    }
    if (root) RegCloseKey(root);
    if (err)
        return FALSE;
    size = sizeof(value);
    if (type)
        *type = RegQueryValueExW(sub, L"Type", NULL, NULL, (BYTE *)&value, &size) ? EVT_CHANNEL_TYPE_ADMIN : value;
    size = sizeof(value);
    if (enabled)
        *enabled = !RegQueryValueExW(sub, L"Enabled", NULL, NULL, (BYTE *)&value, &size) && value;
    RegCloseKey(sub);
    return TRUE;
}

/* A channel is a classic log or an Admin/Operational WINEVT channel the service hosts. Nothing else:
 * OpenEventLog would fall back to Application for an unknown name, which the modern API never does. */
BOOL evt_channel_exists(const WCHAR *server, const WCHAR *channel)
{
    DWORD type;

    if (channel && *channel && !wcschr(channel, '\\'))
    {
        if (classic_log_exists(server, channel))
            return TRUE;
        if (winevt_channel(server, channel, &type, NULL) &&
            (type == EVT_CHANNEL_TYPE_ADMIN || type == EVT_CHANNEL_TYPE_OPERATIONAL) &&
            EvtChannelNameIsHostable(channel))
            return TRUE;
    }
    SetLastError(ERROR_EVT_CHANNEL_NOT_FOUND);
    return FALSE;
}

/* Expanded path of the file backing a local channel (the classic "File" value). */
static BOOL channel_file_path(const WCHAR *channel, WCHAR *path, DWORD count)
{
    WCHAR raw[MAX_PATH], keyname[256];
    DWORD size = sizeof(raw), type;
    LONG err;

    if (!classic_log_exists(NULL, channel))
    {
        HKEY key = NULL;
        BOOL ok;

        if (lstrlenW(channel) + ARRAY_SIZE(channels_keyW) + 1 > ARRAY_SIZE(keyname))
            return FALSE;
        lstrcpyW(keyname, channels_keyW);
        lstrcatW(keyname, L"\\");
        lstrcatW(keyname, channel);
        if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, keyname, 0, KEY_READ, &key))
            key = NULL;
        ok = EvtChannelConfiguredFilePath(key, channel, path, count);
        if (key) RegCloseKey(key);
        return ok;
    }

    if (lstrlenW(channel) + ARRAY_SIZE(eventlog_keyW) + 1 > ARRAY_SIZE(keyname))
        return FALSE;
    lstrcpyW(keyname, eventlog_keyW);
    lstrcatW(keyname, L"\\");
    lstrcatW(keyname, channel);
    err = RegGetValueW(HKEY_LOCAL_MACHINE, keyname, L"File", RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ | RRF_NOEXPAND,
                       &type, raw, &size);
    if (err)
        return FALSE;
    size = ExpandEnvironmentStringsW(raw, path, count);
    return size && size <= count;
}

/* Opens the classic log behind a channel name or a .evt file path. */
HANDLE evt_open_classic(const WCHAR *server, const WCHAR *path, BOOL is_file)
{
    HANDLE log;

    if (!path || !*path)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return NULL;
    }
    if (is_file)
    {
        log = OpenBackupEventLogW(server, path);
    }
    else
    {
        if (!evt_channel_exists(server, path))
            return NULL;
        log = OpenEventLogW(server, path);
    }
    if (!log && GetLastError() == ERROR_SUCCESS)
        SetLastError(ERROR_EVT_CHANNEL_NOT_FOUND);
    return log;
}

EVT_HANDLE WINAPI EvtOpenSession(EVT_LOGIN_CLASS login_class, void *login, DWORD timeout, DWORD flags)
{
    EVT_RPC_LOGIN *rpc = login;
    struct evt_session *session;

    TRACE("(%u %p %lu %lu)\n", login_class, login, timeout, flags);

    if (login_class != EvtRpcLogin || !rpc || flags)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return NULL;
    }
    if ((rpc->User && *rpc->User) || (rpc->Password && *rpc->Password))
    {
        /* The classic transport authenticates as the caller; explicit
         * credentials would need an IPC$ connection of their own. */
        FIXME("explicit credentials are not supported\n");
        SetLastError(ERROR_NOT_SUPPORTED);
        return NULL;
    }
    if (!(session = evt_alloc_object(EVT_TYPE_SESSION, sizeof(*session))))
        return NULL;
    if (rpc->Server && *rpc->Server && !(session->server = evt_strdupW(rpc->Server)))
    {
        heap_free(session);
        SetLastError(ERROR_OUTOFMEMORY);
        return NULL;
    }
    return session;
}

EVT_HANDLE WINAPI EvtOpenLog(EVT_HANDLE session, const WCHAR *path, DWORD flags)
{
    struct evt_log *log;
    const WCHAR *server;
    BOOL ok;

    TRACE("(%p %s %lu)\n", session, debugstr_w(path), flags);

    server = session_server(session, &ok);
    if (!ok) return NULL;
    if (flags != EvtOpenChannelPath && flags != EvtOpenFilePath)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return NULL;
    }
    if (!(log = evt_alloc_object(EVT_TYPE_LOG, sizeof(*log))))
        return NULL;
    log->is_file = (flags == EvtOpenFilePath);
    log->remote = (server != NULL);
    log->path = evt_strdupW(path);
    log->classic = evt_open_classic(server, path, log->is_file);
    if (!log->classic || !log->path)
    {
        DWORD err = log->path ? GetLastError() : ERROR_OUTOFMEMORY;
        if (log->classic) CloseEventLog(log->classic);
        heap_free(log->path);
        heap_free(log);
        SetLastError(err);
        return NULL;
    }
    return log;
}

static BOOL put_uint64(EVT_VARIANT *v, DWORD size, DWORD *used, ULONGLONG value, DWORD type)
{
    *used = sizeof(EVT_VARIANT);
    if (size < sizeof(EVT_VARIANT) || !v)
    {
        SetLastError(ERROR_INSUFFICIENT_BUFFER);
        return FALSE;
    }
    memset(v, 0, sizeof(*v));
    v->Type = type;
    v->Count = 0;
    switch (type)
    {
    case EvtVarTypeBoolean: v->BooleanVal = (BOOL)value; break;
    case EvtVarTypeUInt32:  v->UInt32Val = (UINT32)value; break;
    default:                v->UInt64Val = value; break;
    }
    return TRUE;
}

BOOL WINAPI EvtGetLogInfo(EVT_HANDLE handle, EVT_LOG_PROPERTY_ID id, DWORD size, EVT_VARIANT *buffer, DWORD *used)
{
    struct evt_log *log;
    WIN32_FILE_ATTRIBUTE_DATA attrs;
    WCHAR file[MAX_PATH];
    BOOL have_attrs = FALSE;
    DWORD value;

    TRACE("(%p %u %lu %p %p)\n", handle, id, size, buffer, used);

    if (!used)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    if (!(log = evt_get_object(handle, EVT_TYPE_LOG)))
        return FALSE;

    if (id <= EvtLogAttributes)
    {
        if (log->is_file)
            have_attrs = GetFileAttributesExW(log->path, GetFileExInfoStandard, &attrs);
        else if (!log->remote && channel_file_path(log->path, file, ARRAY_SIZE(file)))
            have_attrs = GetFileAttributesExW(file, GetFileExInfoStandard, &attrs);
        if (!have_attrs)
        {
            /* Remote channels or a file the caller cannot see: no value */
            *used = sizeof(EVT_VARIANT);
            if (size < sizeof(EVT_VARIANT) || !buffer)
            {
                SetLastError(ERROR_INSUFFICIENT_BUFFER);
                return FALSE;
            }
            memset(buffer, 0, sizeof(*buffer));
            buffer->Type = EvtVarTypeNull;
            return TRUE;
        }
    }

    switch (id)
    {
    case EvtLogCreationTime:
        return put_uint64(buffer, size, used, ((ULONGLONG)attrs.ftCreationTime.dwHighDateTime << 32) |
                          attrs.ftCreationTime.dwLowDateTime, EvtVarTypeFileTime);
    case EvtLogLastAccessTime:
        return put_uint64(buffer, size, used, ((ULONGLONG)attrs.ftLastAccessTime.dwHighDateTime << 32) |
                          attrs.ftLastAccessTime.dwLowDateTime, EvtVarTypeFileTime);
    case EvtLogLastWriteTime:
        return put_uint64(buffer, size, used, ((ULONGLONG)attrs.ftLastWriteTime.dwHighDateTime << 32) |
                          attrs.ftLastWriteTime.dwLowDateTime, EvtVarTypeFileTime);
    case EvtLogFileSize:
        return put_uint64(buffer, size, used, ((ULONGLONG)attrs.nFileSizeHigh << 32) | attrs.nFileSizeLow,
                          EvtVarTypeUInt64);
    case EvtLogAttributes:
        return put_uint64(buffer, size, used, attrs.dwFileAttributes, EvtVarTypeUInt32);
    case EvtLogNumberOfLogRecords:
        if (!GetNumberOfEventLogRecords(log->classic, &value)) return FALSE;
        return put_uint64(buffer, size, used, value, EvtVarTypeUInt64);
    case EvtLogOldestRecordNumber:
        if (!GetOldestEventLogRecord(log->classic, &value)) return FALSE;
        return put_uint64(buffer, size, used, value, EvtVarTypeUInt64);
    case EvtLogFull:
    {
        EVENTLOG_FULL_INFORMATION full;
        DWORD needed;
        if (!GetEventLogInformation(log->classic, EVENTLOG_FULL_INFO, &full, sizeof(full), &needed))
            return FALSE;
        return put_uint64(buffer, size, used, full.dwFull != 0, EvtVarTypeBoolean);
    }
    default:
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
}

/* --------------------------------------------------------------------------
 * Channel enumeration
 * -------------------------------------------------------------------------- */

static int __cdecl compare_names(const void *a, const void *b)
{
    return lstrcmpiW(*(WCHAR * const *)a, *(WCHAR * const *)b);
}

static BOOL add_subkeys(struct evt_channel_enum *chenum, HKEY key, DWORD *capacity)
{
    WCHAR name[256], **grown;
    DWORD len, index;

    for (index = 0;; index++)
    {
        len = ARRAY_SIZE(name);
        if (RegEnumKeyExW(key, index, name, &len, NULL, NULL, NULL, NULL))
            return TRUE;
        if (chenum->count == *capacity)
        {
            *capacity = *capacity ? *capacity * 2 : 64;
            grown = chenum->names ? heap_realloc(chenum->names, *capacity * sizeof(WCHAR *))
                                  : heap_alloc(*capacity * sizeof(WCHAR *));
            if (!grown)
                return FALSE;
            chenum->names = grown;
        }
        if (!(chenum->names[chenum->count] = evt_strdupW(name)))
            return FALSE;
        chenum->count++;
    }
}

static void evt_free_channel_enum(struct evt_channel_enum *chenum)
{
    DWORD i;

    for (i = 0; i < chenum->count; i++)
        heap_free(chenum->names[i]);
    heap_free(chenum->names);
}

/* Win11 lists every registered channel, classic logs included, sorted by name */
EVT_HANDLE WINAPI EvtOpenChannelEnum(EVT_HANDLE session, DWORD flags)
{
    struct evt_channel_enum *chenum;
    const WCHAR *server;
    HKEY root, key;
    DWORD capacity = 0, i, out;
    BOOL ok;

    TRACE("(%p %lu)\n", session, flags);

    server = session_server(session, &ok);
    if (!ok) return NULL;
    if (flags)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return NULL;
    }
    if (!(chenum = evt_alloc_object(EVT_TYPE_CHANNEL_ENUM, sizeof(*chenum))))
        return NULL;
    if (!open_eventlog_key(server, &root, &key))
    {
        DWORD err = GetLastError();
        heap_free(chenum);
        SetLastError(err);
        return NULL;
    }
    ok = add_subkeys(chenum, key, &capacity);
    RegCloseKey(key);
    if (ok && !RegOpenKeyExW(root ? root : HKEY_LOCAL_MACHINE, channels_keyW, 0, KEY_READ, &key))
    {
        ok = add_subkeys(chenum, key, &capacity);
        RegCloseKey(key);
    }
    if (root) RegCloseKey(root);
    if (!ok)
    {
        evt_free_channel_enum(chenum);
        heap_free(chenum);
        SetLastError(ERROR_OUTOFMEMORY);
        return NULL;
    }

    if (chenum->count)
    {
        qsort(chenum->names, chenum->count, sizeof(WCHAR *), compare_names);
        for (i = 1, out = 1; i < chenum->count; i++)
        {
            if (!lstrcmpiW(chenum->names[i], chenum->names[out - 1]))
                heap_free(chenum->names[i]);
            else
                chenum->names[out++] = chenum->names[i];
        }
        chenum->count = out;
    }
    return chenum;
}

BOOL WINAPI EvtNextChannelPath(EVT_HANDLE handle, DWORD buffer_len, WCHAR *buffer, DWORD *used)
{
    struct evt_channel_enum *chenum;
    DWORD len;

    TRACE("(%p %lu %p %p)\n", handle, buffer_len, buffer, used);

    if (!used || (buffer_len && !buffer))
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    if (!(chenum = evt_get_object(handle, EVT_TYPE_CHANNEL_ENUM)))
        return FALSE;
    if (chenum->index >= chenum->count)
    {
        SetLastError(ERROR_NO_MORE_ITEMS);
        return FALSE;
    }
    len = lstrlenW(chenum->names[chenum->index]);
    *used = len + 1;
    if (buffer_len < len + 1)
    {
        /* The entry is kept: the caller retries with a larger buffer */
        SetLastError(ERROR_INSUFFICIENT_BUFFER);
        return FALSE;
    }
    memcpy(buffer, chenum->names[chenum->index], (len + 1) * sizeof(WCHAR));
    chenum->index++;
    return TRUE;
}

/* --------------------------------------------------------------------------
 * Clear and export
 * -------------------------------------------------------------------------- */

BOOL WINAPI EvtClearLog(EVT_HANDLE session, const WCHAR *channel, const WCHAR *target, DWORD flags)
{
    const WCHAR *server;
    HANDLE log;
    BOOL ok, ret;

    TRACE("(%p %s %s %#lx)\n", session, debugstr_w(channel), debugstr_w(target), flags);

    server = session_server(session, &ok);
    if (!ok) return FALSE;
    if (flags || !channel)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    if (!(log = evt_open_classic(server, channel, FALSE)))
        return FALSE;
    ret = ClearEventLogW(log, target);
    if (!ret)
    {
        DWORD err = GetLastError();
        CloseEventLog(log);
        SetLastError(err);
        return FALSE;
    }
    CloseEventLog(log);
    return TRUE;
}

/* Copies of the records a query returns, with the channel each one came from */
struct export_list
{
    EVENTLOGRECORD **records;
    WCHAR **channels;
    DWORD count;
    DWORD capacity;
};

static void free_export_list(struct export_list *list)
{
    DWORD i;

    for (i = 0; i < list->count; i++)
    {
        heap_free(list->records[i]);
        heap_free(list->channels[i]);
    }
    heap_free(list->records);
    heap_free(list->channels);
}

static BOOL collect_records(struct evt_result_set *set, struct export_list *list)
{
    ULONGLONG now = evt_now_filetime();
    const EVENTLOGRECORD *r;
    const WCHAR *channel;

    while ((r = evt_set_next(set, now, &channel)))
    {
        if (list->count == list->capacity)
        {
            DWORD cap = list->capacity ? list->capacity * 2 : 256;
            EVENTLOGRECORD **records = heap_realloc(list->records, cap * sizeof(*records));
            WCHAR **channels;

            if (!records) goto oom;
            list->records = records;
            if (!(channels = heap_realloc(list->channels, cap * sizeof(*channels)))) goto oom;
            list->channels = channels;
            list->capacity = cap;
        }
        if (!(list->records[list->count] = heap_alloc(r->Length))) goto oom;
        memcpy(list->records[list->count], r, r->Length);
        if (!(list->channels[list->count] = evt_strdupW(channel)))
        {
            heap_free(list->records[list->count]);
            goto oom;
        }
        list->count++;
    }
    return GetLastError() == ERROR_NO_MORE_ITEMS;

oom:
    SetLastError(ERROR_OUTOFMEMORY);
    return FALSE;
}

/* Writes the events of a channel or log file that match the query to a new .evtx file */
BOOL WINAPI EvtExportLog(EVT_HANDLE session, const WCHAR *path, const WCHAR *query, const WCHAR *file, DWORD flags)
{
    DWORD source = flags & (EvtExportLogChannelPath | EvtExportLogFilePath);
    struct export_list list = { 0 };
    struct evt_result_set *set;
    EVT_HANDLE handle;
    HANDLE out;
    DWORD err;
    BOOL ok;

    TRACE("(%p %s %s %s %#lx)\n", session, debugstr_w(path), debugstr_w(query), debugstr_w(file), flags);

    session_server(session, &ok);
    if (!ok) return FALSE;
    if (!path || !file || !*file || (source != EvtExportLogChannelPath && source != EvtExportLogFilePath) ||
        (flags & ~(EvtExportLogChannelPath | EvtExportLogFilePath | EvtExportLogTolerateQueryErrors |
                   EvtExportLogOverwrite)))
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    if (!(flags & EvtExportLogOverwrite) && GetFileAttributesW(file) != INVALID_FILE_ATTRIBUTES)
    {
        SetLastError(ERROR_FILE_EXISTS);
        return FALSE;
    }

    /* The same query EvtQuery runs, read forwards, then written in that order */
    handle = EvtQuery(session, path, query, (source == EvtExportLogChannelPath ? EvtQueryChannelPath : EvtQueryFilePath) |
                      EvtQueryForwardDirection | (flags & EvtExportLogTolerateQueryErrors ? EvtQueryTolerateQueryErrors : 0));
    if (!handle) return FALSE;
    set = evt_get_object(handle, EVT_TYPE_RESULT_SET);
    EnterCriticalSection(&set->cs);
    ok = collect_records(set, &list);
    LeaveCriticalSection(&set->cs);
    err = GetLastError();
    EvtClose(handle);
    if (!ok)
    {
        free_export_list(&list);
        SetLastError(err);
        return FALSE;
    }

    out = CreateFileW(file, GENERIC_READ | GENERIC_WRITE, 0, NULL,
                      (flags & EvtExportLogOverwrite) ? CREATE_ALWAYS : CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    if (out == INVALID_HANDLE_VALUE)
    {
        err = GetLastError();
        free_export_list(&list);
        SetLastError(err == ERROR_ALREADY_EXISTS ? ERROR_FILE_EXISTS : err);
        return FALSE;
    }
    ok = evtx_write(out, (const EVENTLOGRECORD * const *)list.records, (const WCHAR * const *)list.channels, list.count);
    err = GetLastError();
    CloseHandle(out);
    free_export_list(&list);
    if (!ok)
    {
        DeleteFileW(file);
        SetLastError(err);
        return FALSE;
    }
    return TRUE;
}

/* Returns a Win32 error code, not a BOOL */
DWORD WINAPI EvtGetExtendedStatus(DWORD buffer_size, WCHAR *buffer, DWORD *used)
{
    TRACE("(%lu %p %p)\n", buffer_size, buffer, used);

    if (!used || !buffer)
        return ERROR_INVALID_PARAMETER;
    /* No call of this implementation leaves extended status behind */
    *used = 0;
    if (buffer_size)
        buffer[0] = 0;
    return ERROR_SUCCESS;
}

/* --------------------------------------------------------------------------
 * Channel configuration (classic log settings)
 * -------------------------------------------------------------------------- */

EVT_HANDLE WINAPI EvtOpenChannelConfig(EVT_HANDLE session, LPCWSTR channel, DWORD flags)
{
    struct evt_channel_config *config;
    const WCHAR *server;
    WCHAR keyname[256];
    DWORD value, size;
    BOOL ok;

    TRACE("(%p %s %lu)\n", session, debugstr_w(channel), flags);

    server = session_server(session, &ok);
    if (!ok) return NULL;
    if (flags || !channel)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return NULL;
    }
    if (server)
    {
        FIXME("remote channel configuration is not supported\n");
        SetLastError(ERROR_NOT_SUPPORTED);
        return NULL;
    }
    if (!evt_channel_exists(NULL, channel))
        return NULL;
    if (lstrlenW(channel) + ARRAY_SIZE(channels_keyW) + 1 > ARRAY_SIZE(keyname))
    {
        SetLastError(ERROR_EVT_CHANNEL_NOT_FOUND);
        return NULL;
    }
    if (!(config = evt_alloc_object(EVT_TYPE_CHANNEL_CONFIG, sizeof(*config))))
        return NULL;
    config->name = evt_strdupW(channel);
    config->winevt = !classic_log_exists(NULL, channel);
    if (config->winevt)
        winevt_channel(NULL, channel, &config->type, &config->enabled);
    lstrcpyW(keyname, config->winevt ? channels_keyW : eventlog_keyW);
    lstrcatW(keyname, L"\\");
    lstrcatW(keyname, channel);
    config->keyname = evt_strdupW(keyname);
    if (!config->name || !config->keyname)
    {
        heap_free(config->name);
        heap_free(config->keyname);
        heap_free(config);
        SetLastError(ERROR_OUTOFMEMORY);
        return NULL;
    }
    size = sizeof(value);
    config->max_size = RegGetValueW(HKEY_LOCAL_MACHINE, keyname, L"MaxSize", RRF_RT_REG_DWORD, NULL, &value, &size)
                       ? (config->winevt ? 1052672 : 0x80000) : value;
    size = sizeof(value);
    config->retention = RegGetValueW(HKEY_LOCAL_MACHINE, keyname, L"Retention", RRF_RT_REG_DWORD, NULL, &value, &size)
                        ? 0 : value;
    size = sizeof(value);
    config->auto_backup = !RegGetValueW(HKEY_LOCAL_MACHINE, keyname, L"AutoBackupLogFiles", RRF_RT_REG_DWORD, NULL, &value, &size) &&
                          value;
    return config;
}

/* The registry value that holds a channel's access descriptor (SDDL; the service parses it) */
static const WCHAR *access_value(const struct evt_channel_config *config)
{
    return config->winevt ? L"ChannelAccess" : L"CustomSD";
}

static BOOL put_string(EVT_VARIANT *v, DWORD size, DWORD *used, const WCHAR *str)
{
    DWORD need = sizeof(EVT_VARIANT) + (lstrlenW(str) + 1) * sizeof(WCHAR);

    *used = need;
    if (size < need || !v)
    {
        SetLastError(ERROR_INSUFFICIENT_BUFFER);
        return FALSE;
    }
    memset(v, 0, sizeof(*v));
    v->Type = EvtVarTypeString;
    v->StringVal = (WCHAR *)(v + 1);
    lstrcpyW((WCHAR *)(v + 1), str);
    return TRUE;
}

BOOL WINAPI EvtGetChannelConfigProperty(EVT_HANDLE handle, EVT_CHANNEL_CONFIG_PROPERTY_ID id, DWORD flags,
                                        DWORD size, PEVT_VARIANT buffer, DWORD *used)
{
    struct evt_channel_config *config;
    WCHAR file[MAX_PATH];
    DWORD bytes;

    TRACE("(%p %i %lu %lu %p %p)\n", handle, id, flags, size, buffer, used);

    if (!used || flags)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    if (!(config = evt_get_object(handle, EVT_TYPE_CHANNEL_CONFIG)))
        return FALSE;

    switch (id)
    {
    case EvtChannelConfigEnabled:
        return put_uint64(buffer, size, used, config->winevt ? config->enabled : TRUE, EvtVarTypeBoolean);
    case EvtChannelConfigClassicEventlog:
        return put_uint64(buffer, size, used, !config->winevt, EvtVarTypeBoolean);
    case EvtChannelConfigType:
        return put_uint64(buffer, size, used, config->winevt ? config->type : 0 /* EvtChannelTypeAdmin */,
                          EvtVarTypeUInt32);
    case EvtChannelConfigOwningPublisher:
        bytes = sizeof(file);
        if (!config->winevt ||
            RegGetValueW(HKEY_LOCAL_MACHINE, config->keyname, L"OwningPublisher", RRF_RT_REG_SZ, NULL, file, &bytes))
            file[0] = 0;
        return put_string(buffer, size, used, file);
    case EvtChannelLoggingConfigRetention:
        /* Classic Retention: 0 = overwrite as needed; anything else keeps records */
        return put_uint64(buffer, size, used, config->retention != 0, EvtVarTypeBoolean);
    case EvtChannelLoggingConfigAutoBackup:
        return put_uint64(buffer, size, used, config->auto_backup, EvtVarTypeBoolean);
    case EvtChannelLoggingConfigMaxSize:
        return put_uint64(buffer, size, used, config->max_size, EvtVarTypeUInt64);
    case EvtChannelLoggingConfigLogFilePath:
        /* Stored value unexpanded, as Windows reports it; computed default otherwise */
        bytes = sizeof(file);
        if ((RegGetValueW(HKEY_LOCAL_MACHINE, config->keyname, L"File",
                          RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ | RRF_NOEXPAND, NULL, file, &bytes) || !file[0]) &&
            !channel_file_path(config->name, file, ARRAY_SIZE(file)))
            file[0] = 0;
        return put_string(buffer, size, used, file);
    case EvtChannelConfigAccess:
    {
        WCHAR *sddl;
        BOOL ok;

        /* No stored descriptor: not supported here, so callers fall back to the default */
        bytes = 0;
        if (RegGetValueW(HKEY_LOCAL_MACHINE, config->keyname, access_value(config), RRF_RT_REG_SZ, NULL, NULL, &bytes) ||
            !(sddl = heap_alloc(bytes + sizeof(WCHAR))))
            break;
        ok = !RegGetValueW(HKEY_LOCAL_MACHINE, config->keyname, access_value(config), RRF_RT_REG_SZ, NULL, sddl, &bytes);
        ok = ok && put_string(buffer, size, used, sddl);
        heap_free(sddl);
        return ok;
    }
    case EvtChannelPublishingConfigLevel:
    {
        DWORD value = 0;

        bytes = sizeof(value);
        if (!config->winevt || RegGetValueW(HKEY_LOCAL_MACHINE, config->keyname, L"Level", RRF_RT_REG_DWORD, NULL, &value, &bytes))
            value = 0;
        return put_uint64(buffer, size, used, value, EvtVarTypeUInt32);
    }
    case EvtChannelPublishingConfigKeywords:
    {
        ULONGLONG value = 0;

        bytes = sizeof(value);
        if (!config->winevt || RegGetValueW(HKEY_LOCAL_MACHINE, config->keyname, L"Keywords", RRF_RT_REG_QWORD, NULL, &value, &bytes))
            value = 0;
        return put_uint64(buffer, size, used, value, EvtVarTypeUInt64);
    }
    case EvtChannelConfigIsolation:
    {
        DWORD value;

        /* Classic logs: fixed, Security custom, System system, the rest application (Win11 values) */
        bytes = sizeof(value);
        if (!config->winevt)
            value = !lstrcmpiW(config->name, L"Security") ? 2 : !lstrcmpiW(config->name, L"System") ? 1 : 0;
        else if (RegGetValueW(HKEY_LOCAL_MACHINE, config->keyname, L"Isolation", RRF_RT_REG_DWORD, NULL, &value, &bytes))
            value = 0;
        return put_uint64(buffer, size, used, value, EvtVarTypeUInt32);
    }
    default:
        break;
    }
    FIXME("property %u is not supported\n", id);
    SetLastError(ERROR_NOT_SUPPORTED);
    return FALSE;
}

/* A log file the service may be pointed at: a local absolute path (environment strings allowed) */
/* The service expands the stored path in its own environment: only system-wide variables */
static BOOL valid_path_variables(const WCHAR *raw)
{
    static const WCHAR *const allowed[] = { L"SystemRoot", L"windir", L"SystemDrive", L"ProgramData" };
    const WCHAR *p = raw, *end;
    unsigned int i;

    while ((p = wcschr(p, '%')))
    {
        if (!(end = wcschr(p + 1, '%')))
            return FALSE;
        for (i = 0; i < ARRAY_SIZE(allowed); i++)
        {
            if (end - p - 1 == lstrlenW(allowed[i]) && !_wcsnicmp(p + 1, allowed[i], end - p - 1))
                break;
        }
        if (i == ARRAY_SIZE(allowed))
            return FALSE;
        p = end + 1;
    }
    return TRUE;
}

/* CON, PRN, AUX, NUL, COM1-9, LPT1-9, with or without an extension */
static BOOL is_dos_device_name(const WCHAR *name, size_t len)
{
    size_t base = 0;

    while (base < len && name[base] != '.')
        base++;
    while (base && name[base - 1] == ' ')
        base--;
    if (base == 3)
        return !_wcsnicmp(name, L"CON", 3) || !_wcsnicmp(name, L"PRN", 3) ||
               !_wcsnicmp(name, L"AUX", 3) || !_wcsnicmp(name, L"NUL", 3);
    if (base == 4 && name[3] >= '1' && name[3] <= '9')
        return !_wcsnicmp(name, L"COM", 3) || !_wcsnicmp(name, L"LPT", 3);
    return FALSE;
}

static BOOL valid_log_file_path(const WCHAR *raw)
{
    WCHAR path[MAX_PATH];
    DWORD len;
    const WCHAR *p, *part;

    if (!raw || !*raw || lstrlenW(raw) >= MAX_PATH || !valid_path_variables(raw))
        return FALSE;
    len = ExpandEnvironmentStringsW(raw, path, ARRAY_SIZE(path));
    if (!len || len > ARRAY_SIZE(path))
        return FALSE;
    if (!((path[0] >= 'A' && path[0] <= 'Z') || (path[0] >= 'a' && path[0] <= 'z')) || path[1] != ':' || path[2] != '\\')
        return FALSE;
    if (wcsstr(path, L"\\..\\") || !wcscmp(path + lstrlenW(path) - 3, L"\\.."))
        return FALSE;
    for (p = part = path + 3; ; p++)
    {
        if (*p == '\\' || !*p)
        {
            if (is_dos_device_name(part, p - part))
                return FALSE;
            part = p + 1;
        }
        if (!*p)
            break;
        if (*p < 32 || wcschr(L"*?\"<>|:/", *p))
            return FALSE;
    }
    return path[lstrlenW(path) - 1] != '\\';
}

static BOOL valid_sddl(const WCHAR *sddl)
{
    PSECURITY_DESCRIPTOR sd;

    if (!sddl || !*sddl || !ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl, SDDL_REVISION_1, &sd, NULL))
        return FALSE;
    LocalFree(sd);
    return TRUE;
}

static BOOL set_pending_string(WCHAR **slot, const WCHAR *str)
{
    WCHAR *copy = evt_strdupW(str);

    if (!copy)
    {
        SetLastError(ERROR_OUTOFMEMORY);
        return FALSE;
    }
    heap_free(*slot);
    *slot = copy;
    return TRUE;
}

BOOL WINAPI EvtSetChannelConfigProperty(EVT_HANDLE handle, EVT_CHANNEL_CONFIG_PROPERTY_ID id, DWORD flags,
                                        PEVT_VARIANT value)
{
    struct evt_channel_config *config;

    TRACE("(%p %i %lu %p)\n", handle, id, flags, value);

    if (!value || flags)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    if (!(config = evt_get_object(handle, EVT_TYPE_CHANNEL_CONFIG)))
        return FALSE;

    switch (id)
    {
    case EvtChannelLoggingConfigMaxSize:
        if (value->Type != EvtVarTypeUInt64 || value->UInt64Val < 0x10000 || value->UInt64Val > 0xFFFFFFFF)
        {
            SetLastError(ERROR_INVALID_PARAMETER);
            return FALSE;
        }
        config->max_size = (DWORD)value->UInt64Val;
        config->dirty = TRUE;
        return TRUE;
    case EvtChannelLoggingConfigRetention:
        if (value->Type != EvtVarTypeBoolean)
        {
            SetLastError(ERROR_INVALID_PARAMETER);
            return FALSE;
        }
        /* WINEVT Retention is a flag; the classic value is seconds (all ones = never overwrite) */
        config->retention = value->BooleanVal ? (config->winevt ? 1 : 0xFFFFFFFF) : 0;
        config->dirty = TRUE;
        return TRUE;
    case EvtChannelLoggingConfigAutoBackup:
        if (value->Type != EvtVarTypeBoolean)
        {
            SetLastError(ERROR_INVALID_PARAMETER);
            return FALSE;
        }
        config->auto_backup = !!value->BooleanVal;
        config->dirty = TRUE;
        return TRUE;
    case EvtChannelConfigEnabled:
        if (value->Type != EvtVarTypeBoolean)
        {
            SetLastError(ERROR_INVALID_PARAMETER);
            return FALSE;
        }
        /* A classic log is always on; like Win11, the save then fails with 87 */
        if (!config->winevt)
        {
            config->classic_enabled_set = config->dirty = TRUE;
            return TRUE;
        }
        config->enabled = !!value->BooleanVal;
        config->enabled_dirty = config->dirty = TRUE;
        return TRUE;
    /* As on Win11, values are checked when the configuration is saved, not here */
    case EvtChannelLoggingConfigLogFilePath:
    case EvtChannelConfigAccess:
        if (value->Type != EvtVarTypeString || !value->StringVal)
        {
            SetLastError(ERROR_INVALID_PARAMETER);
            return FALSE;
        }
        if (!set_pending_string(id == EvtChannelConfigAccess ? &config->access : &config->file, value->StringVal))
            return FALSE;
        config->dirty = TRUE;
        return TRUE;
    case EvtChannelPublishingConfigLevel:
        /* A level is a byte: 0 means every level */
        if (value->Type == EvtVarTypeUInt32 && value->UInt32Val <= 255)
            config->level = value->UInt32Val;
        else if (value->Type == EvtVarTypeUInt64 && value->UInt64Val <= 255)
            config->level = (DWORD)value->UInt64Val;
        else
        {
            SetLastError(ERROR_INVALID_PARAMETER);
            return FALSE;
        }
        config->level_set = config->dirty = TRUE;
        return TRUE;
    case EvtChannelPublishingConfigKeywords:
        if (value->Type == EvtVarTypeUInt64)
            config->keywords = value->UInt64Val;
        else if (value->Type == EvtVarTypeUInt32)
            config->keywords = value->UInt32Val;
        else
        {
            SetLastError(ERROR_INVALID_PARAMETER);
            return FALSE;
        }
        config->keywords_set = config->dirty = TRUE;
        return TRUE;
    case EvtChannelConfigIsolation:
        if (value->Type == EvtVarTypeUInt32)
            config->isolation = value->UInt32Val;
        else if (value->Type == EvtVarTypeUInt64 && value->UInt64Val <= MAXDWORD)
            config->isolation = (DWORD)value->UInt64Val;
        else
        {
            SetLastError(ERROR_INVALID_PARAMETER);
            return FALSE;
        }
        config->isolation_set = config->dirty = TRUE;
        return TRUE;
    default:
        FIXME("property %u is not supported\n", id);
        SetLastError(ERROR_NOT_SUPPORTED);
        return FALSE;
    }
}

BOOL WINAPI EvtSaveChannelConfig(EVT_HANDLE handle, DWORD flags)
{
    struct evt_channel_config *config;
    HKEY key;
    LONG err;

    TRACE("(%p,%08lx)\n", handle, flags);

    if (flags)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    if (!(config = evt_get_object(handle, EVT_TYPE_CHANNEL_CONFIG)))
        return FALSE;
    if (!config->dirty)
        return TRUE;
    /* Refused before anything is written, so a failed save changes nothing. Classic logs have a
     * fixed isolation and are always on (Win11 gives 87); the path and SDDL checks are stricter than
     * Win11, which stores any string: the service runs as SYSTEM and opens that file. */
    if ((!config->winevt && (config->isolation_set || config->classic_enabled_set || config->level_set ||
                             config->keywords_set)) ||
        (config->isolation_set && config->isolation > 2 /* EvtChannelIsolationTypeCustom */) ||
        (config->file && !valid_log_file_path(config->file)) ||
        (config->access && !valid_sddl(config->access)))
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    /* No privilege check here: the ACL of the channel key decides, as on Win11 */
    err = RegOpenKeyExW(HKEY_LOCAL_MACHINE, config->keyname, 0, KEY_SET_VALUE, &key);
    if (!err)
    {
        DWORD flag;

        err = RegSetValueExW(key, L"MaxSize", 0, REG_DWORD, (BYTE *)&config->max_size, sizeof(DWORD));
        if (!err)
            err = RegSetValueExW(key, L"Retention", 0, REG_DWORD, (BYTE *)&config->retention, sizeof(DWORD));
        flag = config->auto_backup;
        if (!err)
            err = RegSetValueExW(key, L"AutoBackupLogFiles", 0, REG_DWORD, (BYTE *)&flag, sizeof(DWORD));
        flag = config->enabled;
        if (!err && config->enabled_dirty)
            err = RegSetValueExW(key, L"Enabled", 0, REG_DWORD, (BYTE *)&flag, sizeof(DWORD));
        if (!err && config->file)
            err = RegSetValueExW(key, L"File", 0, REG_EXPAND_SZ, (BYTE *)config->file,
                                 (lstrlenW(config->file) + 1) * sizeof(WCHAR));
        if (!err && config->access)
            err = RegSetValueExW(key, access_value(config), 0, REG_SZ, (BYTE *)config->access,
                                 (lstrlenW(config->access) + 1) * sizeof(WCHAR));
        if (!err && config->isolation_set)
            err = RegSetValueExW(key, L"Isolation", 0, REG_DWORD, (BYTE *)&config->isolation, sizeof(DWORD));
        if (!err && config->level_set)
            err = RegSetValueExW(key, L"Level", 0, REG_DWORD, (BYTE *)&config->level, sizeof(DWORD));
        if (!err && config->keywords_set)
            err = RegSetValueExW(key, L"Keywords", 0, REG_QWORD, (BYTE *)&config->keywords, sizeof(ULONGLONG));
        RegCloseKey(key);
    }
    if (err)
    {
        SetLastError(err);
        return FALSE;
    }
    config->dirty = config->enabled_dirty = config->isolation_set = config->level_set = config->keywords_set = FALSE;
    heap_free(config->file);
    heap_free(config->access);
    config->file = config->access = NULL;
    return TRUE;
}

/* --------------------------------------------------------------------------
 * Close and cancel
 * -------------------------------------------------------------------------- */

BOOL WINAPI EvtClose(EVT_HANDLE handle)
{
    struct evt_object *obj;

    TRACE("(%p)\n", handle);

    if (!(obj = evt_get_object(handle, EVT_TYPE_ANY)))
        return FALSE;

    switch (obj->type)
    {
    case EVT_TYPE_SESSION:
        heap_free(((struct evt_session *)obj)->server);
        break;
    case EVT_TYPE_LOG:
        CloseEventLog(((struct evt_log *)obj)->classic);
        heap_free(((struct evt_log *)obj)->path);
        break;
    case EVT_TYPE_CHANNEL_ENUM:
        evt_free_channel_enum((struct evt_channel_enum *)obj);
        break;
    case EVT_TYPE_CHANNEL_CONFIG:
        heap_free(((struct evt_channel_config *)obj)->name);
        heap_free(((struct evt_channel_config *)obj)->keyname);
        heap_free(((struct evt_channel_config *)obj)->file);
        heap_free(((struct evt_channel_config *)obj)->access);
        break;
    case EVT_TYPE_RESULT_SET:
        evt_free_result_set((struct evt_result_set *)obj);
        break;
    case EVT_TYPE_EVENT:
        evt_free_event((struct evt_event *)obj);
        break;
    case EVT_TYPE_RENDER_CONTEXT:
        evt_free_render_context((struct evt_render_context *)obj);
        break;
    case EVT_TYPE_BOOKMARK:
        heap_free(((struct evt_bookmark *)obj)->channel);
        break;
    case EVT_TYPE_PUBLISHER:
        evt_free_publisher((struct evt_publisher *)obj);
        break;
    case EVT_TYPE_PUBLISHER_ENUM:
        evt_free_publisher_enum((struct evt_publisher_enum *)obj);
        break;
    case EVT_TYPE_EVENT_METADATA_ENUM:
        evt_release_manifest(((struct evt_event_metadata_enum *)obj)->manifest);
        break;
    case EVT_TYPE_EVENT_METADATA:
        evt_release_manifest(((struct evt_event_metadata *)obj)->manifest);
        break;
    case EVT_TYPE_OBJECT_ARRAY:
        evt_release_manifest(((struct evt_object_array *)obj)->manifest);
        break;
    case EVT_TYPE_SUBSCRIPTION:
        /* Frees the object itself, possibly later from its own thread */
        return evt_close_subscription((struct evt_subscription *)obj);
    }
    obj->magic = 0;
    heap_free(obj);
    return TRUE;
}

BOOL WINAPI EvtCancel(EVT_HANDLE handle)
{
    struct evt_object *obj;

    TRACE("(%p)\n", handle);

    if (!handle)
        return TRUE;   /* no pending operation on the calling thread */
    if (!(obj = evt_get_object(handle, EVT_TYPE_ANY)))
        return FALSE;
    if (obj->type == EVT_TYPE_RESULT_SET)
    {
        ((struct evt_result_set *)obj)->cancelled = TRUE;
        return TRUE;
    }
    if (obj->type == EVT_TYPE_SUBSCRIPTION)
        return evt_cancel_subscription((struct evt_subscription *)obj);
    return TRUE;
}
