/*
 * PROJECT:     LiberNT Update - libservicing
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Package manifest: parse and validate (schema v1, S1-CORE.md)
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 *
 * manifest.json:
 *   { "schemaVersion":1, "packageId":"...", "releaseVersion":"...", "type":"system-component",
 *     "targetFamily":"Orosi", "architecture":"amd64", "certificateSha256":"<64 hex>",
 *     "payloads":[ {"path":"a.dll","target":"Windows\\System32\\a.dll","sha256":"<64 hex>"},
 *                  {"action":"delete","target":"Windows\\System32\\old.dll"} ] }
 *   A replace item may carry "trust": {"component":"...", "roles":["autoElevate"|"uiAccess"|"comAutoApprove"],
 *     "arguments":{"rule":"none"|"any"|"listed","values":[...]}, "audit":"...", "clsid":["{...}"]}
 */

#include "libservicing.h"
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

static BOOL IsIdChar(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
           c == '.' || c == '_' || c == '-';
}

static BOOL IsId(const char *s, size_t max)
{
    size_t n = s ? strlen(s) : 0, i;
    WCHAR wide[80];

    if (n == 0 || n > max)
        return FALSE;
    if (s[0] == '.')                                    /* "." and ".." are never ids */
        return FALSE;
    for (i = 0; i < n; i++)
    {
        if (!IsIdChar(s[i]))
            return FALSE;
        wide[i] = (WCHAR)(unsigned char)s[i];
        if (s[i] == '~')
            return FALSE;
    }
    wide[n] = 0;
    if (LnIsReservedName(wide, n))                      /* ids become directory names in the store */
        return FALSE;
    return TRUE;
}

/* ---- trust: the optional TIL authorization of an item (TIL-SERVICING-PROPOSAL.md) ---- */

#define TRUST_MAX_VALUES        16
#define TRUST_MAX_LIST_CHARS    1022
#define TRUST_MAX_AUDIT         260

static BOOL IsClsid(const char *s)
{
    static const char shape[] = "{XXXXXXXX-XXXX-XXXX-XXXX-XXXXXXXXXXXX}";
    size_t i;

    if (strlen(s) != sizeof(shape) - 1)
        return FALSE;
    for (i = 0; i < sizeof(shape) - 1; i++)
    {
        char c = s[i];

        if (shape[i] != 'X' ? c != shape[i]
                            : !((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F')))
            return FALSE;
    }
    return TRUE;
}

/* 1..16 non-empty strings into a double-NUL list of at most 1022 characters (the TIL's limit) */
static WCHAR *ParseStringList(const LN_JSON *array, BOOL (*valid)(const char *))
{
    const LN_JSON *v;
    size_t count = 0, chars = 0;
    WCHAR *list, *out, *w;

    if (!array || array->type != LnJsonArray)
        return NULL;
    for (v = array->child; v; v = v->next)
    {
        if (v->type != LnJsonString || !v->str || !v->str[0] || (valid && !valid(v->str)))
            return NULL;
        count++;
        chars += strlen(v->str) + 1;                    /* UTF-8 bytes bound the UTF-16 units */
    }
    if (count == 0 || count > TRUST_MAX_VALUES || chars + 1 > TRUST_MAX_LIST_CHARS)
        return NULL;
    list = calloc(chars + 1, sizeof(WCHAR));
    if (!list)
        return NULL;
    for (out = list, v = array->child; v; v = v->next)
    {
        w = LnUtf8ToWide(v->str);
        if (!w)
        {
            free(list);
            return NULL;
        }
        wcscpy(out, w);
        out += wcslen(w) + 1;
        free(w);
    }
    *out = 0;
    return list;
}

static BOOL HasExtension(const WCHAR *target, const WCHAR *ext)
{
    size_t n = wcslen(target), e = wcslen(ext);

    return n > e && !_wcsicmp(target + n - e, ext);
}

/* autoElevate and COM approval: directly in System32; uiAccess: System32 or Program Files subtrees.
 * Drivers never; the directory chain of a uiAccess target is checked again when the entry is written. */
static BOOL TrustTargetAllowed(const LN_ITEM *item, DWORD roles)
{
    static const WCHAR System32[] = L"Windows\\System32\\";
    const WCHAR *t = item->target;
    BOOL inSystem32 = !_wcsnicmp(t, System32, wcslen(System32));

    if (item->driverStart != -1 || HasExtension(t, L".sys"))
        return FALSE;
    if ((roles & (LN_TRUST_ROLE_AUTO_ELEVATE | LN_TRUST_ROLE_COM_AUTO_APPROVE)) &&
        (!inSystem32 || wcschr(t + wcslen(System32), L'\\') != NULL))
        return FALSE;
    if ((roles & LN_TRUST_ROLE_UI_ACCESS) && !inSystem32 &&
        _wcsnicmp(t, L"Program Files\\", 14) && _wcsnicmp(t, L"Program Files (x86)\\", 20))
        return FALSE;
    if ((roles & (LN_TRUST_ROLE_AUTO_ELEVATE | LN_TRUST_ROLE_UI_ACCESS)) && !HasExtension(t, L".exe"))
        return FALSE;
    if ((roles & LN_TRUST_ROLE_COM_AUTO_APPROVE) && !HasExtension(t, L".exe") && !HasExtension(t, L".dll"))
        return FALSE;
    return TRUE;
}

static BOOL ParseTrust(const LN_JSON *obj, LN_ITEM *item)
{
    const LN_JSON *trust = LnJsonGet(obj, "trust"), *roles, *args, *v;
    const char *s, *rule;
    LN_TRUST *tr = &item->trust;

    if (!trust)
        return TRUE;
    if (trust->type != LnJsonObject || item->isDelete)
        return FALSE;

    s = LnJsonGetString(trust, "component");
    if (!IsId(s, 64))
        return FALSE;
    strcpy(tr->component, s);

    roles = LnJsonGet(trust, "roles");
    if (!roles || roles->type != LnJsonArray)
        return FALSE;
    for (v = roles->child; v; v = v->next)
    {
        if (v->type != LnJsonString || !v->str)
            return FALSE;
        if (!strcmp(v->str, "autoElevate"))
            tr->roles |= LN_TRUST_ROLE_AUTO_ELEVATE;
        else if (!strcmp(v->str, "uiAccess"))
            tr->roles |= LN_TRUST_ROLE_UI_ACCESS;
        else if (!strcmp(v->str, "comAutoApprove"))
            tr->roles |= LN_TRUST_ROLE_COM_AUTO_APPROVE;
        else
            return FALSE;
    }
    if (!tr->roles)
        return FALSE;

    args = LnJsonGet(trust, "arguments");
    rule = (args && args->type == LnJsonObject) ? LnJsonGetString(args, "rule") : NULL;
    if (!rule)
        return FALSE;
    if (!strcmp(rule, "none"))
        tr->argumentRule = LN_TRUST_ARGS_NONE;
    else if (!strcmp(rule, "any"))
        tr->argumentRule = LN_TRUST_ARGS_ANY;
    else if (!strcmp(rule, "listed"))
    {
        tr->argumentRule = LN_TRUST_ARGS_LISTED;
        tr->arguments = ParseStringList(LnJsonGet(args, "values"), NULL);
        if (!tr->arguments)
            return FALSE;
    }
    else
        return FALSE;

    /* "any arguments" only with the audit that shows no argument can steer the component */
    s = LnJsonGetString(trust, "audit");
    if (s)
    {
        if (!s[0] || strlen(s) > TRUST_MAX_AUDIT || !(tr->audit = LnUtf8ToWide(s)))
            return FALSE;
    }
    else if (tr->argumentRule == LN_TRUST_ARGS_ANY)
        return FALSE;

    /* A COM approval covers listed classes, never every class the server hosts */
    v = LnJsonGet(trust, "clsid");
    if (v && !(tr->clsids = ParseStringList(v, IsClsid)))
        return FALSE;
    if ((tr->roles & LN_TRUST_ROLE_COM_AUTO_APPROVE) && !tr->clsids)
        return FALSE;

    return TrustTargetAllowed(item, tr->roles);
}

void LnManifestFree(LN_MANIFEST *m)
{
    size_t i;

    for (i = 0; i < m->itemCount; i++)
    {
        free(m->items[i].path);
        free(m->items[i].target);
        free(m->items[i].trust.arguments);
        free(m->items[i].trust.audit);
        free(m->items[i].trust.clsids);
    }
    free(m->items);
    free(m->requires);
    free(m->supersedes);
    memset(m, 0, sizeof(*m));
}

/* "id", or "id<op>ver": both parts are ids (IsId); ver is "" when absent */
static BOOL SplitVersionRule(const char *s, const char *op, char id[65], char ver[65])
{
    const char *sep = strstr(s, op);
    size_t n = sep ? (size_t)(sep - s) : strlen(s);

    id[0] = ver[0] = 0;
    if (n == 0 || n > 64)
        return FALSE;
    memcpy(id, s, n);
    id[n] = 0;
    if (!IsId(id, 64))
        return FALSE;
    if (sep)
    {
        if (strlen(sep + strlen(op)) > 64)
            return FALSE;
        strcpy(ver, sep + strlen(op));
        if (!IsId(ver, 64))
            return FALSE;
    }
    return TRUE;
}

DWORD LnManifestParse(const char *text, size_t len, LN_MANIFEST *m)
{
    LN_JSON *root = NULL, *it;
    const LN_JSON *payloads;
    long long schema;
    const char *s;
    size_t n = 0, i;
    DWORD err;

    memset(m, 0, sizeof(*m));
    LnSha256Hex(text, len, m->manifestSha256);
    if (LnJsonParse(text, len, &root) || !root || root->type != LnJsonObject)
    {
        err = LN_E_MANIFEST_INVALID;
        goto fail;
    }
    if (!LnJsonGetInt(root, "schemaVersion", &schema) || schema != 1)
        goto bad;
    s = LnJsonGetString(root, "packageId");
    if (!IsId(s, 64)) goto bad;
    strcpy(m->packageId, s);
    s = LnJsonGetString(root, "releaseVersion");
    if (!IsId(s, 64)) goto bad;
    strcpy(m->releaseVersion, s);
    s = LnJsonGetString(root, "type");
    if (!s || (strcmp(s, "system-component") && strcmp(s, "driver") && strcmp(s, "tool")))
        goto bad;                                       /* "engine" is not part of stage 1 */
    strcpy(m->type, s);
    s = LnJsonGetString(root, "targetFamily");
    if (!s || strcmp(s, "Orosi")) goto bad;
    s = LnJsonGetString(root, "architecture");
    if (!s || (strcmp(s, "amd64") && strcmp(s, "x86"))) goto bad;
    strcpy(m->architecture, s);
    s = LnJsonGetString(root, "baseVersion");
    if (s && IsId(s, 31))
        strcpy(m->baseVersion, s);
    else if (s)
        goto bad;
    else
        strcpy(m->baseVersion, "0");
    s = LnJsonGetString(root, "certificateSha256");
    if (!s || !LnIsSha256Hex(s)) goto bad;
    strcpy(m->certificateSha256, s);

    {
        const LN_JSON *app = LnJsonGet(root, "applicability"), *arr, *e;
        size_t n;

        if (app && app->type != LnJsonObject)
            goto bad;
        arr = app ? LnJsonGet(app, "requires") : NULL;
        if (arr)
        {
            if (arr->type != LnJsonArray)
                goto bad;
            for (n = 0, e = arr->child; e; e = e->next)
                n++;
            if (n > 64)
                goto bad;
            if (n && !(m->requires = calloc(n, sizeof(LN_REQUIRES))))
            {
                err = ERROR_NOT_ENOUGH_MEMORY;
                goto fail;
            }
            for (e = arr->child; e; e = e->next)
            {
                LN_REQUIRES *r = &m->requires[m->requiresCount];

                if (e->type != LnJsonString || !SplitVersionRule(e->str, ">=", r->packageId, r->minVersion))
                    goto bad;
                m->requiresCount++;
            }
        }
        arr = app ? LnJsonGet(app, "supersedes") : NULL;
        if (arr)
        {
            if (arr->type != LnJsonArray)
                goto bad;
            for (n = 0, e = arr->child; e; e = e->next)
                n++;
            if (n > 64)
                goto bad;
            if (n && !(m->supersedes = calloc(n, sizeof(LN_SUPERSEDES))))
            {
                err = ERROR_NOT_ENOUGH_MEMORY;
                goto fail;
            }
            for (e = arr->child; e; e = e->next)
            {
                LN_SUPERSEDES *r = &m->supersedes[m->supersedesCount];

                if (e->type != LnJsonString || !SplitVersionRule(e->str, "<=", r->packageId, r->maxVersion))
                    goto bad;
                m->supersedesCount++;
            }
        }
    }

    payloads = LnJsonGet(root, "payloads");
    if (!payloads || payloads->type != LnJsonArray)
        goto bad;
    for (it = payloads->child; it; it = it->next)
        n++;
    if (n == 0 || n > LN_MAX_ITEMS)
        goto bad;
    m->items = calloc(n, sizeof(LN_ITEM));
    if (!m->items)
    {
        err = ERROR_NOT_ENOUGH_MEMORY;
        goto fail;
    }

    for (it = payloads->child; it; it = it->next)
    {
        LN_ITEM *item = &m->items[m->itemCount];
        const char *action = LnJsonGetString(it, "action");
        const char *path = LnJsonGetString(it, "path");
        const char *target = LnJsonGetString(it, "target");
        const char *sha = LnJsonGetString(it, "sha256");

        if (it->type != LnJsonObject || !target)
            goto bad;
        item->isDelete = action && !strcmp(action, "delete");
        if (action && !item->isDelete && strcmp(action, "replace"))
            goto bad;
        {
            long long ds;

            item->driverStart = -1;
            if (LnJsonGetInt(it, "driverStart", &ds))
            {
                if (ds < 0 || ds > 4)
                    goto bad;
                item->driverStart = (int)ds;
            }
        }
        {
            const char *cls = LnJsonGetString(it, "class");

            item->bootClass = FALSE;
            if (cls)
            {
                if (!strcmp(cls, "boot"))
                    item->bootClass = TRUE;
                else if (strcmp(cls, "user"))
                    goto bad;
            }
        }
        item->target = LnUtf8ToWide(target);
        m->itemCount++;                                 /* owned from here, freed on failure */
        if (item->bootClass && item->isDelete)
            goto bad;                                   /* the boot route only swaps existing files */
        if (!item->target ||
            !(item->bootClass ? LnTargetBootItemAllowed(item->target, item->driverStart)
                              : LnTargetItemAllowed(item->target, item->driverStart)))
        {
            err = LN_E_FORBIDDEN_TARGET;
            goto fail;
        }
        if (!item->isDelete)
        {
            if (!path || !sha || !LnIsSha256Hex(sha))
                goto bad;
            item->path = LnUtf8ToWide(path);
            if (!item->path || !LnIsSafeRelativePath(item->path))
                goto bad;
            strcpy(item->sha256, sha);
        }
        if (!ParseTrust(it, item))
            goto bad;
    }

    /* the same target twice (case-insensitively) would make the result order-dependent */
    for (i = 0; i < m->itemCount; i++)
    {
        size_t j;

        for (j = i + 1; j < m->itemCount; j++)
        {
            if (!_wcsicmp(m->items[i].target, m->items[j].target))
                goto bad;
            /* one entry per component: a second one would overwrite the first */
            if (m->items[i].trust.component[0] && !_stricmp(m->items[i].trust.component, m->items[j].trust.component))
                goto bad;
        }
    }
    /* boot-class rules (S1-BOOT-CLASS-DESIGN.md section 2): one group per package, so a failure is attributable
     * and only the kernel trio (which has a loader fallback) is swapped together; the kernel, HAL and bootvid
     * are all-or-none because their import graph is version-coupled. */
    {
        int group = 0;
        BOOL hasKernel = FALSE, hasHal = FALSE, hasBootvid = FALSE;

        for (i = 0; i < m->itemCount; i++)
        {
            const LN_ITEM *it2 = &m->items[i];
            int g;
            const WCHAR *base;

            if (!it2->bootClass)
                continue;
            g = LnTargetBootGroup(it2->target);
            if (!g || (group && group != g))
                goto bad;
            group = g;
            base = wcsrchr(it2->target, L'\\');
            base = base ? base + 1 : it2->target;
            if (!_wcsnicmp(base, L"ntoskrnl", 8) || !_wcsnicmp(base, L"ntkrnl", 6) || !_wcsnicmp(base, L"ntkrpamp", 8))
                hasKernel = TRUE;
            else if (!_wcsnicmp(base, L"hal", 3))
                hasHal = TRUE;
            else if (!_wcsicmp(base, L"bootvid.dll"))
                hasBootvid = TRUE;
        }
        if (group == 1 && !(hasKernel && hasHal && hasBootvid))
            goto bad;                                   /* the trio is atomic (BOOT-FALLBACK.md) */
        if (group != 1 && (hasKernel || hasHal || hasBootvid))
            goto bad;
        if (group)
        {
            /* a boot package carries only boot-class items: keep the transaction attributable */
            for (i = 0; i < m->itemCount; i++)
            {
                if (!m->items[i].bootClass)
                    goto bad;
            }
        }
    }
    LnJsonFree(root);
    return ERROR_SUCCESS;

bad:
    err = LN_E_MANIFEST_INVALID;
fail:
    LnJsonFree(root);
    LnManifestFree(m);
    return err;
}

DWORD LnManifestLoad(const WCHAR *path, LN_MANIFEST *m)
{
    BYTE *data;
    size_t len;
    DWORD err = LnReadFileAll(path, &data, &len);

    if (err)
        return err;
    err = LnManifestParse((const char *)data, len, m);
    free(data);
    return err;
}
