/*
 * PROJECT:     LiberNT wevtapi
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Publisher metadata and message formatting for classic event sources
 * COPYRIGHT:   Copyright 2026 LeewayOpenSoftware
 */

#include <stdio.h>
#include <wchar.h>

#include "wevtapi_private.h"

WINE_DEFAULT_DEBUG_CHANNEL(wevtapi);

static const WCHAR eventlog_keyW[] = L"SYSTEM\\CurrentControlSet\\Services\\EventLog";

#define KEYWORD_CLASSIC         0x0080000000000000ULL
#define KEYWORD_AUDIT_SUCCESS   0x0020000000000000ULL
#define KEYWORD_AUDIT_FAILURE   0x0010000000000000ULL

struct msgbuf
{
    WCHAR *buf;
    SIZE_T len, cap;
    BOOL error;
};

static void mb_append_n(struct msgbuf *mb, const WCHAR *s, SIZE_T n)
{
    WCHAR *grown;
    SIZE_T cap;

    if (mb->error) return;
    if (mb->len + n + 1 > mb->cap)
    {
        cap = max(mb->cap * 2, mb->len + n + 256);
        if (!(grown = heap_realloc(mb->buf, cap * sizeof(WCHAR))))
        {
            mb->error = TRUE;
            return;
        }
        mb->buf = grown;
        mb->cap = cap;
    }
    memcpy(mb->buf + mb->len, s, n * sizeof(WCHAR));
    mb->len += n;
    mb->buf[mb->len] = 0;
}

static void mb_append(struct msgbuf *mb, const WCHAR *s)
{
    mb_append_n(mb, s, lstrlenW(s));
}

static void mb_append_escaped(struct msgbuf *mb, const WCHAR *s)
{
    const WCHAR *start = s;

    for (; *s; s++)
    {
        const WCHAR *ent = NULL;
        switch (*s)
        {
        case '&': ent = L"&amp;"; break;
        case '<': ent = L"&lt;"; break;
        case '>': ent = L"&gt;"; break;
        }
        if (!ent) continue;
        mb_append_n(mb, start, s - start);
        mb_append(mb, ent);
        start = s + 1;
    }
    mb_append_n(mb, start, s - start);
}

static WCHAR *mb_finish(struct msgbuf *mb)
{
    if (mb->error)
    {
        heap_free(mb->buf);
        return NULL;
    }
    if (!mb->buf) mb_append_n(mb, L"", 0);
    return mb->error ? NULL : mb->buf;
}

static void trim_line_ends(WCHAR *s)
{
    SIZE_T len = lstrlenW(s);
    while (len && (s[len - 1] == '\r' || s[len - 1] == '\n')) s[--len] = 0;
}

static BOOL source_key_name(const WCHAR *channel, const WCHAR *source, WCHAR *keyname, SIZE_T count)
{
    if (!channel || !source || !*source || wcschr(source, '\\') || wcschr(source, '/') ||
        lstrlenW(channel) + lstrlenW(source) + ARRAY_SIZE(eventlog_keyW) + 2 > count)
        return FALSE;
    lstrcpyW(keyname, eventlog_keyW);
    lstrcatW(keyname, L"\\");
    lstrcatW(keyname, channel);
    lstrcatW(keyname, L"\\");
    lstrcatW(keyname, source);
    return TRUE;
}

static BOOL source_exists(const WCHAR *channel, const WCHAR *source)
{
    WCHAR keyname[512];
    HKEY key;

    if (!source_key_name(channel, source, keyname, ARRAY_SIZE(keyname)))
        return FALSE;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, keyname, 0, KEY_READ, &key))
        return FALSE;
    RegCloseKey(key);
    return TRUE;
}

static WCHAR *find_source_channel(const WCHAR *source)
{
    HKEY key;
    WCHAR log[256], *channel = NULL;
    DWORD i, len;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, eventlog_keyW, 0, KEY_READ, &key))
        return NULL;
    for (i = 0; !channel; i++)
    {
        len = ARRAY_SIZE(log);
        if (RegEnumKeyExW(key, i, log, &len, NULL, NULL, NULL, NULL))
            break;
        if (source_exists(log, source))
            channel = evt_strdupW(log);
    }
    RegCloseKey(key);
    return channel;
}

static WCHAR *read_string_value(const WCHAR *keyname, const WCHAR *value)
{
    DWORD size = 0;
    WCHAR *data;

    if (RegGetValueW(HKEY_LOCAL_MACHINE, keyname, value, RRF_RT_REG_SZ, NULL, NULL, &size))
        return NULL;
    size += 1024 * sizeof(WCHAR);
    if (!(data = heap_alloc(size + sizeof(WCHAR))))
        return NULL;
    if (RegGetValueW(HKEY_LOCAL_MACHINE, keyname, value, RRF_RT_REG_SZ, NULL, data, &size))
    {
        heap_free(data);
        return NULL;
    }
    return data;
}

static WCHAR *read_source_value(const WCHAR *channel, const WCHAR *source, const WCHAR *value)
{
    WCHAR keyname[512];

    if (!source_key_name(channel, source, keyname, ARRAY_SIZE(keyname)))
        return NULL;
    return read_string_value(keyname, value);
}

/* The message DLLs named by a ';' list, loaded as data for the duration of one call */
struct message_files
{
    HMODULE *modules;
    DWORD count;
};

static void load_message_files(WCHAR *files, struct message_files *mf)
{
    WCHAR *path, *next;
    HMODULE *grown;

    mf->modules = NULL;
    mf->count = 0;
    for (path = files; path && *path; path = next)
    {
        next = wcschr(path, ';');
        if (next) *next++ = 0;
        while (*path == ' ') path++;
        if (!*path) continue;
        if (!(grown = heap_realloc(mf->modules, (mf->count + 1) * sizeof(HMODULE))))
            break;
        mf->modules = grown;
        if ((mf->modules[mf->count] = LoadLibraryExW(path, NULL, LOAD_LIBRARY_AS_DATAFILE)))
            mf->count++;
    }
}

static void free_message_files(struct message_files *mf)
{
    DWORD i;
    for (i = 0; i < mf->count; i++) FreeLibrary(mf->modules[i]);
    heap_free(mf->modules);
    mf->modules = NULL;
    mf->count = 0;
}

/* The template of a message from the first file that has it; LocalFree'd by the caller */
static WCHAR *load_template(const struct message_files *mf, DWORD id, LANGID lang)
{
    WCHAR *text = NULL;
    DWORD i;

    for (i = 0; i < mf->count && !text; i++)
    {
        if (!FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_HMODULE | FORMAT_MESSAGE_IGNORE_INSERTS,
                            mf->modules[i], id, lang, (WCHAR *)&text, 0, NULL) && lang)
        {
            text = NULL;
            FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_HMODULE | FORMAT_MESSAGE_IGNORE_INSERTS,
                           mf->modules[i], id, 0, (WCHAR *)&text, 0, NULL);
        }
    }
    return text;
}

static WCHAR *load_source_message(const WCHAR *channel, const WCHAR *source, const WCHAR *value, DWORD id,
                                  LANGID lang, DWORD *status)
{
    struct message_files mf;
    WCHAR *files, *text;

    if (!(files = read_source_value(channel, source, value)))
    {
        *status = ERROR_EVT_MESSAGE_NOT_FOUND;
        return NULL;
    }
    load_message_files(files, &mf);
    heap_free(files);
    text = load_template(&mf, id, lang);
    free_message_files(&mf);
    if (!text)
        *status = ERROR_EVT_MESSAGE_LOCALE_NOT_FOUND;
    return text;
}

struct expand_context
{
    const WCHAR *channel;
    const WCHAR *source;
    LANGID lang;
    struct message_files parameters;
    BOOL parameters_loaded;
    const WCHAR *parameter_files;    /* a manifest publisher's ParameterFileName */
};

static void expand_context_init(struct expand_context *ctx, const WCHAR *channel, const WCHAR *source, LANGID lang)
{
    memset(ctx, 0, sizeof(*ctx));
    ctx->channel = channel;
    ctx->source = source;
    ctx->lang = lang;
}

static void expand_context_free(struct expand_context *ctx)
{
    free_message_files(&ctx->parameters);
}

/* %%N parameter inserts, resolved through the source's ParameterMessageFile; the files are loaded once per call */
static WCHAR *expand_parameters(const WCHAR *text, struct expand_context *ctx, DWORD *status)
{
    struct msgbuf mb = { 0 };
    const WCHAR *p = text;
    WCHAR *end, *param;
    DWORD id;

    while (*p)
    {
        if (p[0] != '%' || p[1] != '%' || !iswdigit(p[2]))
        {
            mb_append_n(&mb, p, 1);
            p++;
            continue;
        }
        id = wcstoul(p + 2, &end, 10);
        if (!ctx->parameters_loaded)
        {
            WCHAR *files = ctx->parameter_files ? evt_strdupW(ctx->parameter_files)
                                                : read_source_value(ctx->channel, ctx->source, L"ParameterMessageFile");
            if (files) load_message_files(files, &ctx->parameters);
            heap_free(files);
            ctx->parameters_loaded = TRUE;
        }
        if ((param = load_template(&ctx->parameters, id, ctx->lang)))
        {
            trim_line_ends(param);
            mb_append(&mb, param);
            LocalFree(param);
        }
        else
        {
            *status = ERROR_EVT_UNRESOLVED_PARAMETER_INSERT;
            mb_append_n(&mb, p, end - p);
        }
        p = end;
    }
    return mb_finish(&mb);
}

/* Expands %N, %n, %r, %t, %0 and %% ourselves: FormatMessage with an argument
 * array reads past it when the template names more inserts than there are. */
static WCHAR *expand_template(const WCHAR *tmpl, const WCHAR **args, DWORD count, struct expand_context *ctx,
                              DWORD *status)
{
    struct msgbuf mb = { 0 };
    const WCHAR *p = tmpl, *q;
    WCHAR *expanded, *result;
    DWORD n;
    BOOL params = FALSE;

    *status = ERROR_SUCCESS;
    while (*p)
    {
        if (*p != '%')
        {
            mb_append_n(&mb, p, 1);
            p++;
            continue;
        }
        if (p[1] == '0')
            break;
        if (iswdigit(p[1]))
        {
            q = p + 1;
            n = *q++ - '0';
            if (iswdigit(*q)) n = n * 10 + (*q++ - '0');
            if (*q == '!')
            {
                const WCHAR *close = wcschr(q + 1, '!');
                if (close) q = close + 1;
            }
            if (n >= 1 && n <= count && args[n - 1])
            {
                mb_append(&mb, args[n - 1]);
                if (wcsstr(args[n - 1], L"%%")) params = TRUE;
            }
            else
            {
                *status = ERROR_EVT_UNRESOLVED_VALUE_INSERT;
                mb_append_n(&mb, p, q - p);
            }
            p = q;
            continue;
        }
        switch (p[1])
        {
        case 'n': mb_append(&mb, L"\r\n"); break;
        case 'r': mb_append(&mb, L"\r"); break;
        case 't': mb_append(&mb, L"\t"); break;
        case '%':
            mb_append(&mb, L"%");
            if (iswdigit(p[2]))
            {
                mb_append(&mb, L"%");
                params = TRUE;
            }
            break;
        case 0:
            mb_append(&mb, L"%");
            p++;
            continue;
        default:
            mb_append_n(&mb, p, 2);
            break;
        }
        p += 2;
    }
    if (!(expanded = mb_finish(&mb)))
        return NULL;
    if (!params)
        return expanded;
    result = expand_parameters(expanded, ctx, status);
    heap_free(expanded);
    return result;
}

static WCHAR *variant_to_string(const EVT_VARIANT *v)
{
    WCHAR buf[64], *sid = NULL, *result;
    SYSTEMTIME st;
    FILETIME ft;
    int len;

    switch (v->Type)
    {
    case EvtVarTypeString:
        return evt_strdupW(v->StringVal ? v->StringVal : L"");
    case EvtVarTypeAnsiString:
        if (!v->AnsiStringVal) return evt_strdupW(L"");
        len = MultiByteToWideChar(CP_ACP, 0, v->AnsiStringVal, -1, NULL, 0);
        if (!len || !(result = heap_alloc(len * sizeof(WCHAR)))) return NULL;
        MultiByteToWideChar(CP_ACP, 0, v->AnsiStringVal, -1, result, len);
        return result;
    case EvtVarTypeSByte:   _snwprintf(buf, ARRAY_SIZE(buf), L"%d", v->SByteVal); break;
    case EvtVarTypeByte:    _snwprintf(buf, ARRAY_SIZE(buf), L"%u", v->ByteVal); break;
    case EvtVarTypeInt16:   _snwprintf(buf, ARRAY_SIZE(buf), L"%d", v->Int16Val); break;
    case EvtVarTypeUInt16:  _snwprintf(buf, ARRAY_SIZE(buf), L"%u", v->UInt16Val); break;
    case EvtVarTypeInt32:   _snwprintf(buf, ARRAY_SIZE(buf), L"%d", v->Int32Val); break;
    case EvtVarTypeUInt32:  _snwprintf(buf, ARRAY_SIZE(buf), L"%u", v->UInt32Val); break;
    case EvtVarTypeInt64:   _snwprintf(buf, ARRAY_SIZE(buf), L"%I64d", v->Int64Val); break;
    case EvtVarTypeUInt64:  _snwprintf(buf, ARRAY_SIZE(buf), L"%I64u", v->UInt64Val); break;
    case EvtVarTypeSizeT:   _snwprintf(buf, ARRAY_SIZE(buf), L"%I64u", (ULONGLONG)v->SizeTVal); break;
    case EvtVarTypeHexInt32: _snwprintf(buf, ARRAY_SIZE(buf), L"0x%X", v->UInt32Val); break;
    case EvtVarTypeHexInt64: _snwprintf(buf, ARRAY_SIZE(buf), L"0x%I64X", v->UInt64Val); break;
    case EvtVarTypeSingle:  _snwprintf(buf, ARRAY_SIZE(buf), L"%g", v->SingleVal); break;
    case EvtVarTypeDouble:  _snwprintf(buf, ARRAY_SIZE(buf), L"%g", v->DoubleVal); break;
    case EvtVarTypeBoolean: return evt_strdupW(v->BooleanVal ? L"true" : L"false");
    case EvtVarTypeGuid:
        if (!v->GuidVal) return evt_strdupW(L"");
        _snwprintf(buf, ARRAY_SIZE(buf), L"{%08X-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X}",
                   v->GuidVal->Data1, v->GuidVal->Data2, v->GuidVal->Data3,
                   v->GuidVal->Data4[0], v->GuidVal->Data4[1], v->GuidVal->Data4[2], v->GuidVal->Data4[3],
                   v->GuidVal->Data4[4], v->GuidVal->Data4[5], v->GuidVal->Data4[6], v->GuidVal->Data4[7]);
        break;
    case EvtVarTypeFileTime:
        ft.dwLowDateTime = (DWORD)v->FileTimeVal;
        ft.dwHighDateTime = (DWORD)(v->FileTimeVal >> 32);
        if (!FileTimeToSystemTime(&ft, &st)) return evt_strdupW(L"");
        _snwprintf(buf, ARRAY_SIZE(buf), L"%04u-%02u-%02uT%02u:%02u:%02u.%03uZ",
                   st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
        break;
    case EvtVarTypeSysTime:
        if (!v->SysTimeVal) return evt_strdupW(L"");
        _snwprintf(buf, ARRAY_SIZE(buf), L"%04u-%02u-%02uT%02u:%02u:%02u.%03uZ",
                   v->SysTimeVal->wYear, v->SysTimeVal->wMonth, v->SysTimeVal->wDay, v->SysTimeVal->wHour,
                   v->SysTimeVal->wMinute, v->SysTimeVal->wSecond, v->SysTimeVal->wMilliseconds);
        break;
    case EvtVarTypeSid:
        if (!v->SidVal || !ConvertSidToStringSidW(v->SidVal, &sid)) return evt_strdupW(L"");
        result = evt_strdupW(sid);
        LocalFree(sid);
        return result;
    default:
        return evt_strdupW(L"");
    }
    buf[ARRAY_SIZE(buf) - 1] = 0;
    return evt_strdupW(buf);
}

static void free_args(WCHAR **args, DWORD count)
{
    DWORD i;
    if (!args) return;
    for (i = 0; i < count; i++) heap_free(args[i]);
    heap_free(args);
}

static WCHAR **collect_args(const struct evt_event *event, const EVT_VARIANT *values, DWORD count, DWORD *out_count)
{
    WCHAR **args;
    DWORD i, n;

    if (values && count)
        n = count;
    else if (event)
        n = event->record->NumStrings;
    else
        n = 0;
    *out_count = n;
    if (!n) return NULL;
    if (!(args = heap_alloc_zero(n * sizeof(*args))))
    {
        *out_count = 0;
        return NULL;
    }
    for (i = 0; i < n; i++)
    {
        if (values && count)
            args[i] = variant_to_string(&values[i]);
        else
        {
            const WCHAR *s = evt_record_string_at(event->record, i);
            args[i] = evt_strdupW(s ? s : L"");
        }
        if (!args[i])
        {
            free_args(args, n);
            *out_count = 0;
            return NULL;
        }
    }
    return args;
}

static LANGID publisher_langid(const struct evt_publisher *pub)
{
    return pub->locale ? LANGIDFROMLCID(pub->locale) : 0;
}

/* The event's own log wins when the source is registered there too */
static const WCHAR *publisher_channel(const struct evt_publisher *pub, const struct evt_event *event)
{
    if (event && pub->name && event->channel && lstrcmpiW(event->channel, pub->channel) &&
        source_exists(event->channel, pub->name))
        return event->channel;
    return pub->channel;
}

static WCHAR *format_message_id(const struct evt_publisher *pub, const struct evt_event *event, DWORD id,
                                const EVT_VARIANT *values, DWORD count, DWORD *status)
{
    struct expand_context ctx;
    const WCHAR *channel = publisher_channel(pub, event);
    WCHAR *tmpl, **args, *text;
    DWORD n;

    if (!(tmpl = load_source_message(channel, pub->name, L"EventMessageFile", id, publisher_langid(pub), status)))
        return NULL;
    args = collect_args(event, values, count, &n);
    expand_context_init(&ctx, channel, pub->name, publisher_langid(pub));
    text = expand_template(tmpl, (const WCHAR **)args, n, &ctx, status);
    expand_context_free(&ctx);
    free_args(args, n);
    LocalFree(tmpl);
    if (!text)
    {
        *status = ERROR_OUTOFMEMORY;
        return NULL;
    }
    trim_line_ends(text);
    return text;
}

static const WCHAR *level_name(BYTE level)
{
    switch (level)
    {
    case 1: return L"Critical";
    case 2: return L"Error";
    case 3: return L"Warning";
    case 4: return L"Information";
    case 5: return L"Verbose";
    /* FIXME: level 0 (classic audit records) is shown as Information; winmeta names it Log Always */
    case 0: return L"Information";
    }
    return NULL;
}

static WCHAR *format_level(const struct evt_event *event, DWORD *status)
{
    const WCHAR *name = level_name(evt_record_level(event->record));
    if (!name)
    {
        *status = ERROR_EVT_MESSAGE_ID_NOT_FOUND;
        return NULL;
    }
    return evt_strdupW(name);
}

/* A template without inserts (category or channel name), expanded and trimmed */
static WCHAR *plain_message(WCHAR *tmpl, const WCHAR *channel, const WCHAR *source, LANGID lang, DWORD *status)
{
    struct expand_context ctx;
    WCHAR *text;
    DWORD ignored;

    expand_context_init(&ctx, channel, source, lang);
    text = expand_template(tmpl, NULL, 0, &ctx, &ignored);
    expand_context_free(&ctx);
    LocalFree(tmpl);
    if (!text)
    {
        *status = ERROR_OUTOFMEMORY;
        return NULL;
    }
    trim_line_ends(text);
    return text;
}

static WCHAR *format_task(const struct evt_publisher *pub, const struct evt_event *event, DWORD *status)
{
    const WCHAR *channel = publisher_channel(pub, event);
    WCHAR *tmpl;
    DWORD ignored;

    if (!event->record->EventCategory ||
        !(tmpl = load_source_message(channel, pub->name, L"CategoryMessageFile", event->record->EventCategory,
                                     publisher_langid(pub), &ignored)))
    {
        *status = ERROR_EVT_MESSAGE_ID_NOT_FOUND;
        return NULL;
    }
    return plain_message(tmpl, channel, pub->name, publisher_langid(pub), status);
}

static WCHAR *format_keywords(const struct evt_event *event, SIZE_T *len, DWORD *status)
{
    static const struct { ULONGLONG mask; const WCHAR *name; } names[] =
    {
        { KEYWORD_AUDIT_FAILURE, L"Audit Failure" },
        { KEYWORD_AUDIT_SUCCESS, L"Audit Success" },
        { KEYWORD_CLASSIC, L"Classic" },
    };
    ULONGLONG keywords = evt_record_keywords(event->record);
    struct msgbuf mb = { 0 };
    WCHAR *text;
    SIZE_T i;

    for (i = 0; i < ARRAY_SIZE(names); i++)
    {
        if (!(keywords & names[i].mask)) continue;
        mb_append_n(&mb, names[i].name, lstrlenW(names[i].name) + 1);
    }
    if (!mb.len)
    {
        heap_free(mb.buf);
        *status = ERROR_EVT_MESSAGE_ID_NOT_FOUND;
        return NULL;
    }
    *len = mb.len;
    if (!(text = mb_finish(&mb)))
        *status = ERROR_OUTOFMEMORY;
    return text;
}

static WCHAR *format_channel(const struct evt_publisher *pub, const struct evt_event *event, DWORD *status)
{
    struct message_files mf;
    WCHAR keyname[512], *files, *tmpl;
    DWORD id, size = sizeof(id);

    if (lstrlenW(event->channel) + ARRAY_SIZE(eventlog_keyW) + 1 > ARRAY_SIZE(keyname))
    {
        *status = ERROR_EVT_MESSAGE_ID_NOT_FOUND;
        return NULL;
    }
    lstrcpyW(keyname, eventlog_keyW);
    lstrcatW(keyname, L"\\");
    lstrcatW(keyname, event->channel);
    if (RegGetValueW(HKEY_LOCAL_MACHINE, keyname, L"DisplayNameID", RRF_RT_REG_DWORD, NULL, &id, &size) ||
        !(files = read_string_value(keyname, L"DisplayNameFile")))
    {
        *status = ERROR_EVT_MESSAGE_ID_NOT_FOUND;
        return NULL;
    }
    load_message_files(files, &mf);
    heap_free(files);
    tmpl = load_template(&mf, id, publisher_langid(pub));
    free_message_files(&mf);
    if (!tmpl)
    {
        *status = ERROR_EVT_MESSAGE_ID_NOT_FOUND;
        return NULL;
    }
    return plain_message(tmpl, publisher_channel(pub, event), pub->name, publisher_langid(pub), status);
}

static WCHAR *format_provider(const struct evt_publisher *pub, const struct evt_event *event, DWORD *status)
{
    const WCHAR *name = pub->name ? pub->name : evt_record_source_name(event->record);
    WCHAR *text = evt_strdupW(name);
    if (!text) *status = ERROR_OUTOFMEMORY;
    return text;
}

static void culture_name(const struct evt_publisher *pub, WCHAR *name, int count)
{
    LCID lcid = pub->locale ? pub->locale : LOCALE_USER_DEFAULT;
    WCHAR lang[16], country[16];

    if (GetLocaleInfoW(lcid, LOCALE_SISO639LANGNAME, lang, ARRAY_SIZE(lang)) &&
        GetLocaleInfoW(lcid, LOCALE_SISO3166CTRYNAME, country, ARRAY_SIZE(country)) &&
        lstrlenW(lang) + lstrlenW(country) + 2 <= count)
    {
        lstrcpyW(name, lang);
        lstrcatW(name, L"-");
        lstrcatW(name, country);
        return;
    }
    lstrcpynW(name, L"en-US", count);
}

static WCHAR *format_xml(const struct evt_publisher *pub, const struct evt_event *event, DWORD *status)
{
    struct msgbuf mb = { 0 };
    WCHAR *xml, *end = NULL, *p, *part, culture[32];
    SIZE_T len;
    DWORD ignored;

    if (!(xml = evt_event_xml(event)))
    {
        *status = ERROR_OUTOFMEMORY;
        return NULL;
    }
    for (p = wcsstr(xml, L"</Event>"); p; p = wcsstr(p + 1, L"</Event>")) end = p;
    if (!end)
    {
        heap_free(xml);
        *status = ERROR_EVT_INVALID_EVENT_DATA;
        return NULL;
    }
    mb_append_n(&mb, xml, end - xml);
    heap_free(xml);

    culture_name(pub, culture, ARRAY_SIZE(culture));
    mb_append(&mb, L"<RenderingInfo Culture='");
    mb_append(&mb, culture);
    mb_append(&mb, L"'><Message>");
    if ((part = format_message_id(pub, event, event->record->EventID, NULL, 0, &ignored)))
    {
        mb_append_escaped(&mb, part);
        heap_free(part);
    }
    mb_append(&mb, L"</Message><Level>");
    if ((part = format_level(event, &ignored)))
    {
        mb_append_escaped(&mb, part);
        heap_free(part);
    }
    mb_append(&mb, L"</Level>");
    if ((part = format_task(pub, event, &ignored)))
    {
        mb_append(&mb, L"<Task>");
        mb_append_escaped(&mb, part);
        mb_append(&mb, L"</Task>");
        heap_free(part);
    }
    if ((part = format_channel(pub, event, &ignored)))
    {
        mb_append(&mb, L"<Channel>");
        mb_append_escaped(&mb, part);
        mb_append(&mb, L"</Channel>");
        heap_free(part);
    }
    if ((part = format_provider(pub, event, &ignored)))
    {
        mb_append(&mb, L"<Provider>");
        mb_append_escaped(&mb, part);
        mb_append(&mb, L"</Provider>");
        heap_free(part);
    }
    if ((part = format_keywords(event, &len, &ignored)))
    {
        mb_append(&mb, L"<Keywords>");
        for (p = part; *p; p += lstrlenW(p) + 1)
        {
            mb_append(&mb, L"<Keyword>");
            mb_append_escaped(&mb, p);
            mb_append(&mb, L"</Keyword>");
        }
        mb_append(&mb, L"</Keywords>");
        heap_free(part);
    }
    mb_append(&mb, L"</RenderingInfo></Event>");
    if (!(xml = mb_finish(&mb)))
        *status = ERROR_OUTOFMEMORY;
    return xml;
}

/* Copies text plus one more terminator: Windows reports the length, its terminator and one character */
static BOOL copy_out(const WCHAR *text, SIZE_T len, DWORD size, WCHAR *buffer, DWORD *used)
{
    if (len + 1 > MAXDWORD)
    {
        SetLastError(ERROR_EVT_INVALID_EVENT_DATA);
        return FALSE;
    }
    if (used) *used = (DWORD)(len + 1);
    if (!buffer || size < len + 1)
    {
        SetLastError(ERROR_INSUFFICIENT_BUFFER);
        return FALSE;
    }
    memcpy(buffer, text, len * sizeof(WCHAR));
    buffer[len] = 0;
    return TRUE;
}

/* ---- manifest publishers ---- */

#define EVNT_VERSION(e)  ((e)[2])
#define EVNT_CHANNEL(e)  ((e)[3])
#define EVNT_LEVEL(e)    ((e)[4])
#define EVNT_OPCODE(e)   ((e)[5])
#define EVNT_TASK(e)     (*(const WORD UNALIGNED *)((e) + 6))
#define EVNT_KEYWORDS(e) (*(const ULONGLONG UNALIGNED *)((e) + 8))
#define EVNT_MESSAGE(e)  (*(const DWORD UNALIGNED *)((e) + 16))

/* A manifest message expanded with the given inserts and trimmed */
static WCHAR *manifest_text(const struct evt_publisher *pub, DWORD id, const struct evt_event *event,
                            const EVT_VARIANT *values, DWORD count, DWORD *status)
{
    struct expand_context ctx;
    WCHAR *tmpl, **args, *text;
    DWORD n;

    if (!(tmpl = evt_manifest_message(pub->manifest, id, publisher_langid(pub))))
    {
        *status = ERROR_EVT_MESSAGE_NOT_FOUND;
        return NULL;
    }
    args = collect_args(event, values, count, &n);
    expand_context_init(&ctx, NULL, NULL, publisher_langid(pub));
    ctx.parameter_files = pub->manifest->parameter_file;
    text = expand_template(tmpl, (const WCHAR **)args, n, &ctx, status);
    expand_context_free(&ctx);
    free_args(args, n);
    LocalFree(tmpl);
    if (!text)
    {
        *status = ERROR_OUTOFMEMORY;
        return NULL;
    }
    trim_line_ends(text);
    return text;
}

/* Names of the standard opcodes (winmeta), for a manifest that gives them no message */
static const WCHAR *opcode_name(BYTE opcode)
{
    switch (opcode)
    {
    case 0: return L"Info";
    case 1: return L"Start";
    case 2: return L"Stop";
    case 3: return L"DCStart";
    case 4: return L"DCStop";
    case 5: return L"Extension";
    case 6: return L"Reply";
    case 7: return L"Resume";
    case 8: return L"Suspend";
    case 9: return L"Send";
    case 240: return L"Receive";
    }
    return NULL;
}

/* The message of a level, task, opcode or channel entry, or a fallback name */
static WCHAR *manifest_table_text(const struct evt_publisher *pub, enum evt_manifest_table t, DWORD value,
                                  const WCHAR *fallback, DWORD *status)
{
    DWORD id = evt_manifest_message_id(pub->manifest, t, value);
    WCHAR *text = NULL;

    if (id != ~0u)
        text = manifest_text(pub, id, NULL, NULL, 0, status);
    if (!text && fallback)
    {
        *status = ERROR_SUCCESS;
        text = evt_strdupW(fallback);
    }
    if (!text && *status == ERROR_SUCCESS)
        *status = ERROR_EVT_MESSAGE_ID_NOT_FOUND;
    return text;
}

static WCHAR *manifest_channel_name(const struct evt_manifest *m, DWORD value)
{
    const BYTE *e;
    DWORD i;

    for (i = 0; (e = evt_manifest_entry(m, EVT_TABLE_CHAN, i)); i++)
        if (*(const DWORD UNALIGNED *)(e + 8) == value)
            return evt_manifest_name(m, *(const DWORD UNALIGNED *)(e + 4));
    return NULL;
}

/* Keyword messages of the bits the event sets, as a multi-string */
static WCHAR *manifest_keywords(const struct evt_publisher *pub, ULONGLONG keywords, SIZE_T *len, DWORD *status)
{
    struct msgbuf mb = { 0 };
    const BYTE *e;
    DWORD i, ignored;
    BOOL any = FALSE;

    for (i = 0; (e = evt_manifest_entry(pub->manifest, EVT_TABLE_KEYW, i)); i++)
    {
        ULONGLONG mask = *(const ULONGLONG UNALIGNED *)e;
        WCHAR *text;

        if (!mask || (keywords & mask) != mask)
            continue;
        if (!(text = manifest_text(pub, *(const DWORD UNALIGNED *)(e + 8), NULL, NULL, 0, &ignored)))
            continue;
        mb_append(&mb, text);
        mb_append_n(&mb, L"", 1);
        heap_free(text);
        any = TRUE;
    }
    if (!any)
    {
        heap_free(mb.buf);
        *status = ERROR_EVT_MESSAGE_ID_NOT_FOUND;
        return NULL;
    }
    /* copy_out adds the terminator that ends the multi-string */
    *len = mb.len;
    return mb_finish(&mb);
}

static WCHAR *format_manifest(const struct evt_publisher *pub, const struct evt_event *event, DWORD flags, DWORD id,
                              const EVT_VARIANT *values, DWORD count, SIZE_T *len, DWORD *status)
{
    const struct evt_manifest *m = pub->manifest;
    const BYTE *def = event ? evt_manifest_event(m, event->record->EventID & 0xffff) : NULL;
    WCHAR *text;

    switch (flags)
    {
    case EvtFormatMessageEvent:
        if (!def || EVNT_MESSAGE(def) == ~0u)
        {
            *status = ERROR_EVT_MESSAGE_NOT_FOUND;
            return NULL;
        }
        return manifest_text(pub, EVNT_MESSAGE(def), event, values, count, status);
    case EvtFormatMessageLevel:
    {
        BYTE level = def ? EVNT_LEVEL(def) : evt_record_level(event->record);
        return manifest_table_text(pub, EVT_TABLE_LEVL, level, level_name(level), status);
    }
    case EvtFormatMessageTask:
        return manifest_table_text(pub, EVT_TABLE_TASK, def ? EVNT_TASK(def) : event->record->EventCategory, NULL,
                                   status);
    case EvtFormatMessageOpcode:
        if (!def)
        {
            *status = ERROR_EVT_MESSAGE_ID_NOT_FOUND;
            return NULL;
        }
        /* an opcode entry is (opcode << 16 | task), or (opcode << 16) when it is not tied to a task */
        if (evt_manifest_message_id(m, EVT_TABLE_OPCO, EVNT_OPCODE(def) << 16 | EVNT_TASK(def)) != ~0u)
            return manifest_table_text(pub, EVT_TABLE_OPCO, EVNT_OPCODE(def) << 16 | EVNT_TASK(def), NULL, status);
        return manifest_table_text(pub, EVT_TABLE_OPCO, EVNT_OPCODE(def) << 16, opcode_name(EVNT_OPCODE(def)), status);
    case EvtFormatMessageKeyword:
        if (!def)
        {
            *status = ERROR_EVT_MESSAGE_ID_NOT_FOUND;
            return NULL;
        }
        return manifest_keywords(pub, EVNT_KEYWORDS(def), len, status);
    case EvtFormatMessageChannel:
        if (!def)
            return format_channel(pub, event, status);
        if ((text = manifest_table_text(pub, EVT_TABLE_CHAN, EVNT_CHANNEL(def), NULL, status)))
            return text;
        if ((text = manifest_channel_name(m, EVNT_CHANNEL(def))))
            *status = ERROR_SUCCESS;
        return text;
    case EvtFormatMessageProvider:
        if (m->message_id != ~0u && (text = manifest_text(pub, m->message_id, NULL, NULL, 0, status)))
            return text;
        *status = ERROR_SUCCESS;
        return evt_strdupW(m->name);
    case EvtFormatMessageId:
        return manifest_text(pub, id, event, values, count, status);
    case EvtFormatMessageXml:
        return format_xml(pub, event, status);
    }
    *status = ERROR_INVALID_PARAMETER;
    return NULL;
}

/* ---- EVT_VARIANT output ---- */

static BOOL put_variant(EVT_VARIANT *v, DWORD size, DWORD *used, DWORD type, DWORD extra)
{
    *used = sizeof(EVT_VARIANT) + extra;
    if (!v || size < *used)
    {
        SetLastError(ERROR_INSUFFICIENT_BUFFER);
        return FALSE;
    }
    memset(v, 0, sizeof(*v));
    v->Type = type;
    v->Count = 1;
    return TRUE;
}

static BOOL put_variant_uint32(EVT_VARIANT *v, DWORD size, DWORD *used, DWORD value)
{
    if (!put_variant(v, size, used, EvtVarTypeUInt32, 0)) return FALSE;
    v->UInt32Val = value;
    return TRUE;
}

static BOOL put_variant_hex64(EVT_VARIANT *v, DWORD size, DWORD *used, ULONGLONG value)
{
    if (!put_variant(v, size, used, EvtVarTypeHexInt64, 0)) return FALSE;
    v->UInt64Val = value;
    return TRUE;
}

static BOOL put_variant_guid(EVT_VARIANT *v, DWORD size, DWORD *used, const GUID *guid)
{
    if (!put_variant(v, size, used, EvtVarTypeGuid, sizeof(GUID))) return FALSE;
    v->GuidVal = (GUID *)(v + 1);
    *v->GuidVal = *guid;
    return TRUE;
}

/* A string property; a NULL string is EvtVarTypeNull, as Windows reports a value that is not set */
static BOOL put_variant_text(EVT_VARIANT *v, DWORD size, DWORD *used, const WCHAR *str)
{
    DWORD extra = str ? (lstrlenW(str) + 1) * sizeof(WCHAR) : 0;

    if (!put_variant(v, size, used, str ? EvtVarTypeString : EvtVarTypeNull, extra)) return FALSE;
    if (str)
    {
        v->StringVal = (WCHAR *)(v + 1);
        memcpy(v + 1, str, extra);
    }
    else v->Count = 0;
    return TRUE;
}

static BOOL put_variant_object_array(EVT_VARIANT *v, DWORD size, DWORD *used, const struct evt_publisher *pub,
                                     enum evt_manifest_table t)
{
    struct evt_object_array *array;

    *used = sizeof(EVT_VARIANT);
    if (!v || size < *used)
    {
        SetLastError(ERROR_INSUFFICIENT_BUFFER);
        return FALSE;
    }
    if (!(array = evt_alloc_object(EVT_TYPE_OBJECT_ARRAY, sizeof(*array))))
        return FALSE;
    InterlockedIncrement(&pub->manifest->refs);
    array->manifest = pub->manifest;
    array->table = t;
    array->lang = publisher_langid(pub);
    memset(v, 0, sizeof(*v));
    v->Type = EvtVarTypeEvtHandle;
    v->Count = 1;
    v->EvtHandleVal = array;
    return TRUE;
}

static BOOL manifest_publisher_property(const struct evt_publisher *pub, EVT_PUBLISHER_METADATA_PROPERTY_ID id,
                                        DWORD size, EVT_VARIANT *buffer, DWORD *used)
{
    const struct evt_manifest *m = pub->manifest;

    switch (id)
    {
    case EvtPublisherMetadataPublisherGuid:
        return put_variant_guid(buffer, size, used, &m->guid);
    case EvtPublisherMetadataResourceFilePath:
        return put_variant_text(buffer, size, used, m->resource_file);
    case EvtPublisherMetadataParameterFilePath:
        return put_variant_text(buffer, size, used, m->parameter_file);
    case EvtPublisherMetadataMessageFilePath:
        return put_variant_text(buffer, size, used, m->message_file);
    case EvtPublisherMetadataHelpLink:
        return put_variant_text(buffer, size, used, NULL);
    case EvtPublisherMetadataPublisherMessageID:
        return put_variant_uint32(buffer, size, used, m->message_id);
    case EvtPublisherMetadataChannelReferences:
        return put_variant_object_array(buffer, size, used, pub, EVT_TABLE_CHAN);
    case EvtPublisherMetadataLevels:
        return put_variant_object_array(buffer, size, used, pub, EVT_TABLE_LEVL);
    case EvtPublisherMetadataTasks:
        return put_variant_object_array(buffer, size, used, pub, EVT_TABLE_TASK);
    case EvtPublisherMetadataOpcodes:
        return put_variant_object_array(buffer, size, used, pub, EVT_TABLE_OPCO);
    case EvtPublisherMetadataKeywords:
        return put_variant_object_array(buffer, size, used, pub, EVT_TABLE_KEYW);
    default:
        /* the per-entry ids belong to EvtGetObjectArrayProperty */
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
}

EVT_HANDLE WINAPI EvtOpenPublisherMetadata(EVT_HANDLE session, const WCHAR *identity, const WCHAR *logfile,
                                           LCID locale, DWORD flags)
{
    struct evt_publisher *pub;

    TRACE("(%p %s %s %#lx %#lx)\n", session, debugstr_w(identity), debugstr_w(logfile), locale, flags);

    if (flags)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return NULL;
    }
    if (session)
    {
        const struct evt_session *s = evt_get_object(session, EVT_TYPE_SESSION);
        if (!s)
            return NULL;
        if (s->server)
        {
            FIXME("remote publisher metadata is not supported\n");
            SetLastError(ERROR_NOT_SUPPORTED);
            return NULL;
        }
    }
    if (logfile)
        FIXME("metadata of an archived log (%s) is not read; the local sources are used\n", debugstr_w(logfile));
    if (!(pub = evt_alloc_object(EVT_TYPE_PUBLISHER, sizeof(*pub))))
        return NULL;
    pub->locale = locale;
    /* a manifest publisher (WINEVT\Publishers) first, then a classic event log source */
    if (identity && *identity && (pub->manifest = evt_open_manifest(identity)))
    {
        if (!(pub->name = evt_strdupW(pub->manifest->name)))
        {
            evt_release_manifest(pub->manifest);
            heap_free(pub);
            SetLastError(ERROR_OUTOFMEMORY);
            return NULL;
        }
        return pub;
    }
    /* a registered manifest publisher whose resource is unreadable is not looked up as a classic source */
    if (identity && *identity && GetLastError() == ERROR_EVT_PUBLISHER_METADATA_NOT_FOUND)
    {
        heap_free(pub);
        return NULL;
    }
    if (identity && *identity)
    {
        pub->name = evt_strdupW(identity);
        pub->channel = pub->name ? find_source_channel(identity) : NULL;
        if (!pub->channel)
        {
            DWORD err = pub->name ? ERROR_FILE_NOT_FOUND : ERROR_OUTOFMEMORY;
            heap_free(pub->name);
            heap_free(pub);
            SetLastError(err);
            return NULL;
        }
    }
    return pub;
}

void evt_free_publisher(struct evt_publisher *pub)
{
    evt_release_manifest(pub->manifest);
    heap_free(pub->name);
    heap_free(pub->channel);
}

static BOOL put_variant_string(EVT_VARIANT *v, DWORD size, DWORD *used, const WCHAR *str)
{
    DWORD need = sizeof(EVT_VARIANT) + (str ? (lstrlenW(str) + 1) * sizeof(WCHAR) : 0);

    *used = need;
    if (size < need || !v)
    {
        SetLastError(ERROR_INSUFFICIENT_BUFFER);
        return FALSE;
    }
    memset(v, 0, sizeof(*v));
    if (!str)
    {
        v->Type = EvtVarTypeNull;
        return TRUE;
    }
    v->Type = EvtVarTypeString;
    v->StringVal = (WCHAR *)(v + 1);
    lstrcpyW((WCHAR *)(v + 1), str);
    return TRUE;
}

BOOL WINAPI EvtGetPublisherMetadataProperty(EVT_HANDLE handle, EVT_PUBLISHER_METADATA_PROPERTY_ID id, DWORD flags,
                                            DWORD size, EVT_VARIANT *buffer, DWORD *used)
{
    struct evt_publisher *pub;
    const WCHAR *value = NULL;
    WCHAR *text;
    BOOL ret;

    TRACE("(%p %u %#lx %lu %p %p)\n", handle, id, flags, size, buffer, used);

    if (!used || flags)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    if (!(pub = evt_get_object(handle, EVT_TYPE_PUBLISHER)))
        return FALSE;
    if (pub->manifest)
        return manifest_publisher_property(pub, id, size, buffer, used);

    switch (id)
    {
    case EvtPublisherMetadataPublisherGuid:
    case EvtPublisherMetadataResourceFilePath:
    case EvtPublisherMetadataHelpLink:
        return put_variant_string(buffer, size, used, NULL);
    case EvtPublisherMetadataMessageFilePath:
        value = L"EventMessageFile";
        break;
    case EvtPublisherMetadataParameterFilePath:
        value = L"ParameterMessageFile";
        break;
    default:
        FIXME("property %u is not supported\n", id);
        SetLastError(ERROR_NOT_SUPPORTED);
        return FALSE;
    }
    text = pub->name ? read_source_value(pub->channel, pub->name, value) : NULL;
    ret = put_variant_string(buffer, size, used, text);
    heap_free(text);
    return ret;
}

BOOL WINAPI EvtFormatMessage(EVT_HANDLE publisher, EVT_HANDLE event_handle, DWORD id, DWORD count,
                             EVT_VARIANT *values, DWORD flags, DWORD size, WCHAR *buffer, DWORD *used)
{
    struct evt_publisher *pub = NULL;
    struct evt_event *event = NULL;
    WCHAR *text = NULL;
    SIZE_T len = 0;
    DWORD status = ERROR_SUCCESS;
    BOOL ret;

    TRACE("(%p %p %lu %lu %p %#lx %lu %p %p)\n", publisher, event_handle, id, count, values, flags, size, buffer, used);

    if (flags < EvtFormatMessageEvent || flags > EvtFormatMessageXml || (flags != EvtFormatMessageId && !event_handle) ||
        (count && !values))
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    if (publisher && !(pub = evt_get_object(publisher, EVT_TYPE_PUBLISHER)))
        return FALSE;
    if (event_handle && !(event = evt_get_object(event_handle, EVT_TYPE_EVENT)))
        return FALSE;
    if (!pub)
    {
        SetLastError(ERROR_EVT_MESSAGE_NOT_FOUND);
        return FALSE;
    }

    if (pub->manifest)
        text = format_manifest(pub, event, flags, id, values, count, &len, &status);
    else switch (flags)
    {
    case EvtFormatMessageEvent:
        text = format_message_id(pub, event, event->record->EventID, values, count, &status);
        break;
    case EvtFormatMessageLevel:
        text = format_level(event, &status);
        break;
    case EvtFormatMessageTask:
        text = format_task(pub, event, &status);
        break;
    case EvtFormatMessageOpcode:
        /* Classic records carry no opcode */
        status = ERROR_EVT_MESSAGE_ID_NOT_FOUND;
        break;
    case EvtFormatMessageKeyword:
        text = format_keywords(event, &len, &status);
        break;
    case EvtFormatMessageChannel:
        text = format_channel(pub, event, &status);
        break;
    case EvtFormatMessageProvider:
        text = format_provider(pub, event, &status);
        break;
    case EvtFormatMessageId:
        text = format_message_id(pub, event, id, values, count, &status);
        break;
    case EvtFormatMessageXml:
        text = format_xml(pub, event, &status);
        break;
    }
    if (!text)
    {
        SetLastError(status ? status : ERROR_OUTOFMEMORY);
        return FALSE;
    }
    if (flags != EvtFormatMessageKeyword)
        len = lstrlenW(text) + 1;
    ret = copy_out(text, len, size, buffer, used);
    heap_free(text);
    if (ret && status)
    {
        /* The buffer holds the message with the unresolved insert left in place */
        SetLastError(status);
        return FALSE;
    }
    return ret;
}

/* ---- event metadata and object arrays (manifest publishers) ---- */

EVT_HANDLE WINAPI EvtOpenEventMetadataEnum(EVT_HANDLE publisher, DWORD flags)
{
    struct evt_event_metadata_enum *e;
    struct evt_publisher *pub;

    TRACE("(%p %#lx)\n", publisher, flags);

    if (flags)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return NULL;
    }
    if (!(pub = evt_get_object(publisher, EVT_TYPE_PUBLISHER)))
        return NULL;
    if (!pub->manifest)
    {
        /* a classic source has no event definitions */
        SetLastError(ERROR_EVT_PUBLISHER_METADATA_NOT_FOUND);
        return NULL;
    }
    if (!(e = evt_alloc_object(EVT_TYPE_EVENT_METADATA_ENUM, sizeof(*e))))
        return NULL;
    InterlockedIncrement(&pub->manifest->refs);
    e->manifest = pub->manifest;
    return e;
}

EVT_HANDLE WINAPI EvtNextEventMetadata(EVT_HANDLE handle, DWORD flags)
{
    struct evt_event_metadata_enum *e;
    struct evt_event_metadata *md;
    const BYTE *entry;

    TRACE("(%p %#lx)\n", handle, flags);

    if (flags)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return NULL;
    }
    if (!(e = evt_get_object(handle, EVT_TYPE_EVENT_METADATA_ENUM)))
        return NULL;
    if (!(entry = evt_manifest_entry(e->manifest, EVT_TABLE_EVNT, e->index)))
    {
        SetLastError(ERROR_NO_MORE_ITEMS);
        return NULL;
    }
    if (!(md = evt_alloc_object(EVT_TYPE_EVENT_METADATA, sizeof(*md))))
        return NULL;
    e->index++;
    InterlockedIncrement(&e->manifest->refs);
    md->manifest = e->manifest;
    md->entry = entry;
    return md;
}

BOOL WINAPI EvtGetEventMetadataProperty(EVT_HANDLE handle, EVT_EVENT_METADATA_PROPERTY_ID id, DWORD flags,
                                        DWORD size, EVT_VARIANT *buffer, DWORD *used)
{
    struct evt_event_metadata *md;
    const BYTE *e;

    TRACE("(%p %u %#lx %lu %p %p)\n", handle, id, flags, size, buffer, used);

    if (!used || flags)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    if (!(md = evt_get_object(handle, EVT_TYPE_EVENT_METADATA)))
        return FALSE;
    e = md->entry;
    switch (id)
    {
    case EventMetadataEventID:
        return put_variant_uint32(buffer, size, used, *(const WORD UNALIGNED *)e);
    case EventMetadataEventVersion:
        return put_variant_uint32(buffer, size, used, EVNT_VERSION(e));
    case EventMetadataEventChannel:
        return put_variant_uint32(buffer, size, used, EVNT_CHANNEL(e));
    case EventMetadataEventLevel:
        return put_variant_uint32(buffer, size, used, EVNT_LEVEL(e));
    case EventMetadataEventOpcode:
        return put_variant_uint32(buffer, size, used, EVNT_OPCODE(e));
    case EventMetadataEventTask:
        return put_variant_uint32(buffer, size, used, EVNT_TASK(e));
    case EventMetadataEventKeyword:
        return put_variant_hex64(buffer, size, used, EVNT_KEYWORDS(e));
    case EventMetadataEventMessageID:
        return put_variant_uint32(buffer, size, used, EVNT_MESSAGE(e));
    case EventMetadataEventTemplate:
        /* FIXME: the template XML is not built from the TTBL table yet */
        return put_variant_text(buffer, size, used, L"");
    default:
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
}

BOOL WINAPI EvtGetObjectArraySize(EVT_OBJECT_ARRAY_PROPERTY_HANDLE handle, DWORD *size)
{
    struct evt_object_array *array;

    TRACE("(%p %p)\n", handle, size);

    if (!size)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    if (!(array = evt_get_object(handle, EVT_TYPE_OBJECT_ARRAY)))
        return FALSE;
    *size = array->manifest->count[array->table];
    return TRUE;
}

/* The entry's name text: its message when it has one, else the name stored in the manifest */
static BOOL put_entry_name(const struct evt_object_array *array, DWORD message, DWORD name_offset,
                           EVT_VARIANT *buffer, DWORD size, DWORD *used)
{
    WCHAR *tmpl = evt_manifest_message(array->manifest, message, array->lang), *name;
    BOOL ret;

    if (tmpl)
    {
        trim_line_ends(tmpl);
        ret = put_variant_text(buffer, size, used, tmpl);
        LocalFree(tmpl);
        return ret;
    }
    name = evt_manifest_name(array->manifest, name_offset);
    ret = put_variant_text(buffer, size, used, name);
    heap_free(name);
    return ret;
}

BOOL WINAPI EvtGetObjectArrayProperty(EVT_OBJECT_ARRAY_PROPERTY_HANDLE handle, DWORD id, DWORD index, DWORD flags,
                                      DWORD size, EVT_VARIANT *buffer, DWORD *used)
{
    struct evt_object_array *array;
    const BYTE *e;

    TRACE("(%p %lu %lu %#lx %lu %p %p)\n", handle, id, index, flags, size, buffer, used);

    if (!used || flags)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    if (!(array = evt_get_object(handle, EVT_TYPE_OBJECT_ARRAY)))
        return FALSE;
    if (!(e = evt_manifest_entry(array->manifest, array->table, index)))
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

#define U32(o) (*(const DWORD UNALIGNED *)(e + (o)))
    switch (array->table)
    {
    case EVT_TABLE_CHAN:
        switch (id)
        {
        case EvtPublisherMetadataChannelReferencePath:
        {
            WCHAR *name = evt_manifest_name(array->manifest, U32(4));
            BOOL ret = put_variant_text(buffer, size, used, name);
            heap_free(name);
            return ret;
        }
        case EvtPublisherMetadataChannelReferenceIndex: return put_variant_uint32(buffer, size, used, index);
        case EvtPublisherMetadataChannelReferenceID: return put_variant_uint32(buffer, size, used, U32(8));
        case EvtPublisherMetadataChannelReferenceFlags: return put_variant_uint32(buffer, size, used, U32(0));
        case EvtPublisherMetadataChannelReferenceMessageID: return put_variant_uint32(buffer, size, used, U32(12));
        }
        break;
    case EVT_TABLE_LEVL:
        switch (id)
        {
        case EvtPublisherMetadataLevelName: return put_entry_name(array, U32(4), U32(8), buffer, size, used);
        case EvtPublisherMetadataLevelValue: return put_variant_uint32(buffer, size, used, U32(0));
        case EvtPublisherMetadataLevelMessageID: return put_variant_uint32(buffer, size, used, U32(4));
        }
        break;
    case EVT_TABLE_TASK:
        switch (id)
        {
        case EvtPublisherMetadataTaskName: return put_entry_name(array, U32(4), U32(24), buffer, size, used);
        case EvtPublisherMetadataTaskEventGuid: return put_variant_guid(buffer, size, used, (const GUID *)(e + 8));
        case EvtPublisherMetadataTaskValue: return put_variant_uint32(buffer, size, used, U32(0));
        case EvtPublisherMetadataTaskMessageID: return put_variant_uint32(buffer, size, used, U32(4));
        }
        break;
    case EVT_TABLE_OPCO:
        switch (id)
        {
        case EvtPublisherMetadataOpcodeName: return put_entry_name(array, U32(4), U32(8), buffer, size, used);
        case EvtPublisherMetadataOpcodeValue: return put_variant_uint32(buffer, size, used, U32(0));
        case EvtPublisherMetadataOpcodeMessageID: return put_variant_uint32(buffer, size, used, U32(4));
        }
        break;
    case EVT_TABLE_KEYW:
        switch (id)
        {
        case EvtPublisherMetadataKeywordName: return put_entry_name(array, U32(8), U32(12), buffer, size, used);
        case EvtPublisherMetadataKeywordValue:
            return put_variant_hex64(buffer, size, used, *(const ULONGLONG UNALIGNED *)e);
        case EvtPublisherMetadataKeywordMessageID: return put_variant_uint32(buffer, size, used, U32(8));
        }
        break;
    default:
        break;
    }
#undef U32
    SetLastError(ERROR_INVALID_PARAMETER);
    return FALSE;
}
