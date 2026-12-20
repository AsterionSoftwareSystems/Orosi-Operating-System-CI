/*
 * PROJECT:     Orosi Access Control List Editor
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Advanced Security Settings: owner, every permission entry with its type, access,
 *              source and scope, Add/Remove/Edit of entries, inheritance on or off
 *
 * The dialog works on its own copy of the object's owner and DACL, read through the caller's
 * ISecurityInformation; Apply and OK write them back through the same interface, so the object's
 * own rules (and the caller's token) decide what is allowed.
 */

#include "precomp.h"

#include <sddl.h>
#include <strsafe.h>
#include <uxtheme.h>
#include <authz.h>
#include <winnetwk.h>

#define NDEBUG
#include <debug.h>

#include "resource.h"

/* the scopes a container entry can have, in the order of IDS_ADV_APPLIES_0.. */
static const UCHAR AppliesFlags[] =
{
    0,
    CONTAINER_INHERIT_ACE | OBJECT_INHERIT_ACE,
    CONTAINER_INHERIT_ACE,
    OBJECT_INHERIT_ACE,
    INHERIT_ONLY_ACE | CONTAINER_INHERIT_ACE | OBJECT_INHERIT_ACE,
    INHERIT_ONLY_ACE | CONTAINER_INHERIT_ACE,
    INHERIT_ONLY_ACE | OBJECT_INHERIT_ACE,
};

#define SCOPE_FLAGS (CONTAINER_INHERIT_ACE | OBJECT_INHERIT_ACE | INHERIT_ONLY_ACE)

typedef struct _ADV_ENTRY
{
    PACE_HEADER Ace;    /* heap copy */
    LPWSTR Name;        /* LocalAlloc */
    INT Image;
    LPWSTR From;        /* LocalAlloc: where an inherited entry comes from, when the object says */
} ADV_ENTRY, *PADV_ENTRY;

/* the pages of the Advanced box; the tabs show them in this order and the Share page only for a share */
enum
{
    ADV_PAGE_PERMISSIONS,
    ADV_PAGE_SHARE,
    ADV_PAGE_AUDITING,
    ADV_PAGE_EFFECTIVE,
    ADV_PAGE_COUNT
};

struct _ADV_DIALOG;

/* the entry list of one page: the DACL of Permissions or the SACL of Auditing */
typedef struct _ADV_LIST
{
    struct _ADV_DIALOG *ad;
    BOOL Audit;
    HWND hPage;
    HWND hList;
    PADV_ENTRY Entries;
    ULONG nEntries;
    ULONG cEntries;
    BOOL Protected;
    BOOL Dirty;
} ADV_LIST, *PADV_LIST;

typedef struct _ADV_DIALOG
{
    PSECURITY_PAGE sp;
    LPSECURITYINFO psi;
    HWND hDlg;
    HWND hTab;
    HWND hPages[ADV_PAGE_COUNT];
    INT TabPages[ADV_PAGE_COUNT];   /* the page of each tab */
    INT nTabs;
    HIMAGELIST hImages;
    PSI_ACCESS Access;
    ULONG nAccess;
    PSI_INHERIT_TYPE Inherit;
    ULONG nInherit;
    ADV_LIST Perm;
    ADV_LIST Audit;
    PSID Owner;         /* heap copy */
    LPWSTR OwnerName;   /* LocalAlloc */
    BOOL Container;
    BOOL CanEdit;
    BOOL CanAudit;      /* the object offers its SACL and it could be read */
    BOOL OwnerDirty;
    BOOL ReadDenied;    /* the security could not be read: only the owner can be changed */
    BOOL Changed;       /* something was written: the page reloads */
    WCHAR EffKey;       /* the Select a user mnemonic, lower case: a SysLink shows no & prefix */
    PSID EffSid;
    LPWSTR EffName;
    HIMAGELIST hEffImages;
    BOOL EffRemoteShown;
    PSECURITY_DESCRIPTOR ShareSd;   /* LocalAlloc copy of the share's, for the Share tab */
} ADV_DIALOG, *PADV_DIALOG;

typedef struct _ENTRY_DIALOG
{
    PADV_DIALOG ad;
    PADV_LIST List;
    HWND hDlg;
    HWND hPerms;
    PSID Sid;           /* heap copy */
    LPWSTR Name;        /* LocalAlloc */
    INT Image;
    BOOL Deny;
    UCHAR AuditFlags;   /* Success and/or Fail, for an auditing entry */
    UCHAR Flags;        /* scope and no-propagate, without INHERITED_ACE */
    ACCESS_MASK Mask;   /* mapped to specific rights */
    BOOL ReadOnly;
    BOOL ShowAdvanced;
    BOOL Filling;
    PACE_HEADER Result; /* heap, on OK */
} ENTRY_DIALOG, *PENTRY_DIALOG;

static PSID
AdvAceSid(IN PACE_HEADER Ace)
{
    switch (Ace->AceType)
    {
        case ACCESS_ALLOWED_ACE_TYPE:
        case ACCESS_DENIED_ACE_TYPE:
        case SYSTEM_AUDIT_ACE_TYPE:
        case SYSTEM_ALARM_ACE_TYPE:
        case ACCESS_ALLOWED_CALLBACK_ACE_TYPE:
        case ACCESS_DENIED_CALLBACK_ACE_TYPE:
        case SYSTEM_AUDIT_CALLBACK_ACE_TYPE:
        case SYSTEM_ALARM_CALLBACK_ACE_TYPE:
        case SYSTEM_MANDATORY_LABEL_ACE_TYPE:
            return (PSID)&((PACCESS_ALLOWED_ACE)Ace)->SidStart;

        case ACCESS_ALLOWED_OBJECT_ACE_TYPE:
        case ACCESS_DENIED_OBJECT_ACE_TYPE:
        case SYSTEM_AUDIT_OBJECT_ACE_TYPE:
        case SYSTEM_ALARM_OBJECT_ACE_TYPE:
        case ACCESS_ALLOWED_CALLBACK_OBJECT_ACE_TYPE:
        case ACCESS_DENIED_CALLBACK_OBJECT_ACE_TYPE:
        case SYSTEM_AUDIT_CALLBACK_OBJECT_ACE_TYPE:
        case SYSTEM_ALARM_CALLBACK_OBJECT_ACE_TYPE:
        {
            PACCESS_ALLOWED_OBJECT_ACE ObjAce = (PACCESS_ALLOWED_OBJECT_ACE)Ace;
            PBYTE Sid = (PBYTE)&ObjAce->ObjectType;

            if (ObjAce->Flags & ACE_OBJECT_TYPE_PRESENT)
                Sid += sizeof(GUID);
            if (ObjAce->Flags & ACE_INHERITED_OBJECT_TYPE_PRESENT)
                Sid += sizeof(GUID);
            return (PSID)Sid;
        }
    }
    return NULL;
}

static BOOL
AdvIsDeny(IN PACE_HEADER Ace)
{
    return Ace->AceType == ACCESS_DENIED_ACE_TYPE ||
           Ace->AceType == ACCESS_DENIED_OBJECT_ACE_TYPE ||
           Ace->AceType == ACCESS_DENIED_CALLBACK_ACE_TYPE ||
           Ace->AceType == ACCESS_DENIED_CALLBACK_OBJECT_ACE_TYPE;
}

/* the plain allow/deny/audit entries are the ones the entry dialog can change */
static BOOL
AdvIsPlain(IN PACE_HEADER Ace)
{
    return Ace->AceType == ACCESS_ALLOWED_ACE_TYPE ||
           Ace->AceType == ACCESS_DENIED_ACE_TYPE ||
           Ace->AceType == SYSTEM_AUDIT_ACE_TYPE;
}

#define AUDIT_FLAGS (SUCCESSFUL_ACCESS_ACE_FLAG | FAILED_ACCESS_ACE_FLAG)

/* the Type column and box of an auditing entry: Success, Fail or All */
static UINT
AdvAuditTypeString(IN UCHAR AceFlags)
{
    switch (AceFlags & AUDIT_FLAGS)
    {
        case SUCCESSFUL_ACCESS_ACE_FLAG: return IDS_ADV_AUDIT_SUCCESS;
        case FAILED_ACCESS_ACE_FLAG: return IDS_ADV_AUDIT_FAIL;
        default: return IDS_ADV_AUDIT_ALL;
    }
}

static LPWSTR
AdvLoadString(IN UINT Id, OUT LPWSTR Buffer, IN INT Count)
{
    if (!LoadStringW(hDllInstance, Id, Buffer, Count))
        Buffer[0] = L'\0';
    return Buffer;
}

/* "Administrators (PC\Administrators)", "SYSTEM": the names as Windows shows them */
static VOID
AdvLookupName(IN PADV_DIALOG ad,
              IN PSID Sid,
              OUT LPWSTR *Name,
              OUT INT *Image)
{
    WCHAR Account[256], Domain[256];
    DWORD cAccount = ARRAYSIZE(Account), cDomain = ARRAYSIZE(Domain);
    SID_NAME_USE Use;

    *Name = NULL;
    *Image = 2;

    if (Sid != NULL &&
        LookupAccountSidW(ad->sp->ServerName, Sid, Account, &cAccount, Domain, &cDomain, &Use))
    {
        switch (Use)
        {
            case SidTypeUser:
                *Image = 0;
                break;
            case SidTypeGroup:
            case SidTypeAlias:
            case SidTypeWellKnownGroup:
                *Image = 1;
                break;
            default:
                break;
        }

        if ((Use == SidTypeUser || Use == SidTypeGroup || Use == SidTypeAlias) && Domain[0] != L'\0')
        {
            /* the built-in groups are named after the computer, as on Windows */
            if (Use == SidTypeAlias && _wcsicmp(Domain, L"BUILTIN") == 0)
            {
                cDomain = ARRAYSIZE(Domain);
                if (!GetComputerNameW(Domain, &cDomain))
                    StringCchCopyW(Domain, ARRAYSIZE(Domain), L"BUILTIN");
            }
            LoadAndFormatString(hDllInstance, IDS_USERDOMAINFORMAT, Name, Account, Domain, Account);
        }
        else
        {
            LoadAndFormatString(hDllInstance, IDS_USERFORMAT, Name, Account);
        }
    }

    if (*Name == NULL && Sid != NULL)
        ConvertSidToStringSidW(Sid, Name);
}

static LPCWSTR
AdvAccessDisplayName(IN PADV_DIALOG ad,
                     IN PSI_ACCESS Access,
                     OUT LPWSTR Buffer,
                     IN INT Count)
{
    if (IS_INTRESOURCE(Access->pszName))
    {
        if (!LoadStringW(ad->sp->ObjectInfo.hInstance,
                         (UINT)(ULONG_PTR)Access->pszName,
                         Buffer,
                         Count))
        {
            AdvLoadString(IDS_UNKNOWN, Buffer, Count);
        }
        return Buffer;
    }
    return Access->pszName ? Access->pszName : L"";
}

static ACCESS_MASK
AdvMappedMask(IN PADV_DIALOG ad,
              IN PACE_HEADER Ace)
{
    UCHAR Flags = Ace->AceFlags;
    ACCESS_MASK Mask = ((PACCESS_ALLOWED_ACE)Ace)->Mask;

    ad->psi->lpVtbl->MapGeneric(ad->psi, NULL, &Flags, &Mask);
    return Mask;
}

/* the general right, else the single specific right, whose rights the entry holds exactly, or "Special" */
static VOID
AdvAccessText(IN PADV_DIALOG ad,
              IN ACCESS_MASK Mask,
              OUT LPWSTR Buffer,
              IN INT Count)
{
    DWORD Pass[2] = { SI_ACCESS_GENERAL | (ad->Container ? SI_ACCESS_CONTAINER : 0), SI_ACCESS_SPECIFIC };
    ULONG i, p;

    for (p = 0; p < ARRAYSIZE(Pass); p++)
    {
        for (i = 0; i < ad->nAccess; i++)
        {
            if ((ad->Access[i].dwFlags & Pass[p]) &&
                ad->Access[i].mask != 0 &&
                ad->Access[i].mask == Mask)
            {
                LPCWSTR Name = AdvAccessDisplayName(ad, &ad->Access[i], Buffer, Count);

                if (Name != Buffer)
                    StringCchCopyW(Buffer, Count, Name);
                return;
            }
        }
    }
    AdvLoadString(IDS_ADV_SPECIAL, Buffer, Count);
}

/* the scopes the object offers: its own list, or the folder scopes */
static ULONG
AdvScopeCount(IN PADV_DIALOG ad)
{
    if (!ad->Container)
        return 0;
    return ad->nInherit ? ad->nInherit : ARRAYSIZE(AppliesFlags);
}

static UCHAR
AdvScopeFlags(IN PADV_DIALOG ad, IN ULONG Index)
{
    return ad->nInherit ? ((UCHAR)ad->Inherit[Index].dwFlags & SCOPE_FLAGS) : AppliesFlags[Index];
}

static VOID
AdvScopeName(IN PADV_DIALOG ad,
             IN ULONG Index,
             OUT LPWSTR Buffer,
             IN INT Count)
{
    if (ad->nInherit)
    {
        LPCWSTR Name = ad->Inherit[Index].pszName;

        if (IS_INTRESOURCE(Name))
        {
            if (!LoadStringW(ad->sp->ObjectInfo.hInstance, (UINT)(ULONG_PTR)Name, Buffer, Count))
                Buffer[0] = L'\0';
        }
        else
        {
            StringCchCopyW(Buffer, Count, Name ? Name : L"");
        }
    }
    else
    {
        AdvLoadString(IDS_ADV_APPLIES_0 + Index, Buffer, Count);
    }
}

static INT
AdvFindScope(IN PADV_DIALOG ad, IN UCHAR Flags)
{
    ULONG i, n = AdvScopeCount(ad);
    UCHAR Used = 0;

    /* bits none of the object's scopes uses do not count (object inherit on a key) */
    for (i = 0; i < n; i++)
        Used |= AdvScopeFlags(ad, i);
    Flags &= SCOPE_FLAGS & Used;

    for (i = 0; i < n; i++)
    {
        if (AdvScopeFlags(ad, i) == Flags)
            return (INT)i;
    }
    return -1;
}

/* the scope a new entry starts with: of the scopes the object offers, the widest one that
   includes the object itself (This folder, subfolders and files; This key and subkeys) */
static UCHAR
AdvDefaultScope(IN PADV_DIALOG ad)
{
    ULONG i, n = AdvScopeCount(ad);
    UCHAR Best = 0;
    INT BestBits = -1;

    for (i = 0; i < n; i++)
    {
        UCHAR Flags = AdvScopeFlags(ad, i);
        INT Bits = ((Flags & CONTAINER_INHERIT_ACE) ? 1 : 0) + ((Flags & OBJECT_INHERIT_ACE) ? 1 : 0);

        if (!(Flags & INHERIT_ONLY_ACE) && Bits > BestBits)
        {
            Best = Flags;
            BestBits = Bits;
        }
    }
    return Best;
}

static VOID
AdvFreeEntry(IN PADV_ENTRY Entry)
{
    if (Entry->Ace != NULL)
        HeapFree(GetProcessHeap(), 0, Entry->Ace);
    if (Entry->Name != NULL)
        LocalFree((HLOCAL)Entry->Name);
    if (Entry->From != NULL)
        LocalFree((HLOCAL)Entry->From);
    ZeroMemory(Entry, sizeof(*Entry));
}

static VOID
AdvFreeEntries(IN PADV_LIST l)
{
    ULONG i;

    for (i = 0; i < l->nEntries; i++)
        AdvFreeEntry(&l->Entries[i]);
    l->nEntries = 0;
}

/* the entries and the array itself */
static VOID
AdvFreeList(IN PADV_LIST l)
{
    AdvFreeEntries(l);
    if (l->Entries != NULL)
        HeapFree(GetProcessHeap(), 0, l->Entries);
    l->Entries = NULL;
    l->cEntries = 0;
}

/* takes Ace over (a heap block) */
static PADV_ENTRY
AdvAddEntry(IN PADV_LIST l,
            IN PACE_HEADER Ace)
{
    PADV_ENTRY Entry;

    if (l->nEntries == l->cEntries)
    {
        ULONG Count = l->cEntries ? l->cEntries * 2 : 16;
        PADV_ENTRY New;

        if (l->Entries == NULL)
            New = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Count * sizeof(ADV_ENTRY));
        else
            New = HeapReAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, l->Entries, Count * sizeof(ADV_ENTRY));
        if (New == NULL)
        {
            HeapFree(GetProcessHeap(), 0, Ace);
            return NULL;
        }
        l->Entries = New;
        l->cEntries = Count;
    }

    Entry = &l->Entries[l->nEntries++];
    ZeroMemory(Entry, sizeof(*Entry));
    Entry->Ace = Ace;
    AdvLookupName(l->ad, AdvAceSid(Ace), &Entry->Name, &Entry->Image);
    if (Entry->Name == NULL)
    {
        WCHAR Unknown[64];
        SIZE_T Size;

        /* an entry type the dialog does not know: shown, kept, never changed */
        AdvLoadString(IDS_UNKNOWN, Unknown, ARRAYSIZE(Unknown));
        Size = (wcslen(Unknown) + 1) * sizeof(WCHAR);
        Entry->Name = (LPWSTR)LocalAlloc(LMEM_FIXED, Size);
        if (Entry->Name != NULL)
            CopyMemory(Entry->Name, Unknown, Size);
    }
    return Entry;
}

static PACE_HEADER
AdvCopyAce(IN PACE_HEADER Ace)
{
    PACE_HEADER Copy = HeapAlloc(GetProcessHeap(), 0, Ace->AceSize);

    if (Copy != NULL)
        CopyMemory(Copy, Ace, Ace->AceSize);
    return Copy;
}

/* the entries, the owner and the protection the dialog holds */
typedef struct _ADV_STATE
{
    PADV_ENTRY Entries;
    ULONG nEntries;
    ULONG cEntries;
    PSID Owner;
    LPWSTR OwnerName;
    BOOL Protected;
} ADV_STATE, *PADV_STATE;

static VOID
AdvTakeState(IN PADV_DIALOG ad,
             OUT PADV_STATE State)
{
    State->Entries = ad->Perm.Entries;
    State->nEntries = ad->Perm.nEntries;
    State->cEntries = ad->Perm.cEntries;
    State->Owner = ad->Owner;
    State->OwnerName = ad->OwnerName;
    State->Protected = ad->Perm.Protected;
    ad->Perm.Entries = NULL;
    ad->Perm.nEntries = 0;
    ad->Perm.cEntries = 0;
    ad->Owner = NULL;
    ad->OwnerName = NULL;
}

/* frees what the dialog holds now and puts State back */
static VOID
AdvRestoreState(IN PADV_DIALOG ad,
                IN PADV_STATE State)
{
    AdvFreeList(&ad->Perm);
    if (ad->Owner != NULL)
        HeapFree(GetProcessHeap(), 0, ad->Owner);
    if (ad->OwnerName != NULL)
        LocalFree((HLOCAL)ad->OwnerName);
    ad->Perm.Entries = State->Entries;
    ad->Perm.nEntries = State->nEntries;
    ad->Perm.cEntries = State->cEntries;
    ad->Owner = State->Owner;
    ad->OwnerName = State->OwnerName;
    ad->Perm.Protected = State->Protected;
}

static VOID
AdvFreeState(IN PADV_STATE State)
{
    ULONG i;

    for (i = 0; i < State->nEntries; i++)
        AdvFreeEntry(&State->Entries[i]);
    if (State->Entries != NULL)
        HeapFree(GetProcessHeap(), 0, State->Entries);
    if (State->Owner != NULL)
        HeapFree(GetProcessHeap(), 0, State->Owner);
    if (State->OwnerName != NULL)
        LocalFree((HLOCAL)State->OwnerName);
    ZeroMemory(State, sizeof(*State));
}

/* copies every entry of Acl into the list, also the ones the dialog cannot change,
   since Apply writes the ACL back from it; with where inherited entries come from */
static HRESULT
AdvAddAces(IN PADV_LIST l,
           IN PACL Acl)
{
    PADV_DIALOG ad = l->ad;
    ISecurityObjectTypeInfo *TypeInfo = NULL;
    PINHERITED_FROM InheritedFrom = NULL;
    HRESULT hRet = S_OK;
    DWORD i;

    /* where inherited entries come from, when the object can say */
    if (SUCCEEDED(ad->psi->lpVtbl->QueryInterface(ad->psi,
                                                  &IID_ISecurityObjectTypeInfo,
                                                  (PVOID *)&TypeInfo)) &&
        TypeInfo != NULL)
    {
        if (FAILED(TypeInfo->lpVtbl->GetInheritSource(TypeInfo,
                                                      l->Audit ? SACL_SECURITY_INFORMATION : DACL_SECURITY_INFORMATION,
                                                      Acl,
                                                      &InheritedFrom)))
        {
            InheritedFrom = NULL;
        }
        TypeInfo->lpVtbl->Release(TypeInfo);
    }

    for (i = 0; i < Acl->AceCount; i++)
    {
        PACE_HEADER Ace, Copy;
        PADV_ENTRY Entry;

        if (!GetAce(Acl, i, (PVOID *)&Ace))
        {
            hRet = HRESULT_FROM_WIN32(GetLastError());
            break;
        }
        Copy = AdvCopyAce(Ace);
        Entry = (Copy != NULL) ? AdvAddEntry(l, Copy) : NULL;
        if (Entry == NULL)
        {
            hRet = E_OUTOFMEMORY;
            break;
        }
        if (InheritedFrom != NULL &&
            (Ace->AceFlags & INHERITED_ACE) &&
            InheritedFrom[i].AncestorName != NULL &&
            InheritedFrom[i].AncestorName[0] != L'\0')
        {
            SIZE_T Length = (wcslen(InheritedFrom[i].AncestorName) + 1) * sizeof(WCHAR);

            Entry->From = (LPWSTR)LocalAlloc(LMEM_FIXED, Length);
            if (Entry->From != NULL)
                CopyMemory(Entry->From, InheritedFrom[i].AncestorName, Length);
        }
    }

    if (InheritedFrom != NULL)
        LocalFree((HLOCAL)InheritedFrom);
    return hRet;
}

/* Reads the owner and the DACL the object holds now. Every entry is kept, also the
   ones the dialog cannot change, since Apply writes the DACL back from this list.
   On failure the dialog keeps what it held before. */
static HRESULT
AdvLoad(IN PADV_DIALOG ad)
{
    PSECURITY_DESCRIPTOR Sd = NULL;
    SECURITY_DESCRIPTOR_CONTROL Control = 0;
    DWORD Revision;
    BOOL Present = FALSE, Defaulted = FALSE;
    PACL Dacl = NULL;
    PSID Owner = NULL;
    ADV_STATE Old;
    HRESULT hRet;

    hRet = ad->psi->lpVtbl->GetSecurity(ad->psi,
                                        OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION,
                                        &Sd,
                                        FALSE);
    if (FAILED(hRet) || Sd == NULL)
        return FAILED(hRet) ? hRet : E_FAIL;

    AdvTakeState(ad, &Old);
    hRet = S_OK;

    GetSecurityDescriptorControl(Sd, &Control, &Revision);
    ad->Perm.Protected = (Control & SE_DACL_PROTECTED) != 0;

    if (GetSecurityDescriptorOwner(Sd, &Owner, &Defaulted) && Owner != NULL)
    {
        DWORD Length = GetLengthSid(Owner);

        ad->Owner = HeapAlloc(GetProcessHeap(), 0, Length);
        if (ad->Owner != NULL)
        {
            INT Image;

            CopySid(Length, ad->Owner, Owner);
            AdvLookupName(ad, ad->Owner, &ad->OwnerName, &Image);
        }
        else
        {
            hRet = E_OUTOFMEMORY;
        }
    }

    if (SUCCEEDED(hRet) &&
        GetSecurityDescriptorDacl(Sd, &Present, &Dacl, &Defaulted) && Present && Dacl != NULL)
    {
        hRet = AdvAddAces(&ad->Perm, Dacl);
    }

    LocalFree((HLOCAL)Sd);

    if (FAILED(hRet))
    {
        AdvRestoreState(ad, &Old);
        return hRet;
    }

    AdvFreeState(&Old);
    ad->Perm.Dirty = FALSE;
    ad->OwnerDirty = FALSE;
    return S_OK;
}

/* Reads the SACL the object holds now into the Auditing list. On failure (no
   security privilege, for one) the list keeps what it held before. */
static HRESULT
AdvLoadAudit(IN PADV_DIALOG ad)
{
    PADV_LIST l = &ad->Audit;
    PSECURITY_DESCRIPTOR Sd = NULL;
    SECURITY_DESCRIPTOR_CONTROL Control = 0;
    DWORD Revision;
    BOOL Present = FALSE, Defaulted = FALSE;
    PACL Sacl = NULL;
    ADV_LIST Old = *l;
    HRESULT hRet;

    hRet = ad->psi->lpVtbl->GetSecurity(ad->psi, SACL_SECURITY_INFORMATION, &Sd, FALSE);
    if (FAILED(hRet) || Sd == NULL)
        return FAILED(hRet) ? hRet : E_FAIL;

    l->Entries = NULL;
    l->nEntries = 0;
    l->cEntries = 0;
    GetSecurityDescriptorControl(Sd, &Control, &Revision);
    l->Protected = (Control & SE_SACL_PROTECTED) != 0;
    if (GetSecurityDescriptorSacl(Sd, &Present, &Sacl, &Defaulted) && Present && Sacl != NULL)
        hRet = AdvAddAces(l, Sacl);
    LocalFree((HLOCAL)Sd);

    if (FAILED(hRet))
    {
        AdvFreeList(l);
        *l = Old;
        return hRet;
    }
    AdvFreeList(&Old);
    l->Dirty = FALSE;
    return S_OK;
}

static VOID
AdvUpdateButtons(IN PADV_LIST l);

static VOID
AdvFillList(IN PADV_LIST l,
            IN INT Select)
{
    PADV_DIALOG ad = l->ad;
    WCHAR Text[256];
    ULONG i;

    if (l->hList == NULL)
        return;
    SendMessageW(l->hList, WM_SETREDRAW, FALSE, 0);
    (void)ListView_DeleteAllItems(l->hList);

    for (i = 0; i < l->nEntries; i++)
    {
        PADV_ENTRY Entry = &l->Entries[i];
        PACE_HEADER Ace = Entry->Ace;
        LVITEMW li;
        INT Index, Column = 1;

        ZeroMemory(&li, sizeof(li));
        li.mask = LVIF_TEXT | LVIF_IMAGE | LVIF_PARAM;
        li.iItem = (INT)i;
        li.pszText = Entry->Name ? Entry->Name : L"";
        li.iImage = Entry->Image;
        li.lParam = (LPARAM)i;
        Index = ListView_InsertItem(l->hList, &li);
        if (Index < 0)
            continue;

        AdvLoadString(l->Audit ? AdvAuditTypeString(Ace->AceFlags) :
                      AdvIsDeny(Ace) ? IDS_ADVANCED_DENY : IDS_ADVANCED_ALLOW,
                      Text, ARRAYSIZE(Text));
        ListView_SetItemText(l->hList, Index, Column++, Text);

        AdvAccessText(ad, AdvMappedMask(ad, Ace), Text, ARRAYSIZE(Text));
        ListView_SetItemText(l->hList, Index, Column++, Text);

        if (!(Ace->AceFlags & INHERITED_ACE))
            AdvLoadString(IDS_ADV_NONE, Text, ARRAYSIZE(Text));
        else if (Entry->From != NULL)
            StringCchCopyW(Text, ARRAYSIZE(Text), Entry->From);
        else
            AdvLoadString(IDS_ADV_PARENT, Text, ARRAYSIZE(Text));
        ListView_SetItemText(l->hList, Index, Column++, Text);

        if (ad->Container)
        {
            INT Scope = AdvFindScope(ad, Ace->AceFlags);

            if (Scope >= 0)
                AdvScopeName(ad, (ULONG)Scope, Text, ARRAYSIZE(Text));
            else
                AdvLoadString(IDS_ADV_SPECIAL, Text, ARRAYSIZE(Text));
            ListView_SetItemText(l->hList, Index, Column++, Text);
        }
    }

    /* nothing is selected when the dialog opens, as on Windows */
    if (l->nEntries != 0 && Select >= 0)
    {
        if ((ULONG)Select >= l->nEntries)
            Select = (INT)l->nEntries - 1;
        ListView_SetItemState(l->hList, Select, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
        ListView_EnsureVisible(l->hList, Select, FALSE);
    }

    SendMessageW(l->hList, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(l->hList, NULL, TRUE);
    AdvUpdateButtons(l);
}

static INT
AdvSelected(IN PADV_LIST l)
{
    INT Index = (l->hList != NULL) ? ListView_GetNextItem(l->hList, -1, LVNI_SELECTED) : -1;

    if (Index < 0 || (ULONG)Index >= l->nEntries)
        return -1;
    return Index;
}

static VOID
AdvShowOwner(IN PADV_DIALOG ad)
{
    WCHAR None[64];
    HWND hOwner = GetDlgItem(ad->hDlg, IDC_ADV_OWNER);
    HWND hLink = GetDlgItem(ad->hDlg, IDC_ADV_CHANGEOWNER);
    RECT rc;
    HDC hdc;
    SIZE Size;
    HFONT Font, OldFont;
    LPCWSTR Text;

    if (ad->OwnerName != NULL)
    {
        Text = ad->OwnerName;
    }
    else if (ad->ReadDenied)
    {
        AdvLoadString(IDS_ADV_OWNER_UNREADABLE, None, ARRAYSIZE(None));
        Text = None;
    }
    else
    {
        WCHAR Format[64];

        /* "Owner: (none)" without the label */
        AdvLoadString(IDS_ADVANCED_NOOWNER, Format, ARRAYSIZE(Format));
        Text = wcschr(Format, L'(');
        StringCchCopyW(None, ARRAYSIZE(None), Text ? Text : L"");
        Text = None;
    }
    SetWindowTextW(hOwner, Text);
    SendMessageW(hOwner, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, 0);

    /* Change follows the owner's name */
    GetWindowRect(hOwner, &rc);
    MapWindowPoints(HWND_DESKTOP, ad->hDlg, (LPPOINT)&rc, 2);
    hdc = GetDC(hOwner);
    Font = (HFONT)SendMessageW(hOwner, WM_GETFONT, 0, 0);
    OldFont = SelectObject(hdc, Font);
    if (!GetTextExtentPoint32W(hdc, Text, (INT)wcslen(Text), &Size))
        Size.cx = rc.right - rc.left;
    SelectObject(hdc, OldFont);
    ReleaseDC(hOwner, hdc);
    SetWindowPos(hOwner, NULL, 0, 0, Size.cx + 4, rc.bottom - rc.top,
                 SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    if (hLink != NULL)
    {
        SetWindowPos(hLink, NULL, rc.left + Size.cx + 12, rc.top,
                     0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
}

static BOOL
AdvOwnerRecurse(IN PADV_DIALOG ad)
{
    return IsWindowVisible(GetDlgItem(ad->hDlg, IDC_ADV_OWNERRECURSE)) &&
           IsDlgButtonChecked(ad->hDlg, IDC_ADV_OWNERRECURSE) == BST_CHECKED;
}

static BOOL
AdvResetTree(IN PADV_LIST l)
{
    return l->hPage != NULL &&
           IsWindowVisible(GetDlgItem(l->hPage, IDC_ADV_RESETTREE)) &&
           IsDlgButtonChecked(l->hPage, IDC_ADV_RESETTREE) == BST_CHECKED;
}

/* the list's entries can be changed */
static BOOL
AdvCanChange(IN PADV_LIST l)
{
    return l->Audit ? l->ad->CanAudit : l->ad->CanEdit;
}

static VOID
AdvUpdateButtons(IN PADV_LIST l)
{
    PADV_DIALOG ad = l->ad;
    HWND hPage = l->hPage;
    BOOL CanChange = AdvCanChange(l);
    INT Sel = AdvSelected(l);
    BOOL Inherited = (Sel >= 0) && (l->Entries[Sel].Ace->AceFlags & INHERITED_ACE);
    BOOL Editable = (Sel >= 0) && CanChange && !Inherited && AdvIsPlain(l->Entries[Sel].Ace);
    WCHAR Text[64];

    if (hPage == NULL)
        return;
    EnableWindow(GetDlgItem(hPage, IDC_ADV_ADD), CanChange);
    EnableWindow(GetDlgItem(hPage, IDC_ADV_REMOVE), Sel >= 0 && CanChange && !Inherited);

    /* Edit for the object's own entries, View for the rest, as on Windows */
    AdvLoadString(Editable || (Sel < 0 && CanChange && !l->Audit) ? IDS_ADV_EDIT : IDS_ADV_VIEW, Text, ARRAYSIZE(Text));
    SetDlgItemTextW(hPage, IDC_ADV_EDIT, Text);
    EnableWindow(GetDlgItem(hPage, IDC_ADV_EDIT), Sel >= 0 && AdvAceSid(l->Entries[Sel].Ace) != NULL);

    AdvLoadString(l->Protected ? IDS_ADV_ENABLE_INHERIT : IDS_ADV_DISABLE_INHERIT, Text, ARRAYSIZE(Text));
    SetDlgItemTextW(hPage, IDC_ADV_INHERITANCE, Text);
    EnableWindow(GetDlgItem(hPage, IDC_ADV_INHERITANCE), CanChange);

    EnableWindow(GetDlgItem(hPage, IDC_ADV_RESETTREE), CanChange);
    EnableWindow(GetDlgItem(ad->hDlg, IDC_ADV_APPLY),
                 (ad->CanEdit && (ad->Perm.Dirty || ad->OwnerDirty || AdvResetTree(&ad->Perm))) ||
                 (ad->ReadDenied && ad->OwnerDirty) ||
                 (ad->CanAudit && (ad->Audit.Dirty || AdvResetTree(&ad->Audit))));

    /* a button that just went grey (Apply after applying, Remove after removing) leaves no focus,
       and Esc and Tab would stop working: give it to the entry list */
    {
        HWND hFocus = GetFocus();
        if (IsWindowVisible(hPage) &&
            ((hFocus == NULL && GetActiveWindow() == ad->hDlg) ||
             (hFocus != NULL && !IsWindowEnabled(hFocus) && IsChild(ad->hDlg, hFocus))))
            SendMessageW(ad->hDlg, WM_NEXTDLGCTL, (WPARAM)GetDlgItem(hPage, IDC_ADV_LIST), TRUE);
    }
}

/* own deny, own allow (or own audit), inherited: the order Windows keeps; MAXDWORD when an entry does not fit */
static DWORD
AdvCollect(IN PADV_LIST l,
           IN PACL Acl OPTIONAL,
           IN INT Pass)
{
    DWORD Size = 0;
    ULONG i;

    for (i = 0; i < l->nEntries; i++)
    {
        PACE_HEADER Ace = l->Entries[i].Ace;
        BOOL Inherited = (Ace->AceFlags & INHERITED_ACE) != 0;
        BOOL Deny = AdvIsDeny(Ace);

        if ((Pass == 0 && !Inherited && Deny) ||
            (Pass == 1 && !Inherited && !Deny) ||
            (Pass == 2 && Inherited))
        {
            Size += Ace->AceSize;
            if (Acl != NULL && !AddAce(Acl, Acl->AclRevision, MAXDWORD, Ace, Ace->AceSize))
                return MAXDWORD;
        }
    }
    return Size;
}

static VOID
AdvReportError(IN HWND hWnd,
               IN UINT FormatId,
               IN HRESULT hRet)
{
    LPWSTR Reason = NULL, Text;

    /* the user stopped it on the object's own error dialog: nothing more to say */
    if (hRet == HRESULT_FROM_WIN32(ERROR_CANCELLED))
        return;

    FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                   NULL,
                   (HRESULT_FACILITY(hRet) == FACILITY_WIN32) ? HRESULT_CODE(hRet) : (DWORD)hRet,
                   0,
                   (LPWSTR)&Reason,
                   0,
                   NULL);
    if (LoadAndFormatString(hDllInstance, FormatId, &Text, Reason ? Reason : L""))
    {
        MessageBoxW(hWnd, Text, NULL, MB_ICONERROR);
        LocalFree((HLOCAL)Text);
    }
    if (Reason != NULL)
        LocalFree((HLOCAL)Reason);
}

/* the children lose their own entries: ask first, as Windows does, before anything is written */
static BOOL
AdvConfirmReset(IN PADV_LIST l)
{
    PADV_DIALOG ad = l->ad;
    LPCWSTR Name = ad->sp->ObjectInfo.pszObjectName ? ad->sp->ObjectInfo.pszObjectName : L"";
    LPCWSTR Leaf = wcsrchr(Name, L'\\');
    LPWSTR Text;
    WCHAR Title[128];
    INT Answer = IDNO;

    Leaf = (Leaf != NULL && Leaf[1] != L'\0') ? Leaf + 1 : Name;
    if (LoadAndFormatString(hDllInstance, l->Audit ? IDS_ADV_AUDIT_RESET_CONFIRM : IDS_ADV_RESET_CONFIRM, &Text, Leaf))
    {
        AdvLoadString(IDS_ADV_SECURITY_TITLE, Title, ARRAYSIZE(Title));
        Answer = MessageBoxW(ad->hDlg, Text, Title, MB_ICONWARNING | MB_YESNO);
        LocalFree((HLOCAL)Text);
    }
    return Answer == IDYES;
}

/* the list's new ACL, built before anything is written so a failure here changes nothing */
static BOOL
AdvBuildAcl(IN PADV_LIST l,
            OUT PACL *Result)
{
    HWND hDlg = l->ad->hDlg;
    DWORD AclSize = sizeof(ACL);
    HRESULT hRet;
    PACL Acl;
    INT Pass;

    *Result = NULL;
    for (Pass = 0; Pass < 3; Pass++)
        AclSize += AdvCollect(l, NULL, Pass);

    if (!AclFitsOrReport(hDlg, AclSize, l->nEntries))
        return FALSE;

    Acl = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, AclSize);
    if (Acl == NULL)
    {
        AdvReportError(hDlg, IDS_APPLY_FAILED, E_OUTOFMEMORY);
        return FALSE;
    }
    if (!InitializeAcl(Acl, AclSize, ACL_REVISION_DS))
    {
        hRet = HRESULT_FROM_WIN32(GetLastError());
        HeapFree(GetProcessHeap(), 0, Acl);
        AdvReportError(hDlg, IDS_APPLY_FAILED, hRet);
        return FALSE;
    }
    for (Pass = 0; Pass < 3; Pass++)
    {
        if (AdvCollect(l, Acl, Pass) == MAXDWORD)
        {
            hRet = HRESULT_FROM_WIN32(GetLastError());
            HeapFree(GetProcessHeap(), 0, Acl);
            AdvReportError(hDlg, IDS_APPLY_FAILED, FAILED(hRet) ? hRet : E_FAIL);
            return FALSE;
        }
    }
    *Result = Acl;
    return TRUE;
}

/* writes one list's ACL (taking Acl over); SI_RESET_*_TREE asks the object to replace its children's entries too */
static BOOL
AdvWriteAcl(IN PADV_LIST l,
            IN PACL Acl,
            IN BOOL ResetTree)
{
    PADV_DIALOG ad = l->ad;
    SECURITY_DESCRIPTOR Sd;
    SECURITY_INFORMATION Info;
    HRESULT hRet;

    InitializeSecurityDescriptor(&Sd, SECURITY_DESCRIPTOR_REVISION);
    if (l->Audit)
    {
        SetSecurityDescriptorSacl(&Sd, TRUE, Acl, FALSE);
        SetSecurityDescriptorControl(&Sd,
                                     SE_SACL_PROTECTED | SE_SACL_AUTO_INHERIT_REQ,
                                     l->Protected ? SE_SACL_PROTECTED : SE_SACL_AUTO_INHERIT_REQ);
        Info = SACL_SECURITY_INFORMATION | (ResetTree ? SI_RESET_SACL_TREE : 0);
    }
    else
    {
        SetSecurityDescriptorDacl(&Sd, TRUE, Acl, FALSE);
        SetSecurityDescriptorControl(&Sd,
                                     SE_DACL_PROTECTED | SE_DACL_AUTO_INHERIT_REQ,
                                     l->Protected ? SE_DACL_PROTECTED : SE_DACL_AUTO_INHERIT_REQ);
        Info = DACL_SECURITY_INFORMATION | (ResetTree ? SI_RESET_DACL_TREE : 0);
    }
    hRet = ad->psi->lpVtbl->SetSecurity(ad->psi, Info, &Sd);
    HeapFree(GetProcessHeap(), 0, Acl);
    if (FAILED(hRet))
    {
        AdvReportError(ad->hDlg, IDS_APPLY_FAILED, hRet);
        return FALSE;
    }
    l->Dirty = FALSE;
    ad->Changed = TRUE;
    if (ResetTree)
        CheckDlgButton(l->hPage, IDC_ADV_RESETTREE, BST_UNCHECKED);
    return TRUE;
}

/* Apply: the owner, then the permissions, then the auditing entries; what the object holds afterwards is shown */
static BOOL
AdvApply(IN PADV_DIALOG ad)
{
    SECURITY_DESCRIPTOR Sd;
    HRESULT hRet;
    INT Sel = AdvSelected(&ad->Perm), AuditSel = AdvSelected(&ad->Audit);
    BOOL ResetDacl = AdvResetTree(&ad->Perm), ResetSacl = ad->CanAudit && AdvResetTree(&ad->Audit);
    PACL Dacl = NULL, Sacl = NULL;

    if ((ResetDacl && !AdvConfirmReset(&ad->Perm)) || (ResetSacl && !AdvConfirmReset(&ad->Audit)))
        return FALSE;

    if ((ad->Perm.Dirty || ResetDacl) && !AdvBuildAcl(&ad->Perm, &Dacl))
        return FALSE;
    if (ad->CanAudit && (ad->Audit.Dirty || ResetSacl) && !AdvBuildAcl(&ad->Audit, &Sacl))
    {
        if (Dacl != NULL)
            HeapFree(GetProcessHeap(), 0, Dacl);
        return FALSE;
    }

    if (ad->OwnerDirty && ad->Owner != NULL)
    {
        InitializeSecurityDescriptor(&Sd, SECURITY_DESCRIPTOR_REVISION);
        SetSecurityDescriptorOwner(&Sd, ad->Owner, FALSE);
        /* SI_OWNER_RECURSE: Replace owner on subcontainers and objects */
        hRet = ad->psi->lpVtbl->SetSecurity(ad->psi,
                                            OWNER_SECURITY_INFORMATION |
                                            (AdvOwnerRecurse(ad) ? SI_OWNER_RECURSE : 0),
                                            &Sd);
        if (FAILED(hRet))
        {
            if (Dacl != NULL)
                HeapFree(GetProcessHeap(), 0, Dacl);
            if (Sacl != NULL)
                HeapFree(GetProcessHeap(), 0, Sacl);
            AdvReportError(ad->hDlg, IDS_ADV_OWNER_FAILED, hRet);
            return FALSE;
        }
        ad->OwnerDirty = FALSE;
        ad->Changed = TRUE;
        CheckDlgButton(ad->hDlg, IDC_ADV_OWNERRECURSE, BST_UNCHECKED);
        ShowWindow(GetDlgItem(ad->hDlg, IDC_ADV_OWNERRECURSE), SW_HIDE);
    }

    if (Dacl != NULL && !AdvWriteAcl(&ad->Perm, Dacl, ResetDacl))
    {
        if (Sacl != NULL)
            HeapFree(GetProcessHeap(), 0, Sacl);
        return FALSE;
    }
    if (Sacl != NULL && !AdvWriteAcl(&ad->Audit, Sacl, ResetSacl))
        return FALSE;

    hRet = AdvLoad(ad);
    if (ad->ReadDenied)
    {
        if (FAILED(hRet))
        {
            /* the new owner is not us (or the object still refuses READ_CONTROL): Windows asks to reopen */
            AdvReportError(ad->hDlg, IDS_ADV_TAKEOWN_REOPEN, hRet);
            AdvUpdateButtons(&ad->Perm);
            return TRUE;
        }
        /* we own it now: the owner's implicit READ_CONTROL and WRITE_DAC make the permissions editable */
        ad->ReadDenied = FALSE;
        ad->CanEdit = !(ad->sp->ObjectInfo.dwFlags & SI_READONLY);
    }
    else if (FAILED(hRet))
    {
        /* written, but not readable any more (the owner or our own read access went away):
           a later Apply from the old list would overwrite what the object holds now */
        ad->CanEdit = FALSE;
        ad->Perm.Dirty = FALSE;
        ad->OwnerDirty = FALSE;
        ShowWindow(GetDlgItem(ad->hDlg, IDC_ADV_CHANGEOWNER), SW_HIDE);
        ShowWindow(GetDlgItem(ad->hDlg, IDC_ADV_OWNERRECURSE), SW_HIDE);
        AdvUpdateButtons(&ad->Perm);
        AdvReportError(ad->hDlg, IDS_ADV_RELOAD_FAILED, hRet);
        return TRUE;
    }
    if (ad->CanAudit && FAILED(AdvLoadAudit(ad)))
    {
        /* the same for the SACL: never write it again from a list that may be stale */
        ad->CanAudit = FALSE;
        ad->Audit.Dirty = FALSE;
    }
    AdvShowOwner(ad);
    AdvFillList(&ad->Perm, Sel);
    AdvFillList(&ad->Audit, AuditSel);
    return TRUE;
}

static VOID
AdvMarkDirty(IN PADV_LIST l)
{
    l->Dirty = TRUE;
    AdvUpdateButtons(l);
}

/* PERMISSION ENTRY ***********************************************************/

static BOOL
AdvEntryVisible(IN PENTRY_DIALOG ed,
                IN PSI_ACCESS Access)
{
    DWORD Wanted;

    if (ed->ShowAdvanced)
        Wanted = SI_ACCESS_SPECIFIC;
    else
        Wanted = SI_ACCESS_GENERAL | (ed->ad->Container ? SI_ACCESS_CONTAINER : 0);
    return (Access->dwFlags & Wanted) != 0 && Access->mask != 0;
}

/* every box shows whether the entry holds all of its rights */
static VOID
EntryRefreshChecks(IN PENTRY_DIALOG ed)
{
    INT i, Count = ListView_GetItemCount(ed->hPerms);
    ACCESS_MASK Covered = 0;
    INT Special = -1;

    ed->Filling = TRUE;
    for (i = 0; i < Count; i++)
    {
        LVITEMW li;

        ZeroMemory(&li, sizeof(li));
        li.mask = LVIF_PARAM;
        li.iItem = i;
        ListView_GetItem(ed->hPerms, &li);
        if (li.lParam < 0)
        {
            Special = i;
            continue;
        }
        else
        {
            ACCESS_MASK Mask = ed->ad->Access[li.lParam].mask;
            BOOL Held = (ed->Mask & Mask) == Mask;

            if (Held)
                Covered |= Mask;
            ListView_SetCheckState(ed->hPerms, i, Held);
        }
    }
    if (Special >= 0)
        ListView_SetCheckState(ed->hPerms, Special, (ed->Mask & ~Covered) != 0);
    ed->Filling = FALSE;
}

static VOID
EntryFillPermissions(IN PENTRY_DIALOG ed)
{
    WCHAR Buffer[256];
    LVITEMW li;
    ULONG i;
    INT Index = 0;

    (void)ListView_DeleteAllItems(ed->hPerms);
    ZeroMemory(&li, sizeof(li));
    li.mask = LVIF_TEXT | LVIF_PARAM;

    for (i = 0; i < ed->ad->nAccess; i++)
    {
        if (!AdvEntryVisible(ed, &ed->ad->Access[i]))
            continue;
        li.iItem = Index++;
        li.pszText = (LPWSTR)AdvAccessDisplayName(ed->ad, &ed->ad->Access[i], Buffer, ARRAYSIZE(Buffer));
        li.lParam = (LPARAM)i;
        ListView_InsertItem(ed->hPerms, &li);
    }

    /* rights none of the boxes covers show as Special permissions */
    if (!ed->ShowAdvanced)
    {
        li.iItem = Index++;
        li.pszText = AdvLoadString(IDS_ADV_SPECIAL_PERMS, Buffer, ARRAYSIZE(Buffer));
        li.lParam = -1;
        ListView_InsertItem(ed->hPerms, &li);
    }

    ListView_SetColumnWidth(ed->hPerms, 0, LVSCW_AUTOSIZE_USEHEADER);

    AdvLoadString(ed->ShowAdvanced ? IDS_ADV_ADVANCED_PERMS : IDS_ADV_BASIC_PERMS, Buffer, ARRAYSIZE(Buffer));
    SetDlgItemTextW(ed->hDlg, IDC_ENTRY_PERMLABEL, Buffer);
    AdvLoadString(ed->ShowAdvanced ? IDS_ADV_SHOW_BASIC : IDS_ADV_SHOW_ADVANCED, Buffer, ARRAYSIZE(Buffer));
    SetDlgItemTextW(ed->hDlg, IDC_ENTRY_SHOWMORE, Buffer);

    EntryRefreshChecks(ed);
}

/* a view only reads; a new entry waits for its principal, as on Windows */
static VOID
EntryUpdateOk(IN PENTRY_DIALOG ed)
{
    static const UINT Controls[] =
    {
        IDC_ENTRY_TYPE, IDC_ENTRY_APPLIES, IDC_ENTRY_PERMS, IDC_ENTRY_NOPROPAGATE, IDC_ENTRY_CLEARALL
    };
    BOOL Enable = !ed->ReadOnly && ed->Sid != NULL;
    ULONG i;

    for (i = 0; i < ARRAYSIZE(Controls); i++)
        EnableWindow(GetDlgItem(ed->hDlg, Controls[i]), Enable);
    EnableWindow(GetDlgItem(ed->hDlg, IDC_ENTRY_SELECT), !ed->ReadOnly);
    EnableWindow(GetDlgItem(ed->hDlg, IDOK), ed->ReadOnly || (ed->Sid != NULL && ed->Mask != 0));
}

static VOID
EntryShowPrincipal(IN PENTRY_DIALOG ed)
{
    if (ed->Name != NULL)
        SetDlgItemTextW(ed->hDlg, IDC_ENTRY_PRINCIPAL, ed->Name);
}

static BOOL
EntryPickedSid(IN IDsObjectPicker *pDsObjectPicker,
               IN HWND hwndParent OPTIONAL,
               IN PSID pSid,
               IN PVOID Context OPTIONAL)
{
    PENTRY_DIALOG ed = (PENTRY_DIALOG)Context;
    DWORD Length = GetLengthSid(pSid);
    PSID Copy = HeapAlloc(GetProcessHeap(), 0, Length);

    if (Copy != NULL)
    {
        CopySid(Length, Copy, pSid);
        if (ed->Sid != NULL)
            HeapFree(GetProcessHeap(), 0, ed->Sid);
        if (ed->Name != NULL)
            LocalFree((HLOCAL)ed->Name);
        ed->Sid = Copy;
        AdvLookupName(ed->ad, ed->Sid, &ed->Name, &ed->Image);
    }
    return FALSE; /* one principal per entry */
}

static VOID
EntrySelectPrincipal(IN PENTRY_DIALOG ed)
{
    IDsObjectPicker *Picker = NULL;

    if (SUCCEEDED(InitializeObjectPicker(ed->ad->sp->ServerName, &ed->ad->sp->ObjectInfo, &Picker)))
    {
        InvokeObjectPickerDialog(Picker, ed->hDlg, EntryPickedSid, ed);
        FreeObjectPicker(Picker);
    }
    EntryShowPrincipal(ed);
    EntryUpdateOk(ed);
}

static BOOL
EntryBuildAce(IN PENTRY_DIALOG ed)
{
    DWORD SidLength = GetLengthSid(ed->Sid);
    WORD AceSize = (WORD)(FIELD_OFFSET(ACCESS_ALLOWED_ACE, SidStart) + SidLength);
    PACCESS_ALLOWED_ACE Ace = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, AceSize);

    if (Ace == NULL)
        return FALSE;
    /* an audit entry has the same layout as an allow entry */
    if (ed->List->Audit)
    {
        Ace->Header.AceType = SYSTEM_AUDIT_ACE_TYPE;
        Ace->Header.AceFlags = ed->Flags | ed->AuditFlags;
    }
    else
    {
        Ace->Header.AceType = ed->Deny ? ACCESS_DENIED_ACE_TYPE : ACCESS_ALLOWED_ACE_TYPE;
        Ace->Header.AceFlags = ed->Flags;
    }
    Ace->Header.AceSize = AceSize;
    Ace->Mask = ed->Mask;
    CopySid(SidLength, (PSID)&Ace->SidStart, ed->Sid);
    ed->Result = &Ace->Header;
    return TRUE;
}

static INT_PTR CALLBACK
EntryDlgProc(IN HWND hDlg,
             IN UINT uMsg,
             IN WPARAM wParam,
             IN LPARAM lParam)
{
    PENTRY_DIALOG ed = (PENTRY_DIALOG)GetWindowLongPtrW(hDlg, DWLP_USER);

    switch (uMsg)
    {
        case WM_INITDIALOG:
        {
            WCHAR Buffer[256];
            HWND hType, hApplies;
            LVCOLUMNW lvc;
            LPWSTR Caption = NULL;
            LPCWSTR Name, Leaf;
            ULONG i, n;

            ed = (PENTRY_DIALOG)lParam;
            ed->hDlg = hDlg;
            ed->hPerms = GetDlgItem(hDlg, IDC_ENTRY_PERMS);
            SetWindowLongPtrW(hDlg, DWLP_USER, (LONG_PTR)ed);

            /* "Permission Entry for Public": the leaf of a path */
            Name = ed->ad->sp->ObjectInfo.pszObjectName ? ed->ad->sp->ObjectInfo.pszObjectName : L"";
            Leaf = wcsrchr(Name, L'\\');
            Leaf = (Leaf != NULL && Leaf[1] != L'\0') ? Leaf + 1 : Name;
            if (LoadAndFormatString(hDllInstance,
                                    ed->List->Audit ? IDS_ADV_AUDIT_ENTRY_CAPTION : IDS_ADV_ENTRY_CAPTION,
                                    &Caption, Leaf))
            {
                SetWindowTextW(hDlg, Caption);
                LocalFree((HLOCAL)Caption);
            }

            EntryShowPrincipal(ed);

            hType = GetDlgItem(hDlg, IDC_ENTRY_TYPE);
            if (ed->List->Audit)
            {
                /* the order of the box: Success, Fail, All */
                SendMessageW(hType, CB_ADDSTRING, 0, (LPARAM)AdvLoadString(IDS_ADV_AUDIT_SUCCESS, Buffer, ARRAYSIZE(Buffer)));
                SendMessageW(hType, CB_ADDSTRING, 0, (LPARAM)AdvLoadString(IDS_ADV_AUDIT_FAIL, Buffer, ARRAYSIZE(Buffer)));
                SendMessageW(hType, CB_ADDSTRING, 0, (LPARAM)AdvLoadString(IDS_ADV_AUDIT_ALL, Buffer, ARRAYSIZE(Buffer)));
                SendMessageW(hType, CB_SETCURSEL,
                             ed->AuditFlags == SUCCESSFUL_ACCESS_ACE_FLAG ? 0 :
                             ed->AuditFlags == FAILED_ACCESS_ACE_FLAG ? 1 : 2, 0);
                SetDlgItemTextW(hDlg, IDC_ENTRY_NOPROPAGATE,
                                AdvLoadString(IDS_ADV_AUDIT_NOPROPAGATE, Buffer, ARRAYSIZE(Buffer)));
            }
            else
            {
                SendMessageW(hType, CB_ADDSTRING, 0, (LPARAM)AdvLoadString(IDS_ADVANCED_ALLOW, Buffer, ARRAYSIZE(Buffer)));
                SendMessageW(hType, CB_ADDSTRING, 0, (LPARAM)AdvLoadString(IDS_ADVANCED_DENY, Buffer, ARRAYSIZE(Buffer)));
                SendMessageW(hType, CB_SETCURSEL, ed->Deny ? 1 : 0, 0);
            }

            hApplies = GetDlgItem(hDlg, IDC_ENTRY_APPLIES);
            n = AdvScopeCount(ed->ad);
            if (n == 0)
            {
                ShowWindow(hApplies, SW_HIDE);
                ShowWindow(GetDlgItem(hDlg, IDC_ENTRY_APPLIESLABEL), SW_HIDE);
                ShowWindow(GetDlgItem(hDlg, IDC_ENTRY_NOPROPAGATE), SW_HIDE);
            }
            else
            {
                for (i = 0; i < n; i++)
                {
                    AdvScopeName(ed->ad, i, Buffer, ARRAYSIZE(Buffer));
                    SendMessageW(hApplies, CB_ADDSTRING, 0, (LPARAM)Buffer);
                }
                SendMessageW(hApplies, CB_SETCURSEL, (WPARAM)AdvFindScope(ed->ad, ed->Flags), 0);
                CheckDlgButton(hDlg, IDC_ENTRY_NOPROPAGATE,
                               (ed->Flags & NO_PROPAGATE_INHERIT_ACE) ? BST_CHECKED : BST_UNCHECKED);
            }

            (void)ListView_SetExtendedListViewStyleEx(ed->hPerms,
                                                      LVS_EX_CHECKBOXES | LVS_EX_FULLROWSELECT,
                                                      LVS_EX_CHECKBOXES | LVS_EX_FULLROWSELECT);
            ZeroMemory(&lvc, sizeof(lvc));
            lvc.mask = LVCF_WIDTH;
            lvc.cx = 200;
            ListView_InsertColumn(ed->hPerms, 0, &lvc);
            EntryFillPermissions(ed);

            if (ed->ReadOnly)
            {
                RECT rc;

                /* a view has Close where OK and Cancel were */
                GetWindowRect(GetDlgItem(hDlg, IDCANCEL), &rc);
                MapWindowPoints(HWND_DESKTOP, hDlg, (LPPOINT)&rc, 2);
                ShowWindow(GetDlgItem(hDlg, IDCANCEL), SW_HIDE);
                SetWindowPos(GetDlgItem(hDlg, IDOK), NULL, rc.left, rc.top, 0, 0,
                             SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
                SetDlgItemTextW(hDlg, IDOK, AdvLoadString(IDS_ADV_CLOSE, Buffer, ARRAYSIZE(Buffer)));
            }
            EntryUpdateOk(ed);
            return TRUE;
        }

        case WM_NOTIFY:
        {
            LPNMHDR Hdr = (LPNMHDR)lParam;

            if (ed == NULL)
                break;

            if (Hdr->idFrom == IDC_ENTRY_PERMS && Hdr->code == LVN_ITEMCHANGED && !ed->Filling)
            {
                LPNMLISTVIEW Change = (LPNMLISTVIEW)lParam;

                if ((Change->uChanged & LVIF_STATE) &&
                    ((Change->uNewState ^ Change->uOldState) & LVIS_STATEIMAGEMASK) &&
                    (Change->uOldState & LVIS_STATEIMAGEMASK) != 0)
                {
                    BOOL Checked = ((Change->uNewState & LVIS_STATEIMAGEMASK) >> 12) == 2;

                    if (!ed->ReadOnly && Change->lParam >= 0)
                    {
                        ACCESS_MASK Mask = ed->ad->Access[Change->lParam].mask;

                        if (Checked)
                            ed->Mask |= Mask;
                        else
                            ed->Mask &= ~Mask;
                    }
                    /* Special permissions follows the others; a view keeps every box */
                    PostMessageW(hDlg, WM_APP, 0, 0);
                }
                return TRUE;
            }

            if ((Hdr->idFrom == IDC_ENTRY_SELECT || Hdr->idFrom == IDC_ENTRY_SHOWMORE) &&
                (Hdr->code == NM_CLICK || Hdr->code == NM_RETURN))
            {
                if (Hdr->idFrom == IDC_ENTRY_SELECT)
                {
                    if (!ed->ReadOnly)
                        EntrySelectPrincipal(ed);
                }
                else
                {
                    ed->ShowAdvanced = !ed->ShowAdvanced;
                    EntryFillPermissions(ed);
                }
                return TRUE;
            }
            break;
        }

        case WM_APP:
            if (ed != NULL)
            {
                EntryRefreshChecks(ed);
                EntryUpdateOk(ed);
            }
            return TRUE;

        case WM_COMMAND:
            if (ed == NULL)
                break;
            switch (LOWORD(wParam))
            {
                case IDC_ENTRY_CLEARALL:
                    ed->Mask = 0;
                    EntryRefreshChecks(ed);
                    EntryUpdateOk(ed);
                    return TRUE;

                case IDOK:
                    if (!ed->ReadOnly)
                    {
                        INT Scope = (INT)SendDlgItemMessageW(hDlg, IDC_ENTRY_APPLIES, CB_GETCURSEL, 0, 0);

                        LRESULT Type = SendDlgItemMessageW(hDlg, IDC_ENTRY_TYPE, CB_GETCURSEL, 0, 0);

                        if (ed->List->Audit)
                            ed->AuditFlags = Type == 0 ? SUCCESSFUL_ACCESS_ACE_FLAG :
                                             Type == 1 ? FAILED_ACCESS_ACE_FLAG : AUDIT_FLAGS;
                        else
                            ed->Deny = Type == 1;
                        if (AdvScopeCount(ed->ad) != 0)
                        {
                            ed->Flags &= ~NO_PROPAGATE_INHERIT_ACE;
                            if (Scope >= 0)
                            {
                                ed->Flags &= ~SCOPE_FLAGS;
                                ed->Flags |= AdvScopeFlags(ed->ad, (ULONG)Scope);
                            }
                            if ((ed->Flags & (CONTAINER_INHERIT_ACE | OBJECT_INHERIT_ACE)) &&
                                IsDlgButtonChecked(hDlg, IDC_ENTRY_NOPROPAGATE) == BST_CHECKED)
                            {
                                ed->Flags |= NO_PROPAGATE_INHERIT_ACE;
                            }
                        }
                        if (ed->Sid == NULL || ed->Mask == 0 || !EntryBuildAce(ed))
                            return TRUE;
                    }
                    EndDialog(hDlg, IDOK);
                    return TRUE;

                case IDCANCEL:
                    EndDialog(hDlg, IDCANCEL);
                    return TRUE;
            }
            break;
    }
    return FALSE;
}

/* Add (Entry NULL), Edit or View one entry; TRUE when the entry changed */
static BOOL
AdvEditEntry(IN PADV_LIST l,
             IN INT Index)
{
    PADV_DIALOG ad = l->ad;
    ENTRY_DIALOG ed;
    BOOL Changed = FALSE;
    PSID OldSid = NULL;
    BOOL OldDeny = FALSE;
    UCHAR OldAudit = 0;
    UCHAR OldFlags = 0;
    ACCESS_MASK OldMask = 0;

    ZeroMemory(&ed, sizeof(ed));
    ed.ad = ad;
    ed.List = l;

    if (Index >= 0)
    {
        PADV_ENTRY Entry = &l->Entries[Index];
        PSID Sid = AdvAceSid(Entry->Ace);
        DWORD Length;

        if (Sid == NULL)
            return FALSE;
        Length = GetLengthSid(Sid);
        ed.Sid = HeapAlloc(GetProcessHeap(), 0, Length);
        if (ed.Sid == NULL)
            return FALSE;
        CopySid(Length, ed.Sid, Sid);
        if (Entry->Name != NULL)
        {
            SIZE_T Size = (wcslen(Entry->Name) + 1) * sizeof(WCHAR);

            ed.Name = (LPWSTR)LocalAlloc(LMEM_FIXED, Size);
            if (ed.Name != NULL)
                CopyMemory(ed.Name, Entry->Name, Size);
        }
        ed.Image = Entry->Image;
        ed.Deny = AdvIsDeny(Entry->Ace);
        ed.AuditFlags = Entry->Ace->AceFlags & AUDIT_FLAGS;
        ed.Flags = Entry->Ace->AceFlags & (SCOPE_FLAGS | NO_PROPAGATE_INHERIT_ACE);
        ed.Mask = AdvMappedMask(ad, Entry->Ace);
        ed.ReadOnly = !AdvCanChange(l) || (Entry->Ace->AceFlags & INHERITED_ACE) || !AdvIsPlain(Entry->Ace);
        OldSid = Sid;
        OldDeny = ed.Deny;
        OldAudit = ed.AuditFlags;
        OldFlags = ed.Flags;
        OldMask = ed.Mask;
    }
    else
    {
        UCHAR Flags = 0;

        ed.Flags = AdvDefaultScope(ad);
        ed.Mask = ad->sp->DefaultAccess.mask;
        ed.AuditFlags = SUCCESSFUL_ACCESS_ACE_FLAG;
        ad->psi->lpVtbl->MapGeneric(ad->psi, NULL, &Flags, &ed.Mask);
    }

    if (DialogBoxParamW(hDllInstance, MAKEINTRESOURCEW(IDD_ADV_ENTRY), ad->hDlg,
                        EntryDlgProc, (LPARAM)&ed) == IDOK &&
        !ed.ReadOnly && ed.Result != NULL)
    {
        if (Index >= 0 &&
            ed.Deny == OldDeny && ed.AuditFlags == OldAudit && ed.Flags == OldFlags && ed.Mask == OldMask &&
            ed.Sid != NULL && OldSid != NULL && EqualSid(ed.Sid, OldSid))
        {
            /* OK with nothing changed keeps the entry as it is (generic rights stay generic) */
            HeapFree(GetProcessHeap(), 0, ed.Result);
        }
        else if (Index >= 0)
        {
            PADV_ENTRY Entry = &l->Entries[Index];

            AdvFreeEntry(Entry);
            Entry->Ace = ed.Result;
            Entry->Name = ed.Name;
            Entry->Image = ed.Image;
            ed.Name = NULL;
            Changed = TRUE;
        }
        else if (AdvAddEntry(l, ed.Result) != NULL)
        {
            Changed = TRUE;
        }
        ed.Result = NULL;
    }

    if (ed.Result != NULL)
        HeapFree(GetProcessHeap(), 0, ed.Result);
    if (ed.Sid != NULL)
        HeapFree(GetProcessHeap(), 0, ed.Sid);
    if (ed.Name != NULL)
        LocalFree((HLOCAL)ed.Name);
    return Changed;
}

/* INHERITANCE ****************************************************************/

static INT_PTR CALLBACK
BlockDlgProc(IN HWND hDlg,
             IN UINT uMsg,
             IN WPARAM wParam,
             IN LPARAM lParam)
{
    switch (uMsg)
    {
        case WM_INITDIALOG:
            SendDlgItemMessageW(hDlg, IDC_BLOCK_ICON, STM_SETICON,
                                (WPARAM)LoadIconW(NULL, (LPCWSTR)IDI_WARNING), 0);
            return TRUE;

        case WM_COMMAND:
            switch (LOWORD(wParam))
            {
                case IDC_BLOCK_CONVERT:
                case IDC_BLOCK_REMOVE:
                case IDCANCEL:
                    EndDialog(hDlg, LOWORD(wParam));
                    return TRUE;
            }
            break;
    }
    return FALSE;
}

static VOID
AdvToggleInheritance(IN PADV_LIST l)
{
    if (!l->Protected)
    {
        INT_PTR Choice = DialogBoxParamW(hDllInstance,
                                         MAKEINTRESOURCEW(l->Audit ? IDD_ADV_AUDIT_BLOCK : IDD_ADV_BLOCK),
                                         l->ad->hDlg, BlockDlgProc, 0);
        ULONG i, Kept = 0;

        if (Choice != IDC_BLOCK_CONVERT && Choice != IDC_BLOCK_REMOVE)
            return;

        for (i = 0; i < l->nEntries; i++)
        {
            PADV_ENTRY Entry = &l->Entries[i];

            if (Entry->Ace->AceFlags & INHERITED_ACE)
            {
                if (Choice == IDC_BLOCK_REMOVE)
                {
                    AdvFreeEntry(Entry);
                    continue;
                }
                /* the inherited entries become the object's own */
                Entry->Ace->AceFlags &= ~INHERITED_ACE;
                if (Entry->From != NULL)
                {
                    LocalFree((HLOCAL)Entry->From);
                    Entry->From = NULL;
                }
            }
            if (Kept != i)
            {
                l->Entries[Kept] = *Entry;
                ZeroMemory(Entry, sizeof(*Entry));
            }
            Kept++;
        }
        l->nEntries = Kept;
        l->Protected = TRUE;
    }
    else
    {
        /* the parent's entries come back when the change is applied */
        l->Protected = FALSE;
    }

    AdvMarkDirty(l);
    AdvFillList(l, AdvSelected(l));
}

/* PAGES **********************************************************************/

static VOID
AdvSetColumns(IN PADV_LIST l)
{
    static const UINT Titles[] =
    {
        IDS_ADV_COL_PRINCIPAL, IDS_ADV_COL_TYPE, IDS_ADV_COL_ACCESS, IDS_ADV_COL_FROM, IDS_ADV_COL_APPLIES
    };
    /* shares of the width, as Windows 11 lays them out */
    static const INT Shares[] = { 30, 9, 21, 20, 30 };
    WCHAR Text[64];
    LVCOLUMNW lvc;
    RECT rc;
    INT i, Count = l->ad->Container ? 5 : 4, Total = 0, Width;

    GetClientRect(l->hList, &rc);
    Width = rc.right - rc.left - GetSystemMetrics(SM_CXVSCROLL);
    for (i = 0; i < Count; i++)
        Total += Shares[i];

    ZeroMemory(&lvc, sizeof(lvc));
    lvc.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_FMT;
    lvc.fmt = LVCFMT_LEFT;
    for (i = 0; i < Count; i++)
    {
        lvc.pszText = AdvLoadString(Titles[i], Text, ARRAYSIZE(Text));
        lvc.cx = Width * Shares[i] / Total;
        ListView_InsertColumn(l->hList, i, &lvc);
    }
}

/* the Permissions and the Auditing pages: one entry list each (lParam is its ADV_LIST) */
static INT_PTR CALLBACK
AclPageProc(IN HWND hDlg,
            IN UINT uMsg,
            IN WPARAM wParam,
            IN LPARAM lParam)
{
    PADV_LIST l = (PADV_LIST)GetWindowLongPtrW(hDlg, DWLP_USER);

    switch (uMsg)
    {
        case WM_INITDIALOG:
        {
            PADV_DIALOG ad;
            DWORD Flags;

            l = (PADV_LIST)lParam;
            ad = l->ad;
            Flags = ad->sp->ObjectInfo.dwFlags;
            SetWindowLongPtrW(hDlg, DWLP_USER, (LONG_PTR)l);
            l->hPage = hDlg;
            ad->hPages[l->Audit ? ADV_PAGE_AUDITING : ADV_PAGE_PERMISSIONS] = hDlg;
            EnableThemeDialogTexture(hDlg, ETDT_ENABLETAB);
            l->hList = GetDlgItem(hDlg, IDC_ADV_LIST);
            (void)ListView_SetExtendedListViewStyleEx(l->hList,
                                                      LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER,
                                                      LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
            if (ad->hImages != NULL)
                (void)ListView_SetImageList(l->hList, ad->hImages, LVSIL_SMALL);
            AdvSetColumns(l);

            /* replacing the children's entries is offered when the object can do it */
            if (!ad->Container || !(Flags & (l->Audit ? SI_RESET_SACL_TREE : SI_RESET_DACL_TREE)))
                ShowWindow(GetDlgItem(hDlg, IDC_ADV_RESETTREE), SW_HIDE);
            if (Flags & SI_NO_ACL_PROTECT)
                ShowWindow(GetDlgItem(hDlg, IDC_ADV_INHERITANCE), SW_HIDE);
            return TRUE;
        }

        case WM_NOTIFY:
        {
            LPNMHDR Hdr = (LPNMHDR)lParam;

            if (l != NULL && Hdr->hwndFrom == l->hList)
            {
                if (Hdr->code == LVN_ITEMCHANGED)
                {
                    AdvUpdateButtons(l);
                }
                else if (Hdr->code == LVN_GETEMPTYMARKUP && l->ad->ReadDenied)
                {
                    NMLVEMPTYMARKUP *Markup = (NMLVEMPTYMARKUP *)lParam;

                    AdvLoadString(IDS_READ_DENIED, Markup->szMarkup, ARRAYSIZE(Markup->szMarkup));
                    Markup->dwFlags = 0;
                    SetWindowLongPtr(hDlg, DWLP_MSGRESULT, TRUE);
                    return TRUE;
                }
                else if (Hdr->code == NM_DBLCLK && AdvSelected(l) >= 0)
                {
                    SendMessageW(hDlg, WM_COMMAND, MAKEWPARAM(IDC_ADV_EDIT, BN_CLICKED), 0);
                }
            }
            break;
        }

        case WM_COMMAND:
            if (l == NULL)
                break;
            switch (LOWORD(wParam))
            {
                case IDC_ADV_ADD:
                    if (AdvEditEntry(l, -1))
                    {
                        AdvMarkDirty(l);
                        AdvFillList(l, (INT)l->nEntries - 1);
                    }
                    return TRUE;

                case IDC_ADV_EDIT:
                {
                    INT Sel = AdvSelected(l);

                    if (Sel >= 0 && AdvEditEntry(l, Sel))
                    {
                        AdvMarkDirty(l);
                        AdvFillList(l, Sel);
                    }
                    return TRUE;
                }

                case IDC_ADV_REMOVE:
                {
                    INT Sel = AdvSelected(l);

                    if (Sel >= 0 && (l->Entries[Sel].Ace->AceFlags & INHERITED_ACE))
                    {
                        LPWSTR Text;

                        /* inherited entries stay with the parent */
                        if (LoadAndFormatString(hDllInstance, IDS_CANT_REMOVE_INHERITED, &Text,
                                                l->Entries[Sel].Name ? l->Entries[Sel].Name : L""))
                        {
                            MessageBoxW(hDlg, Text, NULL, MB_ICONWARNING);
                            LocalFree((HLOCAL)Text);
                        }
                    }
                    else if (Sel >= 0)
                    {
                        AdvFreeEntry(&l->Entries[Sel]);
                        MoveMemory(&l->Entries[Sel], &l->Entries[Sel + 1],
                                   (l->nEntries - Sel - 1) * sizeof(ADV_ENTRY));
                        l->nEntries--;
                        ZeroMemory(&l->Entries[l->nEntries], sizeof(ADV_ENTRY));
                        AdvMarkDirty(l);
                        AdvFillList(l, Sel);
                    }
                    return TRUE;
                }

                case IDC_ADV_INHERITANCE:
                    AdvToggleInheritance(l);
                    return TRUE;

                case IDC_ADV_RESETTREE:
                    AdvUpdateButtons(l);
                    return TRUE;
            }
            break;
    }
    return FALSE;
}

static INT_PTR CALLBACK
StubPageProc(IN HWND hDlg,
             IN UINT uMsg,
             IN WPARAM wParam,
             IN LPARAM lParam)
{
    if (uMsg == WM_INITDIALOG)
    {
        WCHAR Text[512];

        EnableThemeDialogTexture(hDlg, ETDT_ENABLETAB);
        SetDlgItemTextW(hDlg, IDC_ADV_STUBTEXT, AdvLoadString((UINT)lParam, Text, ARRAYSIZE(Text)));
        return TRUE;
    }
    return FALSE;
}

/* EFFECTIVE ACCESS ***********************************************************/

static HIMAGELIST
EffCreateMarks(VOID)
{
    HIMAGELIST hImages = ImageList_Create(16, 16, ILC_COLOR32 | ILC_MASK, 2, 0);
    HDC hdcScreen, hdc;
    HBITMAP hbm, hbmOld;
    HPEN hPen, hPenOld;
    HBRUSH hBack;
    RECT rc = { 0, 0, 32, 16 };

    if (hImages == NULL)
        return NULL;
    hdcScreen = GetDC(NULL);
    hdc = CreateCompatibleDC(hdcScreen);
    hbm = CreateCompatibleBitmap(hdcScreen, 32, 16);
    ReleaseDC(NULL, hdcScreen);
    if (hdc == NULL || hbm == NULL)
    {
        if (hdc != NULL)
            DeleteDC(hdc);
        if (hbm != NULL)
            DeleteObject(hbm);
        return hImages;
    }
    hbmOld = SelectObject(hdc, hbm);
    hBack = CreateSolidBrush(RGB(255, 0, 255));
    FillRect(hdc, &rc, hBack);
    DeleteObject(hBack);

    hPen = CreatePen(PS_SOLID, 2, RGB(16, 124, 16));
    hPenOld = SelectObject(hdc, hPen);
    MoveToEx(hdc, 3, 8, NULL);
    LineTo(hdc, 6, 12);
    LineTo(hdc, 13, 3);
    SelectObject(hdc, hPenOld);
    DeleteObject(hPen);

    hPen = CreatePen(PS_SOLID, 3, RGB(208, 32, 32));
    hPenOld = SelectObject(hdc, hPen);
    MoveToEx(hdc, 16 + 4, 4, NULL);
    LineTo(hdc, 16 + 12, 12);
    MoveToEx(hdc, 16 + 12, 4, NULL);
    LineTo(hdc, 16 + 4, 12);
    SelectObject(hdc, hPenOld);
    DeleteObject(hPen);

    SelectObject(hdc, hbmOld);
    DeleteDC(hdc);
    ImageList_AddMasked(hImages, hbm, RGB(255, 0, 255));
    DeleteObject(hbm);
    return hImages;
}

static VOID
EffShowPrincipal(IN PADV_DIALOG ad,
                 IN HWND hDlg)
{
    HWND hName = GetDlgItem(hDlg, IDC_EFF_NAME), hLink = GetDlgItem(hDlg, IDC_EFF_SELECT);
    LPCWSTR Name = ad->EffName != NULL ? ad->EffName : L"";
    RECT rcName, rcLink;
    SIZE Size = { 0, 0 };
    HDC hdc;
    HFONT hOld;
    INT Gap = 0;

    SetWindowTextW(hName, Name);
    GetWindowRect(hName, &rcName);
    GetWindowRect(hLink, &rcLink);
    MapWindowPoints(HWND_DESKTOP, hDlg, (LPPOINT)&rcName, 2);
    MapWindowPoints(HWND_DESKTOP, hDlg, (LPPOINT)&rcLink, 2);
    hdc = GetDC(hName);
    hOld = SelectObject(hdc, (HFONT)SendMessageW(hName, WM_GETFONT, 0, 0));
    if (Name[0] != L'\0')
    {
        GetTextExtentPoint32W(hdc, Name, (INT)wcslen(Name), &Size);
        Gap = MulDiv(12, GetDeviceCaps(hdc, LOGPIXELSX), 96);
    }
    SelectObject(hdc, hOld);
    ReleaseDC(hName, hdc);
    SetWindowPos(hName, NULL, 0, 0, Size.cx, rcName.bottom - rcName.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    SetWindowPos(hLink, NULL, rcName.left + Size.cx + Gap, rcLink.top, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    /* the name and the link moved over each other's old place: repaint the whole row */
    {
        RECT rcRow, rcPage;

        GetClientRect(hDlg, &rcPage);
        SetRect(&rcRow, rcName.left, min(rcName.top, rcLink.top), rcPage.right, max(rcName.bottom, rcLink.bottom));
        RedrawWindow(hDlg, &rcRow, NULL, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
    }
    EnableWindow(GetDlgItem(hDlg, IDC_EFF_VIEW), ad->EffSid != NULL);
}

static BOOL
EffPickedSid(IN IDsObjectPicker *pDsObjectPicker,
             IN HWND hwndParent OPTIONAL,
             IN PSID pSid,
             IN PVOID Context OPTIONAL)
{
    PADV_DIALOG ad = (PADV_DIALOG)Context;
    DWORD Length = GetLengthSid(pSid);
    PSID Copy = HeapAlloc(GetProcessHeap(), 0, Length);
    INT Image;

    if (Copy != NULL)
    {
        CopySid(Length, Copy, pSid);
        if (ad->EffSid != NULL)
            HeapFree(GetProcessHeap(), 0, ad->EffSid);
        if (ad->EffName != NULL)
            LocalFree((HLOCAL)ad->EffName);
        ad->EffSid = Copy;
        AdvLookupName(ad, ad->EffSid, &ad->EffName, &Image);
    }
    return FALSE;
}

static HRESULT
EffCheckSd(IN PADV_DIALOG ad,
           IN PSECURITY_DESCRIPTOR Sd,
           OUT ACCESS_MASK *Granted)
{
    AUTHZ_RESOURCE_MANAGER_HANDLE ResMan = NULL;
    AUTHZ_CLIENT_CONTEXT_HANDLE Ctx = NULL;
    AUTHZ_ACCESS_REQUEST Request;
    AUTHZ_ACCESS_REPLY Reply;
    DWORD Error = ERROR_SUCCESS;
    LUID ZeroLuid = { 0, 0 };
    HRESULT hr = S_OK;

    *Granted = 0;
    if (!AuthzInitializeResourceManager(AUTHZ_RM_FLAG_NO_AUDIT, NULL, NULL, NULL, NULL, &ResMan) ||
        !AuthzInitializeContextFromSid(0, ad->EffSid, ResMan, NULL, ZeroLuid, NULL, &Ctx))
    {
        hr = HRESULT_FROM_WIN32(GetLastError());
    }
    else
    {
        ZeroMemory(&Request, sizeof(Request));
        ZeroMemory(&Reply, sizeof(Reply));
        Request.DesiredAccess = MAXIMUM_ALLOWED;
        Reply.ResultListLength = 1;
        Reply.GrantedAccessMask = Granted;
        Reply.Error = &Error;
        if (!AuthzAccessCheck(0, Ctx, &Request, NULL, Sd, NULL, 0, &Reply, NULL))
            hr = HRESULT_FROM_WIN32(GetLastError());
        else if (Error != ERROR_SUCCESS)
            *Granted = 0;
    }

    if (Ctx != NULL)
        AuthzFreeContext(Ctx);
    if (ResMan != NULL)
        AuthzFreeResourceManager(ResMan);
    return hr;
}

static HRESULT
EffComputeGranted(IN PADV_DIALOG ad,
                  OUT ACCESS_MASK *Granted)
{
    PSECURITY_DESCRIPTOR Sd = NULL;
    HRESULT hr;

    *Granted = 0;
    hr = ad->psi->lpVtbl->GetSecurity(ad->psi,
                                      OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION |
                                      DACL_SECURITY_INFORMATION,
                                      &Sd, FALSE);
    if (FAILED(hr))
        return hr;
    hr = EffCheckSd(ad, Sd, Granted);
    LocalFree((HLOCAL)Sd);
    return hr;
}

#define EFF_MAX_LIMITS 8

/* One source that can limit access: the object itself or a secondary object (e.g. a share). */
typedef struct _EFF_LIMIT
{
    WCHAR Name[64];
    ACCESS_MASK Granted;
} EFF_LIMIT;

/* A provider's share SD: self-relative, every offset inside cbData. */
static BOOL
EffValidShareSd(IN PSECURITY_OBJECT Obj)
{
    return Obj->pData != NULL && Obj->cbData >= sizeof(SECURITY_DESCRIPTOR_RELATIVE) &&
           (((PISECURITY_DESCRIPTOR_RELATIVE)Obj->pData)->Control & SE_SELF_RELATIVE) &&
           RtlValidRelativeSecurityDescriptor(Obj->pData, Obj->cbData, 0);
}

/* what GetSecondarySecurity returned: the caller owns it and frees it with LocalFree */
static VOID
EffFreeObjects(IN PSECURITY_OBJECT Objects,
               IN ULONG Count)
{
    ULONG i;

    for (i = 0; i < Count; i++)
    {
        LocalFree(Objects[i].pwszName);
        if (Objects[i].cbData)
            LocalFree(Objects[i].pData);
        if (Objects[i].cbData2)
            LocalFree(Objects[i].pData2);
    }
    LocalFree(Objects);
}

/* The object's own limit first, then each share the provider reports through ISecurityInformation4.
   The caller owns what GetSecondarySecurity returns and frees it with LocalFree. */
static ULONG
EffCollectLimits(IN PADV_DIALOG ad,
                 IN ACCESS_MASK ObjectGranted,
                 OUT EFF_LIMIT *Limits)
{
    ISecurityInformation4 *psi4 = NULL;
    PSECURITY_OBJECT Objects = NULL;
    ULONG Count = 0, i, n = 1;

    AdvLoadString(IDS_EFF_LIMITED_OBJECT, Limits[0].Name, ARRAYSIZE(Limits[0].Name));
    Limits[0].Granted = ObjectGranted;

    if (FAILED(ad->psi->lpVtbl->QueryInterface(ad->psi, &IID_ISecurityInformation4, (PVOID *)&psi4)))
        return n;
    if (SUCCEEDED(psi4->lpVtbl->GetSecondarySecurity(psi4, &Objects, &Count)) && Objects != NULL)
    {
        for (i = 0; i < Count; i++)
        {
            PSECURITY_OBJECT Obj = &Objects[i];

            if (Obj->Id == SECURITY_OBJECT_ID_OBJECT_SD)
            {
                if (Obj->pwszName != NULL && Obj->pwszName[0] != L'\0')
                    StringCchCopyW(Limits[0].Name, ARRAYSIZE(Limits[0].Name), Obj->pwszName);
            }
            else if (Obj->Id == SECURITY_OBJECT_ID_SHARE && n < EFF_MAX_LIMITS && EffValidShareSd(Obj) &&
                     SUCCEEDED(EffCheckSd(ad, (PSECURITY_DESCRIPTOR)Obj->pData, &Limits[n].Granted)))
            {
                if (Obj->pwszName != NULL && Obj->pwszName[0] != L'\0')
                    StringCchCopyW(Limits[n].Name, ARRAYSIZE(Limits[n].Name), Obj->pwszName);
                else
                    AdvLoadString(IDS_EFF_LIMITED_SHARE, Limits[n].Name, ARRAYSIZE(Limits[n].Name));
                n++;
            }
        }
        EffFreeObjects(Objects, Count);
    }
    psi4->lpVtbl->Release(psi4);
    return n;
}

/* the Share tab shows the first valid share entry the provider reports */
static VOID
ShrLoad(IN PADV_DIALOG ad)
{
    ISecurityInformation4 *psi4 = NULL;
    PSECURITY_OBJECT Objects = NULL;
    ULONG Count = 0, i;

    if (FAILED(ad->psi->lpVtbl->QueryInterface(ad->psi, &IID_ISecurityInformation4, (PVOID *)&psi4)))
        return;
    if (SUCCEEDED(psi4->lpVtbl->GetSecondarySecurity(psi4, &Objects, &Count)) && Objects != NULL)
    {
        for (i = 0; i < Count && ad->ShareSd == NULL; i++)
        {
            if (Objects[i].Id == SECURITY_OBJECT_ID_SHARE && EffValidShareSd(&Objects[i]))
            {
                ad->ShareSd = LocalAlloc(LMEM_FIXED, Objects[i].cbData);
                if (ad->ShareSd != NULL)
                    CopyMemory(ad->ShareSd, Objects[i].pData, Objects[i].cbData);
            }
        }
        EffFreeObjects(Objects, Count);
    }
    psi4->lpVtbl->Release(psi4);
}

/* \\server\share of the object: its UNC root, or the one a mapped drive stands for */
static VOID
ShrLocation(IN PADV_DIALOG ad,
            OUT LPWSTR Buffer,
            IN SIZE_T Count)
{
    LPCWSTR Path = ad->sp->ObjectInfo.pszObjectName, p;
    WCHAR Unc[MAX_PATH];
    union
    {
        UNIVERSAL_NAME_INFOW Info;
        WCHAR Space[MAX_PATH + 16];
    } Universal;
    DWORD cbUniversal = sizeof(Universal);
    INT Separators = 0;

    Buffer[0] = L'\0';
    if (Path == NULL)
        return;
    if (_wcsnicmp(Path, L"\\\\?\\UNC\\", 8) == 0)
    {
        StringCchPrintfW(Unc, ARRAYSIZE(Unc), L"\\\\%s", Path + 8);
        Path = Unc;
    }
    else if (((Path[0] | 0x20) >= L'a' && (Path[0] | 0x20) <= L'z') && Path[1] == L':')
    {
        if (WNetGetUniversalNameW(Path, UNIVERSAL_NAME_INFO_LEVEL, &Universal, &cbUniversal) != NO_ERROR ||
            Universal.Info.lpUniversalName == NULL)
            return;
        StringCchCopyW(Unc, ARRAYSIZE(Unc), Universal.Info.lpUniversalName);
        Path = Unc;
    }
    if (Path[0] != L'\\' || Path[1] != L'\\')
        return;
    for (p = Path + 2; *p != L'\0'; p++)
    {
        if (*p == L'\\' && ++Separators == 2)
            break;
    }
    StringCchCopyNW(Buffer, Count, Path, p - Path);
}

/* the share rights by name, as the Share tab lists them */
static LPWSTR
ShrAccessText(IN ACCESS_MASK Mask,
              OUT LPWSTR Buffer,
              IN INT Count)
{
    UINT Id = IDS_ADV_SPECIAL;

    if ((Mask & GENERIC_ALL) || (Mask & FILE_ALL_ACCESS) == FILE_ALL_ACCESS)
        Id = IDS_SHR_FULL;
    else if (Mask == (FILE_GENERIC_READ | FILE_GENERIC_WRITE | FILE_GENERIC_EXECUTE | DELETE) ||
             Mask == (GENERIC_READ | GENERIC_WRITE | GENERIC_EXECUTE | DELETE))
        Id = IDS_SHR_CHANGE;
    else if (Mask == (FILE_GENERIC_READ | FILE_GENERIC_EXECUTE) || Mask == (GENERIC_READ | GENERIC_EXECUTE))
        Id = IDS_SHR_READ;
    return AdvLoadString(Id, Buffer, Count);
}

static VOID
ShrFill(IN PADV_DIALOG ad,
        IN HWND hList)
{
    static const UINT Titles[] = { IDS_ADV_COL_PRINCIPAL, IDS_ADV_COL_TYPE, IDS_ADV_COL_ACCESS };
    /* shares of the width, as Windows 11 lays them out */
    static const INT Shares[] = { 50, 10, 40 };
    BOOL Present = FALSE, Defaulted = FALSE;
    PACL Dacl = NULL;
    WCHAR Text[64];
    LVCOLUMNW lvc;
    LVITEMW li;
    RECT rc;
    INT i, Width, Row = 0;

    GetClientRect(hList, &rc);
    Width = rc.right - rc.left - GetSystemMetrics(SM_CXVSCROLL);
    ZeroMemory(&lvc, sizeof(lvc));
    lvc.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_FMT;
    lvc.fmt = LVCFMT_LEFT;
    for (i = 0; i < (INT)ARRAYSIZE(Titles); i++)
    {
        lvc.pszText = AdvLoadString(Titles[i], Text, ARRAYSIZE(Text));
        lvc.cx = Width * Shares[i] / 100;
        ListView_InsertColumn(hList, i, &lvc);
    }

    if (ad->ShareSd == NULL ||
        !GetSecurityDescriptorDacl(ad->ShareSd, &Present, &Dacl, &Defaulted) || !Present || Dacl == NULL)
        return;

    ZeroMemory(&li, sizeof(li));
    for (i = 0; i < (INT)Dacl->AceCount; i++)
    {
        PACE_HEADER Ace;
        LPWSTR Name = NULL;
        INT Image;

        if (!GetAce(Dacl, i, (PVOID *)&Ace) || !AdvIsPlain(Ace))
            continue;
        AdvLookupName(ad, AdvAceSid(Ace), &Name, &Image);
        li.mask = LVIF_TEXT | LVIF_IMAGE;
        li.iItem = Row;
        li.iSubItem = 0;
        li.iImage = Image;
        li.pszText = Name != NULL ? Name : L"";
        li.iItem = ListView_InsertItem(hList, &li);
        if (Name != NULL)
            LocalFree((HLOCAL)Name);
        if (li.iItem < 0)
            continue;
        ListView_SetItemText(hList, li.iItem, 1,
                             AdvLoadString(AdvIsDeny(Ace) ? IDS_ADVANCED_DENY : IDS_ADVANCED_ALLOW,
                                           Text, ARRAYSIZE(Text)));
        ListView_SetItemText(hList, li.iItem, 2,
                             ShrAccessText(((PACCESS_ALLOWED_ACE)Ace)->Mask, Text, ARRAYSIZE(Text)));
        Row++;
    }
}

/* Share: the share's permissions, read only; Windows changes them from the share itself */
static INT_PTR CALLBACK
SharePageProc(IN HWND hDlg,
              IN UINT uMsg,
              IN WPARAM wParam,
              IN LPARAM lParam)
{
    UNREFERENCED_PARAMETER(wParam);

    if (uMsg == WM_INITDIALOG)
    {
        PADV_DIALOG ad = (PADV_DIALOG)lParam;
        HWND hList = GetDlgItem(hDlg, IDC_SHR_LIST);
        WCHAR Location[MAX_PATH];

        SetWindowLongPtrW(hDlg, DWLP_USER, (LONG_PTR)ad);
        ad->hPages[ADV_PAGE_SHARE] = hDlg;
        EnableThemeDialogTexture(hDlg, ETDT_ENABLETAB);
        ShrLocation(ad, Location, ARRAYSIZE(Location));
        SetDlgItemTextW(hDlg, IDC_SHR_LOCATION, Location);
        (void)ListView_SetExtendedListViewStyleEx(hList, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER,
                                                  LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
        if (ad->hImages != NULL)
            (void)ListView_SetImageList(hList, ad->hImages, LVSIL_SMALL);
        ShrFill(ad, hList);
        return FALSE;
    }
    return FALSE;
}

/* a share path counts as remote even when the share is on this computer, as on Windows */
static BOOL
EffIsRemote(IN PADV_DIALOG ad)
{
    WCHAR Location[MAX_PATH], Local[MAX_COMPUTERNAME_LENGTH + 1];
    DWORD Size = ARRAYSIZE(Local);
    LPCWSTR Server = ad->sp->ObjectInfo.pszServerName;

    ShrLocation(ad, Location, ARRAYSIZE(Location));
    if (Location[0] != L'\0')
        return TRUE;
    if (Server == NULL || Server[0] == L'\0')
        return FALSE;
    while (*Server == L'\\')
        Server++;
    return !GetComputerNameW(Local, &Size) || _wcsicmp(Server, Local) != 0;
}

static VOID
EffDrawRemote(IN LPDRAWITEMSTRUCT dis)
{
    INT cx = GetSystemMetrics(SM_CXSMICON), cy = GetSystemMetrics(SM_CYSMICON), Pad = cx / 2;
    /* a system icon loads only as a shared one; DrawIconEx scales it to the small size */
    HICON hIcon = LoadIconW(NULL, (LPCWSTR)IDI_INFORMATION);
    HFONT hOld = SelectObject(dis->hDC, (HFONT)SendMessageW(dis->hwndItem, WM_GETFONT, 0, 0));
    RECT rc = dis->rcItem;
    WCHAR Text[512];

    FillRect(dis->hDC, &rc, GetSysColorBrush(COLOR_INFOBK));
    FrameRect(dis->hDC, &rc, GetSysColorBrush(COLOR_BTNSHADOW));
    if (hIcon != NULL)
    {
        DrawIconEx(dis->hDC, rc.left + Pad, rc.top + Pad, hIcon, cx, cy, 0, NULL, DI_NORMAL);
    }
    rc.left += 2 * Pad + cx;
    rc.right -= Pad;
    rc.top += Pad;
    SetBkMode(dis->hDC, TRANSPARENT);
    SetTextColor(dis->hDC, GetSysColor(COLOR_INFOTEXT));
    DrawTextW(dis->hDC, AdvLoadString(IDS_EFF_REMOTE, Text, ARRAYSIZE(Text)), -1, &rc, DT_WORDBREAK | DT_NOPREFIX);
    SelectObject(dis->hDC, hOld);
}

/* the info bar takes the top of the page; everything else moves down under it */
static VOID
EffShowRemote(IN PADV_DIALOG ad,
              IN HWND hDlg)
{
    HWND hBar = GetDlgItem(hDlg, IDC_EFF_REMOTE), hChild;
    RECT rcBar, rc;
    INT Delta;

    if (ad->EffRemoteShown || hBar == NULL || !EffIsRemote(ad))
        return;
    ad->EffRemoteShown = TRUE;
    GetWindowRect(hBar, &rcBar);
    SetRect(&rc, 0, 0, 0, 6);
    MapDialogRect(hDlg, &rc);
    Delta = rcBar.bottom - rcBar.top + rc.bottom;
    for (hChild = GetWindow(hDlg, GW_CHILD); hChild != NULL; hChild = GetWindow(hChild, GW_HWNDNEXT))
    {
        if (hChild == hBar)
            continue;
        GetWindowRect(hChild, &rc);
        MapWindowPoints(HWND_DESKTOP, hDlg, (LPPOINT)&rc, 2);
        if (GetDlgCtrlID(hChild) == IDC_EFF_LIST)
            SetWindowPos(hChild, NULL, rc.left, rc.top + Delta, rc.right - rc.left, max(rc.bottom - rc.top - Delta, 0),
                         SWP_NOZORDER | SWP_NOACTIVATE);
        else
            SetWindowPos(hChild, NULL, rc.left, rc.top + Delta, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
    ShowWindow(hBar, SW_SHOW);
    InvalidateRect(hDlg, NULL, TRUE);
}

static VOID
EffView(IN PADV_DIALOG ad,
        IN HWND hDlg)
{
    HWND hList = GetDlgItem(hDlg, IDC_EFF_LIST);
    WCHAR Buffer[256], Limited[EFF_MAX_LIMITS * 66];
    EFF_LIMIT Limits[EFF_MAX_LIMITS] = { 0 };
    ACCESS_MASK Granted;
    LVITEMW li;
    ULONG i, l, nLimits;
    INT Index = 0;
    HRESULT hr;

    if (ad->EffSid == NULL)
        return;
    hr = EffComputeGranted(ad, &Granted);
    if (FAILED(hr))
    {
        AdvReportError(hDlg, IDS_EFF_FAILED, hr);
        return;
    }

    nLimits = EffCollectLimits(ad, Granted, Limits);
    (void)ListView_DeleteAllItems(hList);
    ZeroMemory(&li, sizeof(li));
    for (i = 0; i < ad->nAccess; i++)
    {
        PSI_ACCESS Access = &ad->Access[i];
        ACCESS_MASK Mask = Access->mask;
        UCHAR Flags = 0;
        BOOL Held;

        if (!(Access->dwFlags & SI_ACCESS_SPECIFIC) || Access->mask == 0)
            continue;
        ad->psi->lpVtbl->MapGeneric(ad->psi, NULL, &Flags, &Mask);
        Held = TRUE;
        Limited[0] = L'\0';
        /* Windows lists the secondary sources (shares) before the object's own permissions */
        for (l = 1; l <= nLimits; l++)
        {
            EFF_LIMIT *Limit = &Limits[l % nLimits];

            if ((Limit->Granted & Mask) == Mask)
                continue;
            Held = FALSE;
            if (Limited[0] != L'\0')
                StringCchCatW(Limited, ARRAYSIZE(Limited), L", ");
            StringCchCatW(Limited, ARRAYSIZE(Limited), Limit->Name);
        }

        li.mask = LVIF_IMAGE | LVIF_TEXT | LVIF_PARAM;
        li.iItem = Index++;
        li.iSubItem = 0;
        li.iImage = Held ? 0 : 1;
        li.pszText = L"";
        li.lParam = (LPARAM)i;
        li.iItem = ListView_InsertItem(hList, &li);
        ListView_SetItemText(hList, li.iItem, 1,
                             (LPWSTR)AdvAccessDisplayName(ad, Access, Buffer, ARRAYSIZE(Buffer)));
        ListView_SetItemText(hList, li.iItem, 2, Held ? L"" : Limited);
    }
    EffShowRemote(ad, hDlg);
    ShowWindow(hList, SW_SHOW);
}

static WCHAR
EffLower(IN WCHAR c)
{
    return (WCHAR)(ULONG_PTR)CharLowerW((LPWSTR)(ULONG_PTR)c);
}

static VOID
EffPick(IN PADV_DIALOG ad,
        IN HWND hDlg)
{
    IDsObjectPicker *Picker = NULL;

    if (SUCCEEDED(InitializeObjectPicker(ad->sp->ServerName, &ad->sp->ObjectInfo, &Picker)))
    {
        InvokeObjectPickerDialog(Picker, hDlg, EffPickedSid, ad);
        FreeObjectPicker(Picker);
    }
    EffShowPrincipal(ad, hDlg);
}

static INT_PTR CALLBACK
EffectivePageProc(IN HWND hDlg,
                  IN UINT uMsg,
                  IN WPARAM wParam,
                  IN LPARAM lParam)
{
    PADV_DIALOG ad = (PADV_DIALOG)GetWindowLongPtrW(hDlg, DWLP_USER);

    switch (uMsg)
    {
        case WM_INITDIALOG:
        {
            static const UINT Columns[] = { IDS_EFF_COL_ACCESS, IDS_EFF_COL_PERM, IDS_EFF_COL_LIMITED };
            static const INT Widths[] = { 90, 140, 120 };
            HWND hList = GetDlgItem(hDlg, IDC_EFF_LIST);
            WCHAR Text[128];
            LVCOLUMNW lvc;
            RECT rc;
            INT i;

            ad = (PADV_DIALOG)lParam;
            SetWindowLongPtrW(hDlg, DWLP_USER, (LONG_PTR)ad);
            EnableThemeDialogTexture(hDlg, ETDT_ENABLETAB);

            /* from the string table: the dialog-template copy came out cut at 255 characters */
            {
                WCHAR Intro[512];
                SetDlgItemTextW(hDlg, IDC_EFF_INTRO, AdvLoadString(IDS_EFF_INTRO, Intro, ARRAYSIZE(Intro)));
            }

            ad->hEffImages = EffCreateMarks();
            ListView_SetExtendedListViewStyle(hList, LVS_EX_FULLROWSELECT);
            if (ad->hEffImages != NULL)
                (void)ListView_SetImageList(hList, ad->hEffImages, LVSIL_SMALL);
            ZeroMemory(&lvc, sizeof(lvc));
            lvc.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
            GetClientRect(hList, &rc);
            for (i = 0; i < (INT)ARRAYSIZE(Columns); i++)
            {
                lvc.pszText = AdvLoadString(Columns[i], Text, ARRAYSIZE(Text));
                lvc.cx = MulDiv(Widths[i], rc.right, 350);
                lvc.iSubItem = i;
                ListView_InsertColumn(hList, i, &lvc);
            }
            /* take the mnemonic out of the link text; the keyboard hook acts on it */
            {
                HWND hLink = GetDlgItem(hDlg, IDC_EFF_SELECT);
                WCHAR Link[128];
                LPWSTR Amp;

                if (GetWindowTextW(hLink, Link, ARRAYSIZE(Link)) && (Amp = wcschr(Link, L'&')) != NULL && Amp[1] != L'\0')
                {
                    ad->EffKey = EffLower(Amp[1]);
                    memmove(Amp, Amp + 1, (wcslen(Amp + 1) + 1) * sizeof(WCHAR));
                    SetWindowTextW(hLink, Link);
                }
            }
            ShowWindow(hList, SW_HIDE);
            EffShowPrincipal(ad, hDlg);
            return TRUE;
        }

        case WM_NOTIFY:
        {
            LPNMHDR pnmh = (LPNMHDR)lParam;

            if (pnmh->idFrom == IDC_EFF_SELECT && (pnmh->code == NM_CLICK || pnmh->code == NM_RETURN))
            {
                EffPick(ad, hDlg);
                return TRUE;
            }
            break;
        }

        case WM_DRAWITEM:
            if (wParam == IDC_EFF_REMOTE)
            {
                EffDrawRemote((LPDRAWITEMSTRUCT)lParam);
                return TRUE;
            }
            break;

        case WM_COMMAND:
            if (LOWORD(wParam) == IDC_EFF_VIEW && HIWORD(wParam) == BN_CLICKED)
            {
                EffView(ad, hDlg);
                return TRUE;
            }
            break;

        case WM_DESTROY:
            if (ad != NULL && ad->hEffImages != NULL)
            {
                ImageList_Destroy(ad->hEffImages);
                ad->hEffImages = NULL;
            }
            break;
    }
    return FALSE;
}

static VOID
AdvShowPage(IN PADV_DIALOG ad,
            IN INT Tab)
{
    INT Page = (Tab >= 0 && Tab < ad->nTabs) ? ad->TabPages[Tab] : -1;
    INT i;

    for (i = 0; i < (INT)ARRAYSIZE(ad->hPages); i++)
    {
        if (ad->hPages[i] != NULL)
            ShowWindow(ad->hPages[i], (i == Page) ? SW_SHOW : SW_HIDE);
    }
}

/* the dialog of the running Advanced box and its keyboard hook (the box is modal, one per thread at a time) */
static PADV_DIALOG AdvKeyDialog;
static HHOOK AdvKeyHook;

static LRESULT CALLBACK
AdvKeyFilter(IN INT Code,
             IN WPARAM wParam,
             IN LPARAM lParam)
{
    PMSG Msg = (PMSG)lParam;
    PADV_DIALOG ad = AdvKeyDialog;

    if (Code == MSGF_DIALOGBOX && ad != NULL && ad->hDlg != NULL && Msg->message == WM_KEYDOWN &&
        (Msg->wParam == VK_TAB || Msg->wParam == VK_NEXT || Msg->wParam == VK_PRIOR) &&
        GetKeyState(VK_CONTROL) < 0 && (Msg->hwnd == ad->hDlg || IsChild(ad->hDlg, Msg->hwnd)))
    {
        INT Count = TabCtrl_GetItemCount(ad->hTab);
        INT Page = TabCtrl_GetCurSel(ad->hTab);
        BOOL Back = (Msg->wParam == VK_PRIOR) || (Msg->wParam == VK_TAB && GetKeyState(VK_SHIFT) < 0);

        if (Count > 0)
        {
            Page = (Page + (Back ? Count - 1 : 1)) % Count;
            TabCtrl_SetCurSel(ad->hTab, Page);
            AdvShowPage(ad, Page);
        }
        return TRUE;
    }
    /* Alt+<mnemonic> of the Select a user link, while Effective Access shows */
    if (Code == MSGF_DIALOGBOX && ad != NULL && ad->hDlg != NULL && Msg->message == WM_SYSCHAR &&
        ad->EffKey != 0 && EffLower((WCHAR)Msg->wParam) == ad->EffKey && ad->hPages[ADV_PAGE_EFFECTIVE] != NULL &&
        IsWindowVisible(ad->hPages[ADV_PAGE_EFFECTIVE]) && (Msg->hwnd == ad->hDlg || IsChild(ad->hDlg, Msg->hwnd)))
    {
        SetFocus(GetDlgItem(ad->hPages[ADV_PAGE_EFFECTIVE], IDC_EFF_SELECT));
        EffPick(ad, ad->hPages[ADV_PAGE_EFFECTIVE]);
        return TRUE;
    }
    return CallNextHookEx(AdvKeyHook, Code, wParam, lParam);
}

/* the Name row is for objects shown from a property sheet (files, folders); a dialog
   opened by EditSecurity (registry keys) starts with the owner, as on Windows */
static VOID
AdvHideNameRow(IN PADV_DIALOG ad)
{
    static const UINT Moved[] = { IDC_ADV_OWNERLABEL, IDC_ADV_OWNER, IDC_ADV_CHANGEOWNER,
                                  IDC_ADV_OWNERRECURSE, IDC_ADV_TAB };
    RECT rcName, rcOwner, rc;
    HWND hCtl;
    INT dy, i;

    GetWindowRect(GetDlgItem(ad->hDlg, IDC_ADV_NAMELABEL), &rcName);
    GetWindowRect(GetDlgItem(ad->hDlg, IDC_ADV_OWNERLABEL), &rcOwner);
    dy = rcOwner.top - rcName.top;
    ShowWindow(GetDlgItem(ad->hDlg, IDC_ADV_NAMELABEL), SW_HIDE);
    ShowWindow(GetDlgItem(ad->hDlg, IDC_ADV_NAME), SW_HIDE);
    if (dy <= 0)
        return;

    for (i = 0; i < (INT)ARRAYSIZE(Moved); i++)
    {
        hCtl = GetDlgItem(ad->hDlg, Moved[i]);
        if (hCtl == NULL)
            continue;
        GetWindowRect(hCtl, &rc);
        MapWindowPoints(HWND_DESKTOP, ad->hDlg, (LPPOINT)&rc, 2);
        /* the tab keeps its bottom edge and grows */
        SetWindowPos(hCtl, NULL, rc.left, rc.top - dy, rc.right - rc.left,
                     (rc.bottom - rc.top) + ((Moved[i] == IDC_ADV_TAB) ? dy : 0),
                     SWP_NOZORDER | SWP_NOACTIVATE);
    }
}

/* the pages fill the tab's display area */
static VOID
AdvPlacePages(IN PADV_DIALOG ad)
{
    RECT rc;
    INT i;

    GetWindowRect(ad->hTab, &rc);
    MapWindowPoints(HWND_DESKTOP, ad->hDlg, (LPPOINT)&rc, 2);
    TabCtrl_AdjustRect(ad->hTab, FALSE, &rc);
    for (i = 0; i < (INT)ARRAYSIZE(ad->hPages); i++)
    {
        if (ad->hPages[i] != NULL)
        {
            /* right after the tab in the tab order, as in a property sheet: the tab
               clips its siblings, so the page stays visible */
            SetWindowPos(ad->hPages[i], ad->hTab, rc.left, rc.top,
                         rc.right - rc.left, rc.bottom - rc.top, SWP_NOACTIVATE);
        }
    }
}

static BOOL
OwnerPickedSid(IN IDsObjectPicker *pDsObjectPicker,
               IN HWND hwndParent OPTIONAL,
               IN PSID pSid,
               IN PVOID Context OPTIONAL)
{
    PADV_DIALOG ad = (PADV_DIALOG)Context;
    DWORD Length = GetLengthSid(pSid);
    PSID Copy = HeapAlloc(GetProcessHeap(), 0, Length);

    if (Copy != NULL)
    {
        INT Image;

        CopySid(Length, Copy, pSid);
        if (ad->Owner != NULL)
            HeapFree(GetProcessHeap(), 0, ad->Owner);
        if (ad->OwnerName != NULL)
            LocalFree((HLOCAL)ad->OwnerName);
        ad->Owner = Copy;
        AdvLookupName(ad, ad->Owner, &ad->OwnerName, &Image);
        ad->OwnerDirty = TRUE;
    }
    return FALSE;
}

static INT_PTR CALLBACK
AdvancedDlgProc(IN HWND hDlg,
                IN UINT uMsg,
                IN WPARAM wParam,
                IN LPARAM lParam)
{
    PADV_DIALOG ad = (PADV_DIALOG)GetWindowLongPtrW(hDlg, DWLP_USER);

    switch (uMsg)
    {
        case WM_INITDIALOG:
        {
            UINT TabText[ADV_PAGE_COUNT] = { IDS_ADV_TAB_PERMISSIONS, 0, IDS_ADV_TAB_AUDITING,
                                             IDS_ADV_TAB_EFFECTIVE };
            WCHAR Text[128];
            LPWSTR Caption = NULL;
            LPCWSTR Name, Leaf;
            TCITEMW tci;
            INT i;

            ad = (PADV_DIALOG)lParam;
            ad->hDlg = hDlg;
            ad->hTab = GetDlgItem(hDlg, IDC_ADV_TAB);
            SetWindowLongPtrW(hDlg, DWLP_USER, (LONG_PTR)ad);
            /* no Auditing tab for an object that does not offer its SACL, as on Windows */
            if (!(ad->sp->ObjectInfo.dwFlags & SI_EDIT_AUDITS))
                TabText[ADV_PAGE_AUDITING] = 0;

            Name = ad->sp->ObjectInfo.pszObjectName ? ad->sp->ObjectInfo.pszObjectName : L"";
            Leaf = wcsrchr(Name, L'\\');
            Leaf = (Leaf != NULL && Leaf[1] != L'\0') ? Leaf + 1 : Name;
            if (LoadAndFormatString(hDllInstance, IDS_ADV_CAPTION, &Caption, Leaf))
            {
                SetWindowTextW(hDlg, Caption);
                LocalFree((HLOCAL)Caption);
            }
            SetDlgItemTextW(hDlg, IDC_ADV_NAME, Name);

            ZeroMemory(&tci, sizeof(tci));
            tci.mask = TCIF_TEXT;
            ShrLoad(ad);
            if (ad->ShareSd != NULL)
                TabText[ADV_PAGE_SHARE] = IDS_EFF_LIMITED_SHARE;
            ad->nTabs = 0;
            for (i = 0; i < ADV_PAGE_COUNT; i++)
            {
                if (TabText[i] == 0)
                    continue;
                tci.pszText = AdvLoadString(TabText[i], Text, ARRAYSIZE(Text));
                TabCtrl_InsertItem(ad->hTab, ad->nTabs, &tci);
                ad->TabPages[ad->nTabs++] = i;
            }

            CreateDialogParamW(hDllInstance, MAKEINTRESOURCEW(IDD_ADV_PERMISSIONS), hDlg,
                               AclPageProc, (LPARAM)&ad->Perm);
            if (ad->ShareSd != NULL)
                CreateDialogParamW(hDllInstance, MAKEINTRESOURCEW(IDD_ADV_SHARE), hDlg, SharePageProc, (LPARAM)ad);
            /* the auditing entries when the object offers them and they could be read */
            if (ad->CanAudit)
                CreateDialogParamW(hDllInstance, MAKEINTRESOURCEW(IDD_ADV_AUDITING), hDlg,
                                   AclPageProc, (LPARAM)&ad->Audit);
            else if (ad->sp->ObjectInfo.dwFlags & SI_EDIT_AUDITS)
                ad->hPages[ADV_PAGE_AUDITING] = CreateDialogParamW(hDllInstance, MAKEINTRESOURCEW(IDD_ADV_STUB), hDlg,
                                                   StubPageProc, IDS_ADV_AUDIT_STUB);
            ad->hPages[ADV_PAGE_EFFECTIVE] = CreateDialogParamW(hDllInstance, MAKEINTRESOURCEW(IDD_ADV_EFFECTIVE), hDlg,
                                               EffectivePageProc, (LPARAM)ad);
            if (!ad->sp->ReadOnly)
                AdvHideNameRow(ad);
            AdvPlacePages(ad);
            AdvShowPage(ad, 0);

            if (!(ad->sp->ObjectInfo.dwFlags & SI_EDIT_OWNER) || (ad->sp->ObjectInfo.dwFlags & SI_OWNER_READONLY))
                ShowWindow(GetDlgItem(hDlg, IDC_ADV_CHANGEOWNER), SW_HIDE);

            AdvShowOwner(ad);
            AdvFillList(&ad->Perm, -1);
            AdvFillList(&ad->Audit, -1);
            /* the keyboard starts on the first row, Name or else Owner, as on Windows;
             * the Owner field is a tab stop only when there is no Name row above it */
            if (GetWindowLongPtrW(GetDlgItem(hDlg, IDC_ADV_NAME), GWL_STYLE) & WS_VISIBLE)
            {
                HWND hOwner = GetDlgItem(hDlg, IDC_ADV_OWNER);

                SetWindowLongPtrW(hOwner, GWL_STYLE, GetWindowLongPtrW(hOwner, GWL_STYLE) & ~WS_TABSTOP);
                SetFocus(GetDlgItem(hDlg, IDC_ADV_NAME));
            }
            else
            {
                SetFocus(GetDlgItem(hDlg, IDC_ADV_OWNER));
            }
            return FALSE;
        }

        case WM_NOTIFY:
        {
            LPNMHDR Hdr = (LPNMHDR)lParam;

            if (ad == NULL)
                break;
            if (Hdr->hwndFrom == ad->hTab && Hdr->code == TCN_SELCHANGE)
            {
                AdvShowPage(ad, TabCtrl_GetCurSel(ad->hTab));
                return TRUE;
            }
            if (Hdr->idFrom == IDC_ADV_CHANGEOWNER && (Hdr->code == NM_CLICK || Hdr->code == NM_RETURN))
            {
                IDsObjectPicker *Picker = NULL;

                if (SUCCEEDED(InitializeObjectPicker(ad->sp->ServerName, &ad->sp->ObjectInfo, &Picker)))
                {
                    InvokeObjectPickerDialog(Picker, hDlg, OwnerPickedSid, ad);
                    FreeObjectPicker(Picker);
                }
                if (ad->OwnerDirty && ad->Container &&
                    (ad->sp->ObjectInfo.dwFlags & SI_OWNER_RECURSE))
                {
                    ShowWindow(GetDlgItem(hDlg, IDC_ADV_OWNERRECURSE), SW_SHOW);
                }
                AdvShowOwner(ad);
                AdvUpdateButtons(&ad->Perm);
                return TRUE;
            }
            break;
        }

        case WM_COMMAND:
            if (ad == NULL)
                break;
            switch (LOWORD(wParam))
            {
                case IDOK:
                    if (AdvApply(ad))
                        EndDialog(hDlg, IDOK);
                    return TRUE;

                case IDC_ADV_APPLY:
                    AdvApply(ad);
                    return TRUE;

                case IDCANCEL:
                    EndDialog(hDlg, IDCANCEL);
                    return TRUE;
            }
            break;
    }
    return FALSE;
}

static BOOL
ShowAdvancedSecurityInContext(IN PSECURITY_PAGE sp);

/* Advanced: the Advanced Security Settings of the page's object; TRUE when something was written.
   Its SysLink and tab controls need aclui's own context in hosts without a common controls 6 manifest */
BOOL
ShowAdvancedSecurity(IN PSECURITY_PAGE sp)
{
    ULONG_PTR Cookie;
    BOOL Activated = AcluiActivate(&Cookie);
    BOOL Ret = ShowAdvancedSecurityInContext(sp);

    AcluiDeactivate(Activated, Cookie);
    return Ret;
}

static BOOL
ShowAdvancedSecurityInContext(IN PSECURITY_PAGE sp)
{
    INITCOMMONCONTROLSEX icc;
    ADV_DIALOG ad;
    HRESULT hRet;
    ULONG DefaultIndex = 0;
    HBITMAP hbm;

    icc.dwSize = sizeof(icc);
    icc.dwICC = ICC_LISTVIEW_CLASSES | ICC_TAB_CLASSES | ICC_LINK_CLASS;
    InitCommonControlsEx(&icc);

    ZeroMemory(&ad, sizeof(ad));
    ad.sp = sp;
    ad.psi = sp->psi;
    ad.Perm.ad = &ad;
    ad.Audit.ad = &ad;
    ad.Audit.Audit = TRUE;
    ad.Container = (sp->ObjectInfo.dwFlags & SI_CONTAINER) != 0;
    /* SI_EDIT_PERMS is 0: the permissions are editable unless SI_READONLY says otherwise */
    ad.CanEdit = !(sp->ObjectInfo.dwFlags & SI_READONLY);

    if (FAILED(sp->psi->lpVtbl->GetAccessRights(sp->psi, NULL, SI_ADVANCED, &ad.Access, &ad.nAccess, &DefaultIndex)))
    {
        ad.Access = NULL;
        ad.nAccess = 0;
    }
    if (ad.Container &&
        FAILED(sp->psi->lpVtbl->GetInheritTypes(sp->psi, &ad.Inherit, &ad.nInherit)))
    {
        ad.Inherit = NULL;
        ad.nInherit = 0;
    }
    if (ad.Inherit == NULL)
        ad.nInherit = 0;

    hRet = AdvLoad(&ad);
    if (hRet == E_ACCESSDENIED)
    {
        /* no READ_CONTROL: open with no entries, only the owner can be changed (SeTakeOwnership) */
        ad.ReadDenied = TRUE;
        ad.CanEdit = FALSE;
    }
    else if (FAILED(hRet))
    {
        AdvReportError(sp->hWnd, IDS_APPLY_FAILED, hRet);
        AdvFreeList(&ad.Perm);
        return FALSE;
    }
    /* reading the SACL needs the security privilege: without it the Auditing tab says so */
    ad.CanAudit = (sp->ObjectInfo.dwFlags & SI_EDIT_AUDITS) && SUCCEEDED(AdvLoadAudit(&ad));

    ad.hImages = ImageList_Create(16, 16, ILC_COLOR32 | ILC_MASK, 0, 3);
    if (ad.hImages != NULL)
    {
        hbm = LoadBitmapW(hDllInstance, L"usrgrp");
        if (hbm == NULL)
            hbm = LoadBitmapW(hDllInstance, MAKEINTRESOURCEW(IDB_USRGRPIMAGES));
        if (hbm != NULL)
        {
            ImageList_AddMasked(ad.hImages, hbm, RGB(255, 0, 255));
            DeleteObject(hbm);
        }
    }

    {
        PADV_DIALOG PrevDialog = AdvKeyDialog;
        HHOOK PrevHook = AdvKeyHook;

        AdvKeyDialog = &ad;
        AdvKeyHook = SetWindowsHookExW(WH_MSGFILTER, AdvKeyFilter, NULL, GetCurrentThreadId());
        DialogBoxParamW(hDllInstance, MAKEINTRESOURCEW(IDD_ADVANCED), GetParent(sp->hWnd),
                        AdvancedDlgProc, (LPARAM)&ad);
        if (AdvKeyHook != NULL)
            UnhookWindowsHookEx(AdvKeyHook);
        AdvKeyDialog = PrevDialog;
        AdvKeyHook = PrevHook;
    }

    AdvFreeList(&ad.Perm);
    AdvFreeList(&ad.Audit);
    if (ad.Owner != NULL)
        HeapFree(GetProcessHeap(), 0, ad.Owner);
    if (ad.OwnerName != NULL)
        LocalFree((HLOCAL)ad.OwnerName);
    if (ad.EffSid != NULL)
        HeapFree(GetProcessHeap(), 0, ad.EffSid);
    if (ad.EffName != NULL)
        LocalFree((HLOCAL)ad.EffName);
    if (ad.ShareSd != NULL)
        LocalFree((HLOCAL)ad.ShareSd);
    if (ad.hImages != NULL)
        ImageList_Destroy(ad.hImages);
    return ad.Changed;
}
