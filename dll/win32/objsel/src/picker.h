/*
 * PROJECT:     Orosi object picker (objsel.dll)
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Local-machine Select Users or Groups: account model shared by the dialog and the result
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 *
 * Clean-room from the public objsel.h contract and the documented Windows 11 behaviour
 * of the dialog (local scope only: no directory, no domain).
 */
#pragma once
#define COBJMACROS
#define CONST_VTABLE
#include <windows.h>
#include <objbase.h>
#include <oleauto.h>
#include <objsel.h>
#include <sddl.h>

/* One candidate or selected account of the target computer. */
typedef struct _PICK_ACCOUNT
{
    PWSTR Name;          /* account name as shown ("Guest", "Administrators", "Everyone") */
    PWSTR Domain;        /* authority ("ORO-PC", "BUILTIN", "NT AUTHORITY") */
    PWSTR Description;   /* comment, may be empty */
    PSID Sid;            /* owned copy */
    SID_NAME_USE Use;    /* SidTypeUser, SidTypeGroup, SidTypeAlias, SidTypeWellKnownGroup, SidTypeComputer */
    BOOL Disabled;       /* user accounts only */
} PICK_ACCOUNT, *PPICK_ACCOUNT;

typedef struct _PICK_LIST
{
    PPICK_ACCOUNT Items;
    ULONG Count, Capacity;
} PICK_LIST, *PPICK_LIST;

/* What the caller allowed (DSOP_INIT_INFO reduced to the local scope). */
typedef struct _PICK_OPTIONS
{
    PWSTR Target;        /* computer name shown in From this location */
    ULONG Downlevel;     /* DSOP_DOWNLEVEL_FILTER_* of the target-computer scope */
    ULONG ScopeFlags;    /* DSOP_SCOPE_FLAG_* (WANT_PROVIDER_WINNT, WANT_SID_PATH, DEFAULT_FILTER_*) */
    BOOL MultiSelect;    /* DSOP_FLAG_MULTISELECT */
    ULONG AttributeCount;
    PCWSTR *Attributes;  /* names to fetch; "ObjectSid" is served */
} PICK_OPTIONS, *PPICK_OPTIONS;

/* Object types the dialog can list (Object Types... check boxes). */
#define PICK_TYPE_BUILTIN   0x1   /* Built-in security principals (well-known SIDs) */
#define PICK_TYPE_GROUPS    0x2   /* local groups */
#define PICK_TYPE_USERS     0x4   /* local users */
#define PICK_TYPE_COMPUTERS 0x8   /* the target computer itself */

ULONG PickAllowedTypes(const PICK_OPTIONS *Options);
ULONG PickDefaultTypes(const PICK_OPTIONS *Options, ULONG Allowed);

void PickListFree(PPICK_LIST List);
BOOL PickListAdd(PPICK_LIST List, PCWSTR Name, PCWSTR Domain, PCWSTR Description, PSID Sid, SID_NAME_USE Use, BOOL Disabled);
BOOL PickListContainsSid(const PICK_LIST *List, PSID Sid);

/* Every account of the given types on the target computer (users, groups, well-known
 * principals, the computer), optionally filtered by a name prefix / exact name. */
BOOL PickEnumerate(const PICK_OPTIONS *Options, ULONG Types, PCWSTR NameFilter, BOOL Exact, PPICK_LIST Out);

/* Resolve one typed name ("Guest", "ORO-PC\Guest", "BUILTIN\Users", "Everyone", "S-1-1-0") on the
 * target computer. Returns FALSE when it is not an account of an allowed type. */
BOOL PickResolveName(const PICK_OPTIONS *Options, ULONG Types, PCWSTR Typed, PPICK_ACCOUNT Out);

/* Build the CFSTR_DSOP_DS_SELECTION_LIST block for the selected accounts. */
HGLOBAL PickBuildSelectionList(const PICK_OPTIONS *Options, const PICK_LIST *Selected);

/* IDataObject holding the selection block (objsel_data.c). */
HRESULT PickCreateDataObject(HGLOBAL Block, IDataObject **Out);

/* The dialog (objsel_dialog.c): S_OK with a non-empty selection, S_FALSE when cancelled. */
HRESULT PickRunDialog(HWND Parent, const PICK_OPTIONS *Options, PPICK_LIST Selected);

PWSTR PickDup(PCWSTR Text);
