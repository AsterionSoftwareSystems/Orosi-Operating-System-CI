/*
 * PROJECT:     Orosi object picker (objsel.dll)
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Local-machine accounts: enumeration, name resolution and the selection block
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 *
 * Clean-room: NetUserEnum/NetLocalGroupEnum, LookupAccountName/Sid and the well-known SID
 * table are public Win32 contracts; the CFSTR_DSOP_DS_SELECTION_LIST layout follows the
 * public objsel.h description (one HGLOBAL block: DS_SELECTION_LIST, then the strings and
 * the fetched-attribute VARIANTs of every item).
 */
#include "picker.h"
#include <lm.h>
#include <strsafe.h>

PWSTR PickDup(PCWSTR Text)
{
    SIZE_T n = Text ? wcslen(Text) : 0;
    PWSTR copy = HeapAlloc(GetProcessHeap(), 0, (n + 1) * sizeof(WCHAR));
    if (copy)
    {
        if (n) memcpy(copy, Text, n * sizeof(WCHAR));
        copy[n] = 0;
    }
    return copy;
}

static PSID DupSid(PSID Sid)
{
    DWORD n = GetLengthSid(Sid);
    PSID copy = HeapAlloc(GetProcessHeap(), 0, n);
    if (copy && !CopySid(n, copy, Sid))
    {
        HeapFree(GetProcessHeap(), 0, copy);
        copy = NULL;
    }
    return copy;
}

static void FreeAccount(PPICK_ACCOUNT a)
{
    HeapFree(GetProcessHeap(), 0, a->Name);
    HeapFree(GetProcessHeap(), 0, a->Domain);
    HeapFree(GetProcessHeap(), 0, a->Description);
    HeapFree(GetProcessHeap(), 0, a->Sid);
    ZeroMemory(a, sizeof(*a));
}

void PickListFree(PPICK_LIST List)
{
    ULONG i;
    for (i = 0; i < List->Count; i++)
        FreeAccount(&List->Items[i]);
    HeapFree(GetProcessHeap(), 0, List->Items);
    ZeroMemory(List, sizeof(*List));
}

BOOL PickListContainsSid(const PICK_LIST *List, PSID Sid)
{
    ULONG i;
    for (i = 0; i < List->Count; i++)
        if (List->Items[i].Sid && EqualSid(List->Items[i].Sid, Sid))
            return TRUE;
    return FALSE;
}

BOOL PickListAdd(PPICK_LIST List, PCWSTR Name, PCWSTR Domain, PCWSTR Description, PSID Sid, SID_NAME_USE Use, BOOL Disabled)
{
    PPICK_ACCOUNT a;
    if (List->Count == List->Capacity)
    {
        ULONG cap = List->Capacity ? List->Capacity * 2 : 32;
        PPICK_ACCOUNT grown = List->Items ? HeapReAlloc(GetProcessHeap(), 0, List->Items, cap * sizeof(PICK_ACCOUNT))
                                          : HeapAlloc(GetProcessHeap(), 0, cap * sizeof(PICK_ACCOUNT));
        if (!grown) return FALSE;
        List->Items = grown;
        List->Capacity = cap;
    }
    a = &List->Items[List->Count];
    ZeroMemory(a, sizeof(*a));
    a->Name = PickDup(Name);
    a->Domain = PickDup(Domain ? Domain : L"");
    a->Description = PickDup(Description ? Description : L"");
    a->Sid = DupSid(Sid);
    a->Use = Use;
    a->Disabled = Disabled;
    if (!a->Name || !a->Domain || !a->Description || !a->Sid)
    {
        FreeAccount(a);
        return FALSE;
    }
    List->Count++;
    return TRUE;
}

ULONG PickAllowedTypes(const PICK_OPTIONS *Options)
{
    ULONG f = Options->Downlevel, types = 0;
    if (f & (DSOP_DOWNLEVEL_FILTER_USERS & 0x7FFFFFFF)) types |= PICK_TYPE_USERS;
    if (f & ((DSOP_DOWNLEVEL_FILTER_LOCAL_GROUPS | DSOP_DOWNLEVEL_FILTER_GLOBAL_GROUPS) & 0x7FFFFFFF)) types |= PICK_TYPE_GROUPS;
    if (f & (DSOP_DOWNLEVEL_FILTER_COMPUTERS & 0x7FFFFFFF)) types |= PICK_TYPE_COMPUTERS;
    if (f & ((DSOP_DOWNLEVEL_FILTER_ALL_WELLKNOWN_SIDS | DSOP_DOWNLEVEL_FILTER_WORLD | DSOP_DOWNLEVEL_FILTER_AUTHENTICATED_USER |
              DSOP_DOWNLEVEL_FILTER_ANONYMOUS | DSOP_DOWNLEVEL_FILTER_BATCH | DSOP_DOWNLEVEL_FILTER_CREATOR_OWNER |
              DSOP_DOWNLEVEL_FILTER_CREATOR_GROUP | DSOP_DOWNLEVEL_FILTER_DIALUP | DSOP_DOWNLEVEL_FILTER_INTERACTIVE |
              DSOP_DOWNLEVEL_FILTER_NETWORK | DSOP_DOWNLEVEL_FILTER_SERVICE | DSOP_DOWNLEVEL_FILTER_SYSTEM |
              DSOP_DOWNLEVEL_FILTER_TERMINAL_SERVER | DSOP_DOWNLEVEL_FILTER_LOCAL_SERVICE | DSOP_DOWNLEVEL_FILTER_NETWORK_SERVICE |
              DSOP_DOWNLEVEL_FILTER_REMOTE_LOGON) & 0x7FFFFFFF)) types |= PICK_TYPE_BUILTIN;
    if (!types) types = PICK_TYPE_USERS | PICK_TYPE_GROUPS | PICK_TYPE_BUILTIN; /* no down-level filter given: the Windows default set */
    return types;
}

ULONG PickDefaultTypes(const PICK_OPTIONS *Options, ULONG Allowed)
{
    ULONG types = 0;
    if (Options->ScopeFlags & DSOP_SCOPE_FLAG_DEFAULT_FILTER_USERS) types |= PICK_TYPE_USERS;
    if (Options->ScopeFlags & DSOP_SCOPE_FLAG_DEFAULT_FILTER_GROUPS) types |= PICK_TYPE_GROUPS;
    if (Options->ScopeFlags & DSOP_SCOPE_FLAG_DEFAULT_FILTER_COMPUTERS) types |= PICK_TYPE_COMPUTERS;
    types &= Allowed;
    return types ? types : Allowed;
}

/* Windows lists these built-in security principals for the local computer. */
static const struct { WELL_KNOWN_SID_TYPE Type; ULONG Flag; } WellKnown[] =
{
    { WinWorldSid, DSOP_DOWNLEVEL_FILTER_WORLD },
    { WinAuthenticatedUserSid, DSOP_DOWNLEVEL_FILTER_AUTHENTICATED_USER },
    { WinAnonymousSid, DSOP_DOWNLEVEL_FILTER_ANONYMOUS },
    { WinBatchSid, DSOP_DOWNLEVEL_FILTER_BATCH },
    { WinCreatorOwnerSid, DSOP_DOWNLEVEL_FILTER_CREATOR_OWNER },
    { WinCreatorGroupSid, DSOP_DOWNLEVEL_FILTER_CREATOR_GROUP },
    { WinDialupSid, DSOP_DOWNLEVEL_FILTER_DIALUP },
    { WinInteractiveSid, DSOP_DOWNLEVEL_FILTER_INTERACTIVE },
    { WinNetworkSid, DSOP_DOWNLEVEL_FILTER_NETWORK },
    { WinServiceSid, DSOP_DOWNLEVEL_FILTER_SERVICE },
    { WinLocalSystemSid, DSOP_DOWNLEVEL_FILTER_SYSTEM },
    { WinTerminalServerSid, DSOP_DOWNLEVEL_FILTER_TERMINAL_SERVER },
    { WinLocalServiceSid, DSOP_DOWNLEVEL_FILTER_LOCAL_SERVICE },
    { WinNetworkServiceSid, DSOP_DOWNLEVEL_FILTER_NETWORK_SERVICE },
    { WinRemoteLogonIdSid, DSOP_DOWNLEVEL_FILTER_REMOTE_LOGON },
    { WinLocalSid, DSOP_DOWNLEVEL_FILTER_ALL_WELLKNOWN_SIDS },
    { WinIUserSid, DSOP_DOWNLEVEL_FILTER_ALL_WELLKNOWN_SIDS },
    { WinRestrictedCodeSid, DSOP_DOWNLEVEL_FILTER_ALL_WELLKNOWN_SIDS },
};

static BOOL Matches(PCWSTR Name, PCWSTR Filter, BOOL Exact)
{
    SIZE_T n;
    if (!Filter || !*Filter) return TRUE;
    n = wcslen(Filter);
    if (Exact) return _wcsicmp(Name, Filter) == 0;
    return _wcsnicmp(Name, Filter, n) == 0;
}

static BOOL AddSid(const PICK_OPTIONS *Options, PPICK_LIST Out, PSID Sid, PCWSTR Description, BOOL Disabled, PCWSTR Filter, BOOL Exact)
{
    WCHAR name[256], domain[256];
    DWORD cn = 256, cd = 256;
    SID_NAME_USE use;
    if (!LookupAccountSidW(Options->Target, Sid, name, &cn, domain, &cd, &use))
        return TRUE; /* not resolvable here: skip it, as Windows does */
    if (!Matches(name, Filter, Exact) || PickListContainsSid(Out, Sid))
        return TRUE;
    return PickListAdd(Out, name, domain, Description, Sid, use, Disabled);
}

BOOL PickEnumerate(const PICK_OPTIONS *Options, ULONG Types, PCWSTR NameFilter, BOOL Exact, PPICK_LIST Out)
{
    BOOL ok = TRUE;
    ULONG allowed = PickAllowedTypes(Options) & Types;
    if (allowed & PICK_TYPE_BUILTIN)
    {
        ULONG i;
        BOOL all = (Options->Downlevel & 0x7FFFFFFF & (DSOP_DOWNLEVEL_FILTER_ALL_WELLKNOWN_SIDS & 0x7FFFFFFF)) != 0;
        for (i = 0; ok && i < ARRAYSIZE(WellKnown); i++)
        {
            BYTE buffer[SECURITY_MAX_SID_SIZE];
            DWORD cb = sizeof(buffer);
            if (!all && !(Options->Downlevel & 0x7FFFFFFF & (WellKnown[i].Flag & 0x7FFFFFFF)))
                continue;
            if (CreateWellKnownSid(WellKnown[i].Type, NULL, buffer, &cb))
                ok = AddSid(Options, Out, (PSID)buffer, L"", FALSE, NameFilter, Exact);
        }
    }
    if (ok && (allowed & PICK_TYPE_GROUPS))
    {
        PLOCALGROUP_INFO_1 groups = NULL;
        DWORD read = 0, total = 0, i;
        if (NetLocalGroupEnum(Options->Target, 1, (LPBYTE *)&groups, MAX_PREFERRED_LENGTH, &read, &total, NULL) == NERR_Success && groups)
        {
            for (i = 0; ok && i < read; i++)
            {
                BYTE buffer[SECURITY_MAX_SID_SIZE];
                WCHAR domain[256];
                DWORD cb = sizeof(buffer), cd = 256;
                SID_NAME_USE use;
                if (LookupAccountNameW(Options->Target, groups[i].lgrpi1_name, buffer, &cb, domain, &cd, &use))
                    ok = AddSid(Options, Out, (PSID)buffer, groups[i].lgrpi1_comment, FALSE, NameFilter, Exact);
            }
            NetApiBufferFree(groups);
        }
    }
    if (ok && (allowed & PICK_TYPE_USERS))
    {
        PUSER_INFO_20 users = NULL;
        DWORD read = 0, total = 0, i;
        if (NetUserEnum(Options->Target, 20, FILTER_NORMAL_ACCOUNT, (LPBYTE *)&users, MAX_PREFERRED_LENGTH, &read, &total, NULL) == NERR_Success && users)
        {
            for (i = 0; ok && i < read; i++)
            {
                BYTE buffer[SECURITY_MAX_SID_SIZE];
                WCHAR domain[256];
                DWORD cb = sizeof(buffer), cd = 256;
                SID_NAME_USE use;
                if (LookupAccountNameW(Options->Target, users[i].usri20_name, buffer, &cb, domain, &cd, &use))
                    ok = AddSid(Options, Out, (PSID)buffer, users[i].usri20_comment, (users[i].usri20_flags & UF_ACCOUNTDISABLE) != 0, NameFilter, Exact);
            }
            NetApiBufferFree(users);
        }
    }
    if (ok && (allowed & PICK_TYPE_COMPUTERS))
    {
        WCHAR computer[MAX_COMPUTERNAME_LENGTH + 2];
        DWORD n = ARRAYSIZE(computer) - 1;
        if (GetComputerNameW(computer, &n))
        {
            BYTE buffer[SECURITY_MAX_SID_SIZE];
            WCHAR domain[256];
            DWORD cb = sizeof(buffer), cd = 256;
            SID_NAME_USE use;
            wcscat(computer, L"$");
            if (LookupAccountNameW(Options->Target, computer, buffer, &cb, domain, &cd, &use))
                ok = AddSid(Options, Out, (PSID)buffer, L"", FALSE, NameFilter, Exact);
        }
    }
    return ok;
}

static BOOL TypeAllowed(ULONG Types, SID_NAME_USE Use)
{
    switch (Use)
    {
    case SidTypeUser: return (Types & PICK_TYPE_USERS) != 0;
    case SidTypeGroup: case SidTypeAlias: return (Types & PICK_TYPE_GROUPS) != 0;
    case SidTypeWellKnownGroup: return (Types & PICK_TYPE_BUILTIN) != 0;
    case SidTypeComputer: return (Types & PICK_TYPE_COMPUTERS) != 0;
    default: return FALSE;
    }
}

BOOL PickResolveName(const PICK_OPTIONS *Options, ULONG Types, PCWSTR Typed, PPICK_ACCOUNT Out)
{
    BYTE buffer[SECURITY_MAX_SID_SIZE];
    PSID sid = (PSID)buffer;
    PSID parsed = NULL;
    WCHAR name[256], domain[256];
    DWORD cb = sizeof(buffer), cn = 256, cd = 256;
    SID_NAME_USE use;
    BOOL found;
    WCHAR text[512];
    PCWSTR p = Typed;
    SIZE_T n;

    while (*p == L' ') p++;
    StringCchCopyW(text, ARRAYSIZE(text), p);
    n = wcslen(text);
    while (n && text[n - 1] == L' ') text[--n] = 0;
    if (!n) return FALSE;

    if (_wcsnicmp(text, L"S-1-", 4) == 0 && ConvertStringSidToSidW(text, &parsed))
    {
        found = LookupAccountSidW(Options->Target, parsed, name, &cn, domain, &cd, &use);
        if (found) { cb = GetLengthSid(parsed); CopySid(cb, sid, parsed); }
        LocalFree(parsed);
        if (!found) return FALSE;
    }
    else
    {
        found = LookupAccountNameW(Options->Target, text, sid, &cb, domain, &cd, &use);
        if (!found) return FALSE;
        cn = 256; cd = 256;
        if (!LookupAccountSidW(Options->Target, sid, name, &cn, domain, &cd, &use)) return FALSE;
    }
    if (!TypeAllowed(Types, use)) return FALSE;
    ZeroMemory(Out, sizeof(*Out));
    Out->Name = PickDup(name);
    Out->Domain = PickDup(domain);
    Out->Description = PickDup(L"");
    Out->Sid = DupSid(sid);
    Out->Use = use;
    if (!Out->Name || !Out->Domain || !Out->Description || !Out->Sid) { FreeAccount(Out); return FALSE; }
    return TRUE;
}

static PCWSTR ClassOf(SID_NAME_USE Use)
{
    switch (Use)
    {
    case SidTypeUser: return L"user";
    case SidTypeGroup: case SidTypeAlias: return L"group";
    case SidTypeComputer: return L"computer";
    default: return L"wellKnownPrincipal";
    }
}

/* "WinNT://<domain>/<name>" (the WinNT provider path of a local account) or, with
 * DSOP_SCOPE_FLAG_WANT_SID_PATH, "WinNT://<string SID>". */
static BOOL PathOf(const PICK_OPTIONS *Options, const PICK_ACCOUNT *a, PWSTR Out, SIZE_T Cch)
{
    if (Options->ScopeFlags & DSOP_SCOPE_FLAG_WANT_SID_PATH)
    {
        PWSTR s = NULL;
        BOOL ok = ConvertSidToStringSidW(a->Sid, &s) && SUCCEEDED(StringCchPrintfW(Out, Cch, L"WinNT://%s", s));
        if (s) LocalFree(s);
        return ok;
    }
    return SUCCEEDED(StringCchPrintfW(Out, Cch, L"WinNT://%s/%s", a->Domain, a->Name));
}

HGLOBAL PickBuildSelectionList(const PICK_OPTIONS *Options, const PICK_LIST *Selected)
{
    SIZE_T size = FIELD_OFFSET(DS_SELECTION_LIST, aDsSelection[Selected->Count ? Selected->Count : 1]);
    SIZE_T strings = 0, variants = 0, i, j;
    WCHAR path[1024];
    HGLOBAL block;
    BYTE *base, *cursor;
    PDS_SELECTION_LIST list;

    for (i = 0; i < Selected->Count; i++)
    {
        const PICK_ACCOUNT *a = &Selected->Items[i];
        if (!PathOf(Options, a, path, ARRAYSIZE(path))) return NULL;
        strings += (wcslen(a->Name) + 1 + wcslen(path) + 1 + wcslen(ClassOf(a->Use)) + 1 + 1) * sizeof(WCHAR); /* name, path, class, empty UPN */
        variants += Options->AttributeCount * sizeof(VARIANT);
    }
    size = (size + 7) & ~(SIZE_T)7;
    block = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, size + variants + strings);
    if (!block) return NULL;
    base = GlobalLock(block);
    if (!base) { GlobalFree(block); return NULL; }
    list = (PDS_SELECTION_LIST)base;
    list->cItems = Selected->Count;
    list->cFetchedAttributes = Options->AttributeCount;
    cursor = base + size;
    for (i = 0; i < Selected->Count; i++)
    {
        const PICK_ACCOUNT *a = &Selected->Items[i];
        DS_SELECTION *s = &list->aDsSelection[i];
        if (Options->AttributeCount)
        {
            VARIANT *v = (VARIANT *)cursor;
            s->pvarFetchedAttributes = v;
            for (j = 0; j < Options->AttributeCount; j++)
            {
                VariantInit(&v[j]);
                if (_wcsicmp(Options->Attributes[j], L"ObjectSid") == 0)
                {
                    DWORD cb = GetLengthSid(a->Sid);
                    SAFEARRAY *sa = SafeArrayCreateVector(VT_UI1, 0, cb);
                    void *data = NULL;
                    if (sa && SUCCEEDED(SafeArrayAccessData(sa, &data)))
                    {
                        memcpy(data, a->Sid, cb);
                        SafeArrayUnaccessData(sa);
                        V_VT(&v[j]) = VT_ARRAY | VT_UI1;
                        V_ARRAY(&v[j]) = sa;
                    }
                    else if (sa) SafeArrayDestroy(sa);
                }
            }
            cursor += Options->AttributeCount * sizeof(VARIANT);
        }
        s->flScopeType = DSOP_SCOPE_TYPE_TARGET_COMPUTER;
        s->pwzName = (PWSTR)cursor; wcscpy(s->pwzName, a->Name); cursor += (wcslen(a->Name) + 1) * sizeof(WCHAR);
        PathOf(Options, a, path, ARRAYSIZE(path));
        s->pwzADsPath = (PWSTR)cursor; wcscpy(s->pwzADsPath, path); cursor += (wcslen(path) + 1) * sizeof(WCHAR);
        s->pwzClass = (PWSTR)cursor; wcscpy(s->pwzClass, ClassOf(a->Use)); cursor += (wcslen(ClassOf(a->Use)) + 1) * sizeof(WCHAR);
        s->pwzUPN = (PWSTR)cursor; *s->pwzUPN = 0; cursor += sizeof(WCHAR);
    }
    GlobalUnlock(block);
    return block;
}
