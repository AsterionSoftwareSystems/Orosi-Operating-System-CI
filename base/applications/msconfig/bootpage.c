/*
 * PROJECT:     Orosi System Configuration Tool
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Boot page over the boot configuration contract (bcdstore)
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 *
 * Everything on this page goes through bcdstore, which picks the store the
 * running loader reads (BCD hive for bootmgr/winload, freeldr.ini for
 * FreeLoader). This page never opens freeldr.ini or the BCD hive itself.
 */

#include "precomp.h"
#include <commctrl.h>
#include <bcdstore.h>
#include "bootpage.h"

HWND hBootPage;

/* Safe boot radio order on the page */
enum { SAFE_MINIMAL, SAFE_ALTSHELL, SAFE_DSREPAIR, SAFE_NETWORK };

typedef struct _BOOT_OPTIONS
{
    BOOL SafeBoot;
    INT SafeMode;           /* SAFE_* */
    BOOL NoGuiBoot;
    BOOL BootLog;
    BOOL BaseVideo;
    BOOL Sos;
    BOOL Debug;
    BOOL NumProcSet;
    ULONG NumProc;
} BOOT_OPTIONS;

typedef struct _BOOT_ENTRY
{
    GUID Id;
    WCHAR Description[256];
    BOOT_OPTIONS Original;
    BOOT_OPTIONS Current;
} BOOT_ENTRY;

static PBCD_STORE Store;
static DWORD StoreError;
static BOOT_ENTRY *Entries;
static ULONG EntryCount;
static GUID BootMgrId, DefaultId, OriginalDefaultId, CurrentId;
static BOOL HaveDefault, HaveCurrent;
static ULONG Timeout, OriginalTimeout;
static BOOL Loading;

static BOOL
GetBool(const GUID *Id, ULONG Element)
{
    BCD_VALUE Value = { 0 };
    BOOL Result;

    if (BcdGetElement(Store, Id, Element, &Value) != ERROR_SUCCESS)
        return FALSE;
    Result = Value.Boolean;
    BcdFreeValue(&Value);
    return Result;
}

static BOOL
GetInteger(const GUID *Id, ULONG Element, ULONGLONG *Integer)
{
    BCD_VALUE Value = { 0 };

    if (BcdGetElement(Store, Id, Element, &Value) != ERROR_SUCCESS)
        return FALSE;
    *Integer = Value.Integer;
    BcdFreeValue(&Value);
    return TRUE;
}

static BOOL
GetObjectId(const GUID *Id, ULONG Element, GUID *Object)
{
    BCD_VALUE Value = { 0 };
    BOOL Result;

    if (BcdGetElement(Store, Id, Element, &Value) != ERROR_SUCCESS)
        return FALSE;
    Result = Value.String && BcdStringToGuid(Value.String, Object);
    BcdFreeValue(&Value);
    return Result;
}

static VOID
ReadOptions(const GUID *Id, BOOT_OPTIONS *Options)
{
    ULONGLONG Integer;

    ZeroMemory(Options, sizeof(*Options));
    if (GetInteger(Id, BCDE_OSLOADER_SAFEBOOT, &Integer))
    {
        Options->SafeBoot = TRUE;
        if (Integer == BCD_SAFEBOOT_NETWORK)
            Options->SafeMode = SAFE_NETWORK;
        else if (Integer == BCD_SAFEBOOT_DSREPAIR)
            Options->SafeMode = SAFE_DSREPAIR;
        else if (GetBool(Id, BCDE_OSLOADER_SAFEBOOTALTSHELL))
            Options->SafeMode = SAFE_ALTSHELL;
        else
            Options->SafeMode = SAFE_MINIMAL;
    }
    Options->NoGuiBoot = GetBool(Id, BCDE_OSLOADER_QUIETBOOT);
    Options->BootLog = GetBool(Id, BCDE_OSLOADER_BOOTLOG);
    Options->BaseVideo = GetBool(Id, BCDE_OSLOADER_BASEVIDEO);
    Options->Sos = GetBool(Id, BCDE_OSLOADER_SOS);
    Options->Debug = GetBool(Id, BCDE_OSLOADER_DEBUG);
    if (GetInteger(Id, BCDE_OSLOADER_NUMPROC, &Integer) && Integer)
    {
        Options->NumProcSet = TRUE;
        Options->NumProc = (ULONG)Integer;
    }
}

static BOOL
AddEntry(const GUID *Id)
{
    BCD_VALUE Value = { 0 };
    BOOT_ENTRY *Entry;
    ULONG Type, i;

    for (i = 0; i < EntryCount; i++)
    {
        if (IsEqualGUID(&Entries[i].Id, Id))
            return TRUE;
    }
    if (BcdGetObjectType(Store, Id, &Type) != ERROR_SUCCESS || Type != BCD_TYPE_OSLOADER)
        return FALSE;

    Entry = &Entries[EntryCount++];
    Entry->Id = *Id;
    if (BcdGetElement(Store, Id, BCDE_LIBRARY_DESCRIPTION, &Value) == ERROR_SUCCESS && Value.String)
        StringCchCopyW(Entry->Description, _countof(Entry->Description), Value.String);
    else
        BcdGuidToString(Id, Entry->Description, _countof(Entry->Description));
    BcdFreeValue(&Value);
    ReadOptions(Id, &Entry->Original);
    Entry->Current = Entry->Original;
    return TRUE;
}

/* Entries in display order, then any OS loader not listed there */
static VOID
LoadStore(VOID)
{
    BCD_VALUE Order = { 0 };
    ULONGLONG Integer;
    GUID *Ids = NULL;
    ULONG Count = 0, i;
    PCWSTR p;
    GUID Id;

    StoreError = BcdOpenSystemStore(&Store);
    if (StoreError != ERROR_SUCCESS)
    {
        Store = NULL;
        return;
    }
    BcdResolveId(Store, BCD_ALIAS_BOOTMGR, &BootMgrId);
    HaveCurrent = (BcdResolveId(Store, BCD_ALIAS_CURRENT, &CurrentId) == ERROR_SUCCESS);
    HaveDefault = GetObjectId(&BootMgrId, BCDE_BOOTMGR_DEFAULT, &DefaultId);
    OriginalDefaultId = DefaultId;
    Timeout = OriginalTimeout =
        GetInteger(&BootMgrId, BCDE_BOOTMGR_TIMEOUT, &Integer) ? (ULONG)Integer : 30;

    if (BcdEnumerateObjects(Store, BCD_TYPE_OSLOADER, &Ids, &Count) != ERROR_SUCCESS)
        Count = 0;
    Entries = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, (Count + 1) * sizeof(BOOT_ENTRY));
    if (!Entries)
    {
        if (Ids)
            BcdFree(Ids);
        return;
    }
    if (BcdGetElement(Store, &BootMgrId, BCDE_BOOTMGR_DISPLAYORDER, &Order) == ERROR_SUCCESS && Order.String)
    {
        for (p = Order.String; *p && EntryCount < Count; p += wcslen(p) + 1)
        {
            if (BcdStringToGuid(p, &Id))
                AddEntry(&Id);
        }
    }
    BcdFreeValue(&Order);
    for (i = 0; i < Count; i++)
        AddEntry(&Ids[i]);
    if (Ids)
        BcdFree(Ids);
}

static INT
GetSelectedEntry(HWND hDlg)
{
    LRESULT Index = SendDlgItemMessageW(hDlg, IDC_BOOT_LIST, LB_GETCURSEL, 0, 0);
    return (Index == LB_ERR || (ULONG)Index >= EntryCount) ? -1 : (INT)Index;
}

static VOID
FillList(HWND hDlg)
{
    WCHAR Text[512], Tag[128];
    INT Selected = GetSelectedEntry(hDlg);
    ULONG i;

    SendDlgItemMessageW(hDlg, IDC_BOOT_LIST, LB_RESETCONTENT, 0, 0);
    for (i = 0; i < EntryCount; i++)
    {
        StringCchCopyW(Text, _countof(Text), Entries[i].Description);
        if (HaveCurrent && IsEqualGUID(&Entries[i].Id, &CurrentId) &&
            LoadStringW(hInst, IDS_BOOT_CURRENT_OS, Tag, _countof(Tag)))
        {
            StringCchCatW(Text, _countof(Text), Tag);
        }
        if (HaveDefault && IsEqualGUID(&Entries[i].Id, &DefaultId) &&
            LoadStringW(hInst, IDS_BOOT_DEFAULT_OS, Tag, _countof(Tag)))
        {
            StringCchCatW(Text, _countof(Text), Tag);
        }
        SendDlgItemMessageW(hDlg, IDC_BOOT_LIST, LB_ADDSTRING, 0, (LPARAM)Text);
    }
    if (Selected < 0)
    {
        Selected = 0;
        for (i = 0; i < EntryCount; i++)
        {
            if (HaveCurrent && IsEqualGUID(&Entries[i].Id, &CurrentId))
                Selected = i;
        }
    }
    if (EntryCount)
        SendDlgItemMessageW(hDlg, IDC_BOOT_LIST, LB_SETCURSEL, Selected, 0);
}

static VOID
UpdateSafeBootControls(HWND hDlg, BOOL SafeBoot)
{
    UINT Id;

    for (Id = IDC_BOOT_SAFE_MINIMAL; Id <= IDC_BOOT_SAFE_NETWORK; Id++)
        EnableWindow(GetDlgItem(hDlg, Id), SafeBoot);
}

static VOID
ShowEntry(HWND hDlg)
{
    INT Index = GetSelectedEntry(hDlg);
    BOOT_OPTIONS *Options;

    Loading = TRUE;
    if (Index >= 0)
    {
        Options = &Entries[Index].Current;
        CheckDlgButton(hDlg, IDC_BOOT_SAFEBOOT, Options->SafeBoot ? BST_CHECKED : BST_UNCHECKED);
        CheckRadioButton(hDlg, IDC_BOOT_SAFE_MINIMAL, IDC_BOOT_SAFE_NETWORK,
                         IDC_BOOT_SAFE_MINIMAL + Options->SafeMode);
        CheckDlgButton(hDlg, IDC_BOOT_NOGUIBOOT, Options->NoGuiBoot ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(hDlg, IDC_BOOT_BOOTLOG, Options->BootLog ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(hDlg, IDC_BOOT_BASEVIDEO, Options->BaseVideo ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(hDlg, IDC_BOOT_SOS, Options->Sos ? BST_CHECKED : BST_UNCHECKED);
        UpdateSafeBootControls(hDlg, Options->SafeBoot);
        EnableWindow(GetDlgItem(hDlg, IDC_BOOT_SET_DEFAULT),
                     !HaveDefault || !IsEqualGUID(&Entries[Index].Id, &DefaultId));
    }
    Loading = FALSE;
}

static VOID
CollectEntry(HWND hDlg)
{
    INT Index = GetSelectedEntry(hDlg);
    BOOT_OPTIONS *Options;
    UINT Id;

    if (Index < 0 || Loading)
        return;
    Options = &Entries[Index].Current;
    Options->SafeBoot = IsDlgButtonChecked(hDlg, IDC_BOOT_SAFEBOOT) == BST_CHECKED;
    for (Id = IDC_BOOT_SAFE_MINIMAL; Id <= IDC_BOOT_SAFE_NETWORK; Id++)
    {
        if (IsDlgButtonChecked(hDlg, Id) == BST_CHECKED)
            Options->SafeMode = Id - IDC_BOOT_SAFE_MINIMAL;
    }
    Options->NoGuiBoot = IsDlgButtonChecked(hDlg, IDC_BOOT_NOGUIBOOT) == BST_CHECKED;
    Options->BootLog = IsDlgButtonChecked(hDlg, IDC_BOOT_BOOTLOG) == BST_CHECKED;
    Options->BaseVideo = IsDlgButtonChecked(hDlg, IDC_BOOT_BASEVIDEO) == BST_CHECKED;
    Options->Sos = IsDlgButtonChecked(hDlg, IDC_BOOT_SOS) == BST_CHECKED;
    UpdateSafeBootControls(hDlg, Options->SafeBoot);
}

static BOOL
IsDirty(VOID)
{
    ULONG i;

    if (!Store)
        return FALSE;
    if (Timeout != OriginalTimeout || !IsEqualGUID(&DefaultId, &OriginalDefaultId))
        return TRUE;
    for (i = 0; i < EntryCount; i++)
    {
        if (memcmp(&Entries[i].Original, &Entries[i].Current, sizeof(BOOT_OPTIONS)))
            return TRUE;
    }
    return FALSE;
}

static VOID
NotifyChanged(VOID)
{
    MsConfig_SetApplyEnabled(IsDirty());
}

/* ---- writes ---- */

static DWORD
WriteBool(const GUID *Id, ULONG Element, BOOL On, BOOL WasOn)
{
    BCD_VALUE Value = { 0 };
    DWORD Error;

    if (On == WasOn)
        return ERROR_SUCCESS;
    if (!On)
    {
        Error = BcdDeleteElement(Store, Id, Element);
        return Error == ERROR_NOT_FOUND ? ERROR_SUCCESS : Error;
    }
    Value.Format = BCD_FORMAT_BOOLEAN;
    Value.Boolean = TRUE;
    return BcdSetElement(Store, Id, Element, &Value);
}

static DWORD
WriteInteger(const GUID *Id, ULONG Element, BOOL Set, ULONGLONG Integer)
{
    BCD_VALUE Value = { 0 };
    DWORD Error;

    if (!Set)
    {
        Error = BcdDeleteElement(Store, Id, Element);
        return Error == ERROR_NOT_FOUND ? ERROR_SUCCESS : Error;
    }
    Value.Format = BCD_FORMAT_INTEGER;
    Value.Integer = Integer;
    return BcdSetElement(Store, Id, Element, &Value);
}

static DWORD
WriteEntry(BOOT_ENTRY *Entry)
{
    static const ULONGLONG SafeValue[] = { BCD_SAFEBOOT_MINIMAL, BCD_SAFEBOOT_MINIMAL,
                                           BCD_SAFEBOOT_DSREPAIR, BCD_SAFEBOOT_NETWORK };
    const BOOT_OPTIONS *New = &Entry->Current, *Old = &Entry->Original;
    BOOL AltShell = New->SafeBoot && New->SafeMode == SAFE_ALTSHELL;
    BOOL OldAltShell = Old->SafeBoot && Old->SafeMode == SAFE_ALTSHELL;
    DWORD Error = ERROR_SUCCESS;

    if (New->SafeBoot != Old->SafeBoot || (New->SafeBoot && SafeValue[New->SafeMode] != SafeValue[Old->SafeMode]))
        Error = WriteInteger(&Entry->Id, BCDE_OSLOADER_SAFEBOOT, New->SafeBoot, SafeValue[New->SafeMode]);
    if (!Error)
        Error = WriteBool(&Entry->Id, BCDE_OSLOADER_SAFEBOOTALTSHELL, AltShell, OldAltShell);
    if (!Error)
        Error = WriteBool(&Entry->Id, BCDE_OSLOADER_QUIETBOOT, New->NoGuiBoot, Old->NoGuiBoot);
    if (!Error)
        Error = WriteBool(&Entry->Id, BCDE_OSLOADER_BOOTLOG, New->BootLog, Old->BootLog);
    if (!Error)
        Error = WriteBool(&Entry->Id, BCDE_OSLOADER_BASEVIDEO, New->BaseVideo, Old->BaseVideo);
    if (!Error)
        Error = WriteBool(&Entry->Id, BCDE_OSLOADER_SOS, New->Sos, Old->Sos);
    if (!Error)
        Error = WriteBool(&Entry->Id, BCDE_OSLOADER_DEBUG, New->Debug, Old->Debug);
    if (!Error && (New->NumProcSet != Old->NumProcSet || New->NumProc != Old->NumProc))
        Error = WriteInteger(&Entry->Id, BCDE_OSLOADER_NUMPROC, New->NumProcSet, New->NumProc);
    return Error;
}

static VOID
ShowError(HWND hDlg, DWORD Error)
{
    WCHAR Format[256], Message[256], Text[600];
    PWSTR p;

    if (!FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, NULL, Error, 0,
                        Message, _countof(Message), NULL))
    {
        StringCchPrintfW(Message, _countof(Message), L"%lu", Error);
    }
    for (p = Message; *p; p++)
    {
        if (*p == L'\r' || *p == L'\n')
            *p = L' ';
    }
    if (!LoadStringW(hInst, IDS_BOOT_APPLY_FAILED, Format, _countof(Format)))
        StringCchCopyW(Format, _countof(Format), L"%s");
    StringCchPrintfW(Text, _countof(Text), Format, Message);
    MessageBoxW(GetParent(hDlg), Text, NULL, MB_ICONERROR | MB_OK);
}

BOOL
BootPageApply(VOID)
{
    BCD_VALUE Value = { 0 };
    WCHAR Text[40];
    DWORD Error = ERROR_SUCCESS;
    ULONG i;

    if (!Store || !IsDirty())
        return TRUE;

    if (Timeout != OriginalTimeout)
        Error = WriteInteger(&BootMgrId, BCDE_BOOTMGR_TIMEOUT, TRUE, Timeout);
    if (!Error && !IsEqualGUID(&DefaultId, &OriginalDefaultId))
    {
        BcdGuidToString(&DefaultId, Text, _countof(Text));
        Value.Format = BCD_FORMAT_OBJECT;
        Value.String = Text;
        Value.Length = (ULONG)wcslen(Text) + 1;
        Error = BcdSetElement(Store, &BootMgrId, BCDE_BOOTMGR_DEFAULT, &Value);
    }
    for (i = 0; !Error && i < EntryCount; i++)
        Error = WriteEntry(&Entries[i]);
    if (!Error)
        Error = BcdFlushStore(Store);
    if (Error)
    {
        ShowError(hBootPage, Error);
        return FALSE;
    }

    OriginalTimeout = Timeout;
    OriginalDefaultId = DefaultId;
    for (i = 0; i < EntryCount; i++)
        Entries[i].Original = Entries[i].Current;
    NotifyChanged();
    return TRUE;
}

BOOL
BootPageIsFreeLoaderStore(VOID)
{
    BCD_PROVIDER_KIND Kind;
    BCD_SELECTION Selection;
    PCWSTR Path;

    if (!Store)
        return FALSE;
    BcdGetStoreInfo(Store, &Kind, &Path, &Selection);
    return Kind == BcdProviderFreeLoader;
}

/* ---- advanced options ---- */

static INT_PTR CALLBACK
AdvancedDlgProc(HWND hDlg, UINT message, WPARAM wParam, LPARAM lParam)
{
    BOOT_ENTRY *Entry = (BOOT_ENTRY *)GetWindowLongPtrW(hDlg, DWLP_USER);
    SYSTEM_INFO Info;
    WCHAR Text[16];
    ULONG i, Max;
    LRESULT Sel;

    switch (message)
    {
    case WM_INITDIALOG:
        Entry = (BOOT_ENTRY *)lParam;
        SetWindowLongPtrW(hDlg, DWLP_USER, (LONG_PTR)Entry);
        GetSystemInfo(&Info);
        Max = max(Info.dwNumberOfProcessors, Entry->Current.NumProc);
        for (i = 1; i <= Max; i++)
        {
            StringCchPrintfW(Text, _countof(Text), L"%lu", i);
            SendDlgItemMessageW(hDlg, IDC_BOOT_NUMPROC_LIST, CB_ADDSTRING, 0, (LPARAM)Text);
        }
        CheckDlgButton(hDlg, IDC_BOOT_NUMPROC, Entry->Current.NumProcSet ? BST_CHECKED : BST_UNCHECKED);
        SendDlgItemMessageW(hDlg, IDC_BOOT_NUMPROC_LIST, CB_SETCURSEL,
                            Entry->Current.NumProcSet ? Entry->Current.NumProc - 1 : Max - 1, 0);
        EnableWindow(GetDlgItem(hDlg, IDC_BOOT_NUMPROC_LIST), Entry->Current.NumProcSet);
        CheckDlgButton(hDlg, IDC_BOOT_DEBUG, Entry->Current.Debug ? BST_CHECKED : BST_UNCHECKED);
        return TRUE;

    case WM_COMMAND:
        switch (LOWORD(wParam))
        {
        case IDC_BOOT_NUMPROC:
            EnableWindow(GetDlgItem(hDlg, IDC_BOOT_NUMPROC_LIST),
                         IsDlgButtonChecked(hDlg, IDC_BOOT_NUMPROC) == BST_CHECKED);
            break;
        case IDOK:
            Entry->Current.NumProcSet = IsDlgButtonChecked(hDlg, IDC_BOOT_NUMPROC) == BST_CHECKED;
            Sel = SendDlgItemMessageW(hDlg, IDC_BOOT_NUMPROC_LIST, CB_GETCURSEL, 0, 0);
            Entry->Current.NumProc = Entry->Current.NumProcSet && Sel != CB_ERR ? (ULONG)Sel + 1 : 0;
            Entry->Current.Debug = IsDlgButtonChecked(hDlg, IDC_BOOT_DEBUG) == BST_CHECKED;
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

/* ---- page ---- */

static VOID
InitializePage(HWND hDlg)
{
    WCHAR Format[128], Text[MAX_PATH + 160], Kind[64];
    BCD_PROVIDER_KIND ProviderKind;
    BCD_SELECTION Selection;
    PCWSTR Path;
    UINT Id;

    LoadStore();
    if (!Store)
    {
        if (!LoadStringW(hInst, IDS_BOOT_STORE_UNAVAILABLE, Format, _countof(Format)))
            StringCchCopyW(Format, _countof(Format), L"%lu");
        StringCchPrintfW(Text, _countof(Text), Format, StoreError);
        SetDlgItemTextW(hDlg, IDC_BOOT_PROVIDER, Text);
        for (Id = IDC_BOOT_LIST; Id <= IDC_BOOT_ADVANCED; Id++)
            EnableWindow(GetDlgItem(hDlg, Id), FALSE);
        return;
    }

    BcdGetStoreInfo(Store, &ProviderKind, &Path, &Selection);
    LoadStringW(hInst, ProviderKind == BcdProviderFreeLoader ? IDS_BOOT_PROVIDER_FREELDR : IDS_BOOT_PROVIDER_HIVE,
                Kind, _countof(Kind));
    if (!LoadStringW(hInst, IDS_BOOT_PROVIDER, Format, _countof(Format)))
        StringCchCopyW(Format, _countof(Format), L"%s (%s)");
    StringCchPrintfW(Text, _countof(Text), Format, Kind, Path ? Path : L"");
    SetDlgItemTextW(hDlg, IDC_BOOT_PROVIDER, Text);

    SendDlgItemMessageW(hDlg, IDC_BOOT_TIMEOUT, EM_LIMITTEXT, 3, 0);
    Loading = TRUE;
    SetDlgItemInt(hDlg, IDC_BOOT_TIMEOUT, Timeout, FALSE);
    Loading = FALSE;
    FillList(hDlg);
    ShowEntry(hDlg);
}

INT_PTR CALLBACK
BootPageWndProc(HWND hDlg, UINT message, WPARAM wParam, LPARAM lParam)
{
    BOOL Translated;
    UINT Value;
    INT Index;

    UNREFERENCED_PARAMETER(lParam);

    switch (message)
    {
    case WM_INITDIALOG:
        hBootPage = hDlg;
        SetWindowPos(hDlg, NULL, 10, 32, 0, 0, SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_NOSIZE | SWP_NOZORDER);
        InitializePage(hDlg);
        return TRUE;

    case WM_COMMAND:
        switch (LOWORD(wParam))
        {
        case IDC_BOOT_LIST:
            if (HIWORD(wParam) == LBN_SELCHANGE)
                ShowEntry(hDlg);
            break;

        case IDC_BOOT_SET_DEFAULT:
            Index = GetSelectedEntry(hDlg);
            if (Index >= 0)
            {
                DefaultId = Entries[Index].Id;
                HaveDefault = TRUE;
                FillList(hDlg);
                ShowEntry(hDlg);
                NotifyChanged();
            }
            break;

        case IDC_BOOT_ADVANCED:
            Index = GetSelectedEntry(hDlg);
            if (Index >= 0 &&
                DialogBoxParamW(hInst, MAKEINTRESOURCEW(IDD_BOOT_ADVANCED), GetParent(hDlg), AdvancedDlgProc,
                                (LPARAM)&Entries[Index]) == IDOK)
            {
                NotifyChanged();
            }
            break;

        case IDC_BOOT_TIMEOUT:
            if (HIWORD(wParam) == EN_CHANGE && !Loading)
            {
                Value = GetDlgItemInt(hDlg, IDC_BOOT_TIMEOUT, &Translated, FALSE);
                if (Translated)
                {
                    Timeout = Value;
                    NotifyChanged();
                }
            }
            break;

        case IDC_BOOT_SAFEBOOT:
        case IDC_BOOT_SAFE_MINIMAL:
        case IDC_BOOT_SAFE_ALTSHELL:
        case IDC_BOOT_SAFE_DSREPAIR:
        case IDC_BOOT_SAFE_NETWORK:
        case IDC_BOOT_NOGUIBOOT:
        case IDC_BOOT_BOOTLOG:
        case IDC_BOOT_BASEVIDEO:
        case IDC_BOOT_SOS:
            if (HIWORD(wParam) == BN_CLICKED)
            {
                CollectEntry(hDlg);
                NotifyChanged();
            }
            break;
        }
        break;

    case WM_DESTROY:
        if (Store)
            BcdCloseStore(Store);
        Store = NULL;
        if (Entries)
            HeapFree(GetProcessHeap(), 0, Entries);
        Entries = NULL;
        EntryCount = 0;
        break;
    }
    return FALSE;
}
