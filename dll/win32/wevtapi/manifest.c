/*
 * PROJECT:     Orosi Event Log API
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Manifest publishers: WINEVT\Publishers registration and the WEVT_TEMPLATE resource
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 *
 * A manifest publisher is registered under WINEVT\Publishers\{GUID} (default value = name,
 * ResourceFileName, MessageFileName, ParameterFileName). Its resource file holds the compiled
 * manifest as resource WEVT_TEMPLATE #1: a "CRIM" header, one "WEVT" block per provider and the
 * CHAN, LEVL, OPCO, TASK, KEYW and EVNT tables. All offsets are from the start of CRIM and are
 * checked against the resource size before use.
 */

#include <stdio.h>
#include "wevtapi_private.h"

WINE_DEFAULT_DEBUG_CHANNEL(wevtapi);

static const WCHAR publishers_keyW[] = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\WINEVT\\Publishers";

/* Table header size and entry size, in the order of enum evt_manifest_table */
static const struct
{
    char sig[4];
    DWORD header;
    DWORD entry;
} tables[EVT_MANIFEST_TABLES] =
{
    { {'C','H','A','N'}, 12, 16 },
    { {'L','E','V','L'}, 12, 12 },
    { {'O','P','C','O'}, 12, 12 },
    { {'T','A','S','K'}, 12, 28 },
    { {'K','E','Y','W'}, 12, 16 },
    { {'E','V','N','T'}, 16, 48 },
};

static BOOL in_range(const struct evt_manifest *m, DWORD offset, DWORD len)
{
    return offset <= m->size && len <= m->size - offset;
}

static DWORD read32(const struct evt_manifest *m, DWORD offset)
{
    return *(const DWORD UNALIGNED *)(m->crim + offset);
}

static WCHAR *expand_path(const WCHAR *path)
{
    DWORD len;
    WCHAR *out;

    if (!path || !(len = ExpandEnvironmentStringsW(path, NULL, 0)) || !(out = heap_alloc(len * sizeof(WCHAR))))
        return NULL;
    ExpandEnvironmentStringsW(path, out, len);
    return out;
}

static WCHAR *query_string(HKEY key, const WCHAR *name, BOOL expand)
{
    DWORD type, size = 0;
    WCHAR *value, *expanded;

    if (RegQueryValueExW(key, name, NULL, &type, NULL, &size) || (type != REG_SZ && type != REG_EXPAND_SZ) ||
        !(value = heap_alloc(size + sizeof(WCHAR))))
        return NULL;
    if (RegQueryValueExW(key, name, NULL, NULL, (BYTE *)value, &size))
    {
        heap_free(value);
        return NULL;
    }
    value[size / sizeof(WCHAR)] = 0;
    if (!expand || type != REG_EXPAND_SZ)
        return value;
    expanded = expand_path(value);
    heap_free(value);
    return expanded;
}

/* Finds the provider's WEVT block and its tables; FALSE if the resource is malformed */
static BOOL parse_crim(struct evt_manifest *m)
{
    DWORD count, i, wevt = 0, elements, offset, size;

    if (m->size < 16 || memcmp(m->crim, "CRIM", 4) || read32(m, 4) > m->size)
        return FALSE;
    count = read32(m, 12);
    /* counts come from the file: compare by division so that count * size cannot wrap */
    if (!count || count > (m->size - 16) / 20)
        return FALSE;
    for (i = 0; i < count && !wevt; i++)
        if (!memcmp(m->crim + 16 + i * 20, &m->guid, sizeof(GUID)))
            wevt = read32(m, 16 + i * 20 + 16);
    if (!wevt)
        wevt = read32(m, 32);   /* a resource file that describes one provider under another GUID */
    if (!in_range(m, wevt, 20) || memcmp(m->crim + wevt, "WEVT", 4))
        return FALSE;
    m->message_id = read32(m, wevt + 8);
    elements = read32(m, wevt + 12);
    if (elements > (m->size - wevt - 20) / 8)
        return FALSE;

    for (i = 0; i < elements; i++)
    {
        DWORD t;

        offset = read32(m, wevt + 20 + i * 8);
        if (!in_range(m, offset, 12))
            return FALSE;
        for (t = 0; t < EVT_MANIFEST_TABLES; t++)
        {
            if (memcmp(m->crim + offset, tables[t].sig, 4))
                continue;
            size = read32(m, offset + 4);
            count = read32(m, offset + 8);
            /* an empty level or opcode table may give its size as 0 */
            if (!count)
                break;
            if (!in_range(m, offset, size) || size < tables[t].header ||
                count > (size - tables[t].header) / tables[t].entry)
                return FALSE;
            m->table[t] = offset;
            m->count[t] = count;
            break;
        }
    }
    return TRUE;
}

static BOOL load_template(struct evt_manifest *m)
{
    HRSRC res;
    HGLOBAL data;

    if (!m->resource_file || !(m->resource_module = LoadLibraryExW(m->resource_file, NULL, LOAD_LIBRARY_AS_DATAFILE)))
        return FALSE;
    if (!(res = FindResourceW(m->resource_module, MAKEINTRESOURCEW(1), L"WEVT_TEMPLATE")) ||
        !(data = LoadResource(m->resource_module, res)) || !(m->crim = LockResource(data)))
        return FALSE;
    m->size = SizeofResource(m->resource_module, res);
    return parse_crim(m);
}

static BOOL parse_guid(const WCHAR *s, GUID *guid)
{
    unsigned int d1, d2, d3, b[8], i;

    if (lstrlenW(s) != 38 ||
        swscanf(s, L"{%8x-%4x-%4x-%2x%2x-%2x%2x%2x%2x%2x%2x}", &d1, &d2, &d3,
                &b[0], &b[1], &b[2], &b[3], &b[4], &b[5], &b[6], &b[7]) != 11)
        return FALSE;
    guid->Data1 = d1;
    guid->Data2 = (WORD)d2;
    guid->Data3 = (WORD)d3;
    for (i = 0; i < 8; i++) guid->Data4[i] = (BYTE)b[i];
    return TRUE;
}

static BOOL identity_matches(HKEY key, const WCHAR *subkey, const WCHAR *identity)
{
    WCHAR *name;
    BOOL ret;

    if (!lstrcmpiW(subkey, identity))
        return TRUE;
    if (!(name = query_string(key, NULL, FALSE)))
        return FALSE;
    ret = !lstrcmpiW(name, identity);
    heap_free(name);
    return ret;
}

void evt_free_manifest(struct evt_manifest *m)
{
    if (!m) return;
    if (m->resource_module) FreeLibrary(m->resource_module);
    if (m->message_module) FreeLibrary(m->message_module);
    heap_free(m->name);
    heap_free(m->resource_file);
    heap_free(m->message_file);
    heap_free(m->parameter_file);
    heap_free(m);
}

void evt_release_manifest(struct evt_manifest *m)
{
    if (m && !InterlockedDecrement(&m->refs))
        evt_free_manifest(m);
}

/* The registered manifest publisher with this name or "{GUID}", with one reference; NULL with the last error set */
struct evt_manifest *evt_open_manifest(const WCHAR *identity)
{
    struct evt_manifest *m = NULL;
    WCHAR subkey[64];
    HKEY root, key;
    DWORD i, len;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, publishers_keyW, 0, KEY_READ, &root))
    {
        SetLastError(ERROR_FILE_NOT_FOUND);
        return NULL;
    }
    for (i = 0; !m; i++)
    {
        len = ARRAY_SIZE(subkey);
        if (RegEnumKeyExW(root, i, subkey, &len, NULL, NULL, NULL, NULL))
            break;
        if (RegOpenKeyExW(root, subkey, 0, KEY_READ, &key))
            continue;
        if (identity_matches(key, subkey, identity) && (m = heap_alloc_zero(sizeof(*m))))
        {
            m->refs = 1;
            if (!parse_guid(subkey, &m->guid))
                memset(&m->guid, 0, sizeof(m->guid));
            lstrcpynW(m->guid_str, subkey, ARRAY_SIZE(m->guid_str));
            m->name = query_string(key, NULL, FALSE);
            m->resource_file = query_string(key, L"ResourceFileName", TRUE);
            m->message_file = query_string(key, L"MessageFileName", TRUE);
            m->parameter_file = query_string(key, L"ParameterFileName", TRUE);
        }
        RegCloseKey(key);
    }
    RegCloseKey(root);

    if (!m)
    {
        SetLastError(ERROR_FILE_NOT_FOUND);
        return NULL;
    }
    if (!m->name)
        m->name = evt_strdupW(m->guid_str);
    if (m->message_file)
        m->message_module = LoadLibraryExW(m->message_file, NULL, LOAD_LIBRARY_AS_DATAFILE);
    if (!load_template(m))
    {
        WARN("publisher %s: no usable WEVT_TEMPLATE in %s\n", debugstr_w(m->name), debugstr_w(m->resource_file));
        evt_free_manifest(m);
        SetLastError(ERROR_EVT_PUBLISHER_METADATA_NOT_FOUND);
        return NULL;
    }
    return m;
}

const BYTE *evt_manifest_entry(const struct evt_manifest *m, enum evt_manifest_table t, DWORD index)
{
    if (!m->table[t] || index >= m->count[t])
        return NULL;
    return m->crim + m->table[t] + tables[t].header + index * tables[t].entry;
}

/* A name stored at an offset: a DWORD byte size that counts itself, then UTF-16 text */
WCHAR *evt_manifest_name(const struct evt_manifest *m, DWORD offset)
{
    DWORD size, chars;
    WCHAR *name;

    if (!offset || !in_range(m, offset, 4))
        return NULL;
    size = read32(m, offset);
    if (size < 4 || !in_range(m, offset, size))
        return NULL;
    chars = (size - 4) / sizeof(WCHAR);
    if (!(name = heap_alloc((chars + 1) * sizeof(WCHAR))))
        return NULL;
    memcpy(name, m->crim + offset + 4, chars * sizeof(WCHAR));
    name[chars] = 0;
    return name;
}

/* The definition of an event id; the highest version when the manifest has several */
const BYTE *evt_manifest_event(const struct evt_manifest *m, DWORD id)
{
    const BYTE *e, *best = NULL;
    DWORD i;

    for (i = 0; (e = evt_manifest_entry(m, EVT_TABLE_EVNT, i)); i++)
        if (*(const WORD UNALIGNED *)e == (WORD)id && (!best || e[2] > best[2]))
            best = e;
    return best;
}

/* The message id of the level, task, opcode or channel entry whose value is given; ~0u if none */
DWORD evt_manifest_message_id(const struct evt_manifest *m, enum evt_manifest_table t, DWORD value)
{
    const BYTE *e;
    DWORD i;

    for (i = 0; (e = evt_manifest_entry(m, t, i)); i++)
    {
        switch (t)
        {
        case EVT_TABLE_LEVL:
        case EVT_TABLE_OPCO:
        case EVT_TABLE_TASK:
            if (*(const DWORD UNALIGNED *)e == value) return *(const DWORD UNALIGNED *)(e + 4);
            break;
        case EVT_TABLE_CHAN:
            if (*(const DWORD UNALIGNED *)(e + 8) == value) return *(const DWORD UNALIGNED *)(e + 12);
            break;
        default:
            break;
        }
    }
    return ~0u;
}

/* The message from the publisher's message file, without inserts expanded; LocalFree'd by the caller */
WCHAR *evt_manifest_message(const struct evt_manifest *m, DWORD id, LANGID lang)
{
    WCHAR *text = NULL;

    if (id == ~0u || !m->message_module)
        return NULL;
    if (!FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_HMODULE | FORMAT_MESSAGE_IGNORE_INSERTS,
                        m->message_module, id, lang, (WCHAR *)&text, 0, NULL) && lang)
    {
        text = NULL;
        FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_HMODULE | FORMAT_MESSAGE_IGNORE_INSERTS,
                       m->message_module, id, 0, (WCHAR *)&text, 0, NULL);
    }
    return text;
}

/* EvtOpenPublisherEnum: the registered publishers, by name */
EVT_HANDLE WINAPI EvtOpenPublisherEnum(EVT_HANDLE session, DWORD flags)
{
    struct evt_publisher_enum *e;
    WCHAR subkey[64];
    HKEY root, key;
    DWORD i, len;

    TRACE("(%p %#lx)\n", session, flags);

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
            FIXME("remote publisher enumeration is not supported\n");
            SetLastError(ERROR_NOT_SUPPORTED);
            return NULL;
        }
    }
    if (!(e = evt_alloc_object(EVT_TYPE_PUBLISHER_ENUM, sizeof(*e))))
        return NULL;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, publishers_keyW, 0, KEY_READ, &root))
        return e;
    for (i = 0; ; i++)
    {
        WCHAR *name, **grown;

        len = ARRAY_SIZE(subkey);
        if (RegEnumKeyExW(root, i, subkey, &len, NULL, NULL, NULL, NULL))
            break;
        if (RegOpenKeyExW(root, subkey, 0, KEY_READ, &key))
            continue;
        name = query_string(key, NULL, FALSE);
        RegCloseKey(key);
        if (!name && !(name = evt_strdupW(subkey)))
            continue;
        if (!(grown = heap_realloc(e->names, (e->count + 1) * sizeof(*grown))))
        {
            heap_free(name);
            break;
        }
        e->names = grown;
        e->names[e->count++] = name;
    }
    RegCloseKey(root);
    return e;
}

void evt_free_publisher_enum(struct evt_publisher_enum *e)
{
    DWORD i;
    for (i = 0; i < e->count; i++) heap_free(e->names[i]);
    heap_free(e->names);
}

BOOL WINAPI EvtNextPublisherId(EVT_HANDLE handle, DWORD size, WCHAR *buffer, DWORD *used)
{
    struct evt_publisher_enum *e;
    DWORD need;

    TRACE("(%p %lu %p %p)\n", handle, size, buffer, used);

    if (!used || (size && !buffer))
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    if (!(e = evt_get_object(handle, EVT_TYPE_PUBLISHER_ENUM)))
        return FALSE;
    if (e->index >= e->count)
    {
        SetLastError(ERROR_NO_MORE_ITEMS);
        return FALSE;
    }
    need = lstrlenW(e->names[e->index]) + 1;
    *used = need;
    if (size < need)
    {
        SetLastError(ERROR_INSUFFICIENT_BUFFER);
        return FALSE;
    }
    memcpy(buffer, e->names[e->index++], need * sizeof(WCHAR));
    return TRUE;
}
