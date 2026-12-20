/*
 * PROJECT:     Orosi Applications
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Display and change the advanced audit policy (AUDITPOL)
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include <wchar.h>
#include <wctype.h>
#include <string.h>

#include <windows.h>
#include <ntsecapi.h>

#include <string>
#include <vector>

#include "resource.h"

namespace
{

/* Console output without CRT stdio, as icacls does it (one runtime per module) */
void ConPuts(const std::wstring& Text)
{
    HANDLE Handle = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD Mode, Written;

    if (!Handle || Handle == INVALID_HANDLE_VALUE || Text.empty())
        return;
    if (GetConsoleMode(Handle, &Mode))
    {
        WriteConsoleW(Handle, Text.c_str(), static_cast<DWORD>(Text.size()), &Written, nullptr);
        return;
    }

    std::wstring Lines;
    for (size_t i = 0; i < Text.size(); i++)
    {
        if (Text[i] == L'\n' && (i == 0 || Text[i - 1] != L'\r'))
            Lines += L'\r';
        Lines += Text[i];
    }
    UINT CodePage = GetConsoleOutputCP();
    if (!CodePage)
        CodePage = CP_OEMCP;
    int Size = WideCharToMultiByte(CodePage, 0, Lines.c_str(), static_cast<int>(Lines.size()), nullptr, 0, nullptr, nullptr);
    if (Size <= 0)
        return;
    std::string Bytes(static_cast<size_t>(Size), '\0');
    WideCharToMultiByte(CodePage, 0, Lines.c_str(), static_cast<int>(Lines.size()), &Bytes[0], Size, nullptr, nullptr);
    WriteFile(Handle, Bytes.data(), static_cast<DWORD>(Bytes.size()), &Written, nullptr);
}

std::wstring LoadText(UINT Id)
{
    PCWSTR Resource = nullptr;
    static const struct { UINT Id, More; } Continued[] = { IDS_CONTINUED };
    int Length = LoadStringW(GetModuleHandleW(nullptr), Id, reinterpret_cast<PWSTR>(&Resource), 0);
    std::wstring Text = Length > 0 ? std::wstring(Resource, static_cast<size_t>(Length)) : std::wstring();

    for (const auto& Entry : Continued)
    {
        if (Entry.Id == Id)
            Text += LoadText(Entry.More);
    }
    return Text;
}

std::wstring Hex8(ULONG Value)
{
    static const WCHAR Digits[] = L"0123456789ABCDEF";
    std::wstring Text(8, L'0');
    for (int i = 7; i >= 0; i--, Value >>= 4)
        Text[static_cast<size_t>(i)] = Digits[Value & 0xF];
    return Text;
}

/* Replaces the first %<conversion> of Format, which is the only one the table strings use */
std::wstring Fill(const std::wstring& Format, const std::wstring& Value)
{
    size_t At = Format.find(L'%');
    if (At == std::wstring::npos)
        return Format;
    size_t End = At + 1;
    while (End < Format.size() && !iswalpha(Format[End]))
        End++;
    if (End < Format.size() && Format[End] == L'l')
        End++;
    return Format.substr(0, At) + Value + Format.substr(End + 1);
}

std::wstring Pad(const std::wstring& Text, size_t Width)
{
    return Text.size() >= Width ? Text : Text + std::wstring(Width - Text.size(), L' ');
}

void PrintError(DWORD Error)
{
    PWSTR Message = nullptr;
    std::wstring Text;

    if (FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                       nullptr, Error, 0, reinterpret_cast<PWSTR>(&Message), 0, nullptr) && Message)
    {
        Text = Message;
        LocalFree(Message);
    }
    ConPuts(Fill(Fill(LoadText(IDS_ERROR), Hex8(Error)), Text));
}

int Fail(DWORD Error, bool WithUsage)
{
    if (WithUsage)
        ConPuts(LoadText(IDS_USAGE));
    PrintError(Error);
    return static_cast<int>(Error);
}

int Fail(DWORD Error)
{
    return Fail(Error, Error == ERROR_INVALID_PARAMETER);
}

std::wstring GuidText(const GUID& Guid)
{
    std::wstring Text = L"{" + Hex8(Guid.Data1) + L"-" + Hex8(Guid.Data2).substr(4) + L"-" + Hex8(Guid.Data3).substr(4) + L"-";
    for (int i = 0; i < 8; i++)
    {
        if (i == 2)
            Text += L'-';
        Text += Hex8(Guid.Data4[i]).substr(6);
    }
    return Text + L"}";
}

bool ParseGuid(const std::wstring& Text, GUID& Guid)
{
    /* {xxxxxxxx-xxxx-xxxx-xxxx-xxxxxxxxxxxx} */
    static const size_t Dashes[] = { 9, 14, 19, 24 };
    if (Text.size() != 38 || Text.front() != L'{' || Text.back() != L'}')
        return false;
    for (size_t Dash : Dashes)
    {
        if (Text[Dash] != L'-')
            return false;
    }
    std::wstring Hex;
    for (size_t i = 1; i < 37; i++)
    {
        if (i == 9 || i == 14 || i == 19 || i == 24)
            continue;
        if (!iswxdigit(Text[i]))
            return false;
        Hex += Text[i];
    }
    auto Field = [&Hex](size_t At, size_t Digits) {
        ULONG Value = 0;
        for (size_t i = 0; i < Digits; i++)
        {
            WCHAR c = Hex[At + i];
            Value = Value * 16 + static_cast<ULONG>(iswdigit(c) ? c - L'0' : (towupper(c) - L'A' + 10));
        }
        return Value;
    };
    Guid.Data1 = Field(0, 8);
    Guid.Data2 = static_cast<USHORT>(Field(8, 4));
    Guid.Data3 = static_cast<USHORT>(Field(12, 4));
    for (size_t i = 0; i < 8; i++)
        Guid.Data4[i] = static_cast<UCHAR>(Field(16 + i * 2, 2));
    return true;
}

bool SameGuid(const GUID& a, const GUID& b)
{
    return memcmp(&a, &b, sizeof(GUID)) == 0;
}

bool SameText(const std::wstring& a, PCWSTR b)
{
    return _wcsicmp(a.c_str(), b) == 0;
}

/* The policy model, from the advapi32 enumeration and lookup API */
struct SubCategory
{
    GUID Guid;
    std::wstring Name;
};

struct Category
{
    GUID Guid;
    std::wstring Name;
    std::vector<SubCategory> Subs;      /* enumeration (GUID) order: /list */
    std::vector<size_t> ShowOrder;      /* /get and /backup order (GUID order; Win11's is not stable) */
};

/* Why LoadModel came back empty: every command needs the model, so it fails with this */
DWORD ModelError = ERROR_INVALID_FUNCTION;

std::vector<Category> LoadModel()
{
    std::vector<Category> Model;
    GUID *Categories = nullptr;
    ULONG Count = 0;

    if (!AuditEnumerateCategories(&Categories, &Count))
    {
        ModelError = GetLastError();
        return Model;
    }
    for (ULONG c = 0; c < Count; c++)
    {
        Category Cat;
        PWSTR Name = nullptr;
        GUID *Subs = nullptr;
        ULONG SubCount = 0;

        Cat.Guid = Categories[c];
        if (AuditLookupCategoryNameW(&Cat.Guid, &Name))
        {
            Cat.Name = Name;
            AuditFree(Name);
        }
        if (!AuditEnumerateSubCategories(&Cat.Guid, FALSE, &Subs, &SubCount))
        {
            ModelError = GetLastError();
            AuditFree(Categories);
            return std::vector<Category>();
        }
        {
            for (ULONG s = 0; s < SubCount; s++)
            {
                SubCategory Sub = { Subs[s], L"" };
                if (AuditLookupSubCategoryNameW(&Sub.Guid, &Name))
                {
                    Sub.Name = Name;
                    AuditFree(Name);
                }
                Cat.Subs.push_back(Sub);
            }
            AuditFree(Subs);
        }

        for (size_t i = 0; i < Cat.Subs.size(); i++)
            Cat.ShowOrder.push_back(i);
        Model.push_back(Cat);
    }
    AuditFree(Categories);
    return Model;
}

/* A selected policy element: a whole category (Sub < 0) or one subcategory */
struct Selection
{
    size_t Cat;
    long Sub;
};

std::vector<std::wstring> SplitList(const std::wstring& Value)
{
    std::vector<std::wstring> Items;
    size_t Start = 0;
    for (;;)
    {
        size_t Comma = Value.find(L',', Start);
        std::wstring Item = Value.substr(Start, Comma == std::wstring::npos ? std::wstring::npos : Comma - Start);
        while (!Item.empty() && Item.front() == L' ')
            Item.erase(Item.begin());
        while (!Item.empty() && Item.back() == L' ')
            Item.pop_back();
        Items.push_back(Item);
        if (Comma == std::wstring::npos)
            break;
        Start = Comma + 1;
    }
    return Items;
}

bool SelectCategories(const std::vector<Category>& Model, const std::wstring& Value, std::vector<Selection>& Out)
{
    for (const std::wstring& Item : SplitList(Value))
    {
        GUID Guid = {};
        bool Found = false;

        if (Item == L"*")
        {
            for (size_t c = 0; c < Model.size(); c++)
                Out.push_back({ c, -1 });
            continue;
        }
        bool IsGuid = ParseGuid(Item, Guid);
        for (size_t c = 0; c < Model.size() && !Found; c++)
        {
            if (IsGuid ? SameGuid(Guid, Model[c].Guid) : SameText(Item, Model[c].Name.c_str()))
            {
                Out.push_back({ c, -1 });
                Found = true;
            }
        }
        if (!Found)
            return false;
    }
    return true;
}

bool SelectSubCategories(const std::vector<Category>& Model, const std::wstring& Value, std::vector<Selection>& Out)
{
    for (const std::wstring& Item : SplitList(Value))
    {
        GUID Guid = {};
        bool Found = false;
        bool IsGuid = ParseGuid(Item, Guid);

        for (size_t c = 0; c < Model.size() && !Found; c++)
        {
            for (size_t s = 0; s < Model[c].Subs.size() && !Found; s++)
            {
                const SubCategory& Sub = Model[c].Subs[s];
                if (IsGuid ? SameGuid(Guid, Sub.Guid) : SameText(Item, Sub.Name.c_str()))
                {
                    Out.push_back({ c, static_cast<long>(s) });
                    Found = true;
                }
            }
        }
        if (!Found)
            return false;
    }
    return true;
}

/* The subcategories a selection covers, in the /get order */
std::vector<Selection> Expand(const std::vector<Category>& Model, const std::vector<Selection>& Selected)
{
    std::vector<Selection> Subs;
    for (const Selection& Item : Selected)
    {
        if (Item.Sub >= 0)
        {
            Subs.push_back(Item);
            continue;
        }
        for (size_t s : Model[Item.Cat].ShowOrder)
            Subs.push_back({ Item.Cat, static_cast<long>(s) });
    }
    return Subs;
}

UINT SettingText(ULONG Auditing)
{
    if (Auditing & POLICY_AUDIT_EVENT_NONE)
        Auditing = 0;
    switch (Auditing & (POLICY_AUDIT_EVENT_SUCCESS | POLICY_AUDIT_EVENT_FAILURE))
    {
        case POLICY_AUDIT_EVENT_SUCCESS: return IDS_AUDIT_SUCCESS;
        case POLICY_AUDIT_EVENT_FAILURE: return IDS_AUDIT_FAILURE;
        case POLICY_AUDIT_EVENT_SUCCESS | POLICY_AUDIT_EVENT_FAILURE: return IDS_AUDIT_BOTH;
        default: return IDS_AUDIT_NONE;
    }
}

/* Current flags (0..3) of the given subcategories */
bool QueryPolicy(const std::vector<Category>& Model, const std::vector<Selection>& Subs, std::vector<ULONG>& Flags, DWORD& Error)
{
    std::vector<GUID> Guids;
    PAUDIT_POLICY_INFORMATION Info = nullptr;

    Flags.clear();
    if (Subs.empty())
        return true;
    for (const Selection& Item : Subs)
        Guids.push_back(Model[Item.Cat].Subs[static_cast<size_t>(Item.Sub)].Guid);
    if (!AuditQuerySystemPolicy(Guids.data(), static_cast<ULONG>(Guids.size()), &Info))
    {
        Error = GetLastError();
        return false;
    }
    for (size_t i = 0; i < Guids.size(); i++)
    {
        ULONG Value = Info[i].AuditingInformation;
        Flags.push_back((Value & POLICY_AUDIT_EVENT_NONE) ? 0 : (Value & (POLICY_AUDIT_EVENT_SUCCESS | POLICY_AUDIT_EVENT_FAILURE)));
    }
    AuditFree(Info);
    return true;
}

bool SetPolicy(const std::vector<Category>& Model, const std::vector<Selection>& Subs, const std::vector<ULONG>& Flags, DWORD& Error)
{
    std::vector<AUDIT_POLICY_INFORMATION> Info;

    for (size_t i = 0; i < Subs.size(); i++)
    {
        AUDIT_POLICY_INFORMATION Item = {};
        Item.AuditSubCategoryGuid = Model[Subs[i].Cat].Subs[static_cast<size_t>(Subs[i].Sub)].Guid;
        Item.AuditCategoryGuid = Model[Subs[i].Cat].Guid;
        Item.AuditingInformation = POLICY_AUDIT_EVENT_NONE | Flags[i];
        Info.push_back(Item);
    }
    if (Info.empty())
        return true;
    if (!AuditSetSystemPolicy(Info.data(), static_cast<ULONG>(Info.size())))
    {
        Error = GetLastError();
        return false;
    }
    return true;
}

/* The auditing options, stored as LSA's registry values */
struct Option
{
    PCWSTR Name;
    bool Binary;
};

const Option Options[] =
{
    { L"CrashOnAuditFail", false },
    { L"FullPrivilegeAuditing", true },
    { L"AuditBaseObjects", false },
    { L"AuditBaseDirectories", false },
};

const WCHAR LsaKey[] = L"SYSTEM\\CurrentControlSet\\Control\\Lsa";

const Option *FindOption(const std::wstring& Name)
{
    for (const Option& Item : Options)
    {
        if (SameText(Name, Item.Name))
            return &Item;
    }
    return nullptr;
}

bool GetOption(const Option& Item)
{
    HKEY Key;
    DWORD Value = 0, Size = sizeof(Value), Type;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, LsaKey, 0, KEY_QUERY_VALUE, &Key) != ERROR_SUCCESS)
        return false;
    if (RegQueryValueExW(Key, Item.Name, nullptr, &Type, reinterpret_cast<BYTE*>(&Value), &Size) != ERROR_SUCCESS)
        Value = 0;
    RegCloseKey(Key);
    if (Item.Binary)
        Value &= 0xFF;
    return Value != 0;
}

DWORD SetOption(const Option& Item, bool Enable)
{
    HKEY Key;
    DWORD Value = Enable ? 1 : 0;
    BYTE Byte = Enable ? 1 : 0;
    LONG Error = RegOpenKeyExW(HKEY_LOCAL_MACHINE, LsaKey, 0, KEY_SET_VALUE, &Key);

    if (Error != ERROR_SUCCESS)
        return static_cast<DWORD>(Error);
    if (Item.Binary)
        Error = RegSetValueExW(Key, Item.Name, 0, REG_BINARY, &Byte, 1);
    else
        Error = RegSetValueExW(Key, Item.Name, 0, REG_DWORD, reinterpret_cast<BYTE*>(&Value), sizeof(Value));
    RegCloseKey(Key);
    return static_cast<DWORD>(Error);
}

std::wstring MachineName()
{
    WCHAR Name[MAX_COMPUTERNAME_LENGTH + 1];
    DWORD Size = sizeof(Name) / sizeof(Name[0]);
    return GetComputerNameW(Name, &Size) ? std::wstring(Name) : std::wstring();
}

/* The policy calls need SeSecurityPrivilege enabled in this process's token; a token without it gets 1314 */
DWORD EnableSecurityPrivilege()
{
    HANDLE Token;
    TOKEN_PRIVILEGES Privileges = { 1 };
    DWORD Error = ERROR_SUCCESS;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES, &Token))
        return GetLastError();
    if (!LookupPrivilegeValueW(nullptr, SE_SECURITY_NAME, &Privileges.Privileges[0].Luid))
    {
        Error = GetLastError();
    }
    else
    {
        Privileges.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
        if (!AdjustTokenPrivileges(Token, FALSE, &Privileges, 0, nullptr, nullptr))
            Error = GetLastError();
        else if (GetLastError() == ERROR_NOT_ALL_ASSIGNED)
            Error = ERROR_PRIVILEGE_NOT_HELD;
    }
    CloseHandle(Token);
    return Error;
}

/* A parsed switch: /name or /name:value */
struct Switch
{
    std::wstring Name;
    std::wstring Value;
    bool HasValue;
};

std::vector<Switch> ParseSwitches(int argc, WCHAR* argv[], int First, bool& Ok)
{
    std::vector<Switch> Out;
    Ok = true;
    for (int i = First; i < argc; i++)
    {
        std::wstring Arg = argv[i];
        if (Arg.size() < 2 || (Arg[0] != L'/' && Arg[0] != L'-'))
        {
            Ok = false;
            break;
        }
        size_t Colon = Arg.find(L':');
        Switch Item;
        Item.Name = Arg.substr(1, Colon == std::wstring::npos ? std::wstring::npos : Colon - 1);
        Item.HasValue = Colon != std::wstring::npos;
        Item.Value = Item.HasValue ? Arg.substr(Colon + 1) : std::wstring();
        Out.push_back(Item);
    }
    return Out;
}

bool Has(const std::vector<Switch>& Switches, PCWSTR Name, const Switch** Found = nullptr)
{
    for (const Switch& Item : Switches)
    {
        if (SameText(Item.Name, Name))
        {
            if (Found)
                *Found = &Item;
            return true;
        }
    }
    return false;
}

bool OnlyKnown(const std::vector<Switch>& Switches, std::initializer_list<PCWSTR> Known)
{
    for (size_t i = 0; i < Switches.size(); i++)
    {
        for (size_t j = 0; j < i; j++)
        {
            if (SameText(Switches[i].Name, Switches[j].Name.c_str()))
                return false;
        }
    }
    for (const Switch& Item : Switches)
    {
        bool Ok = false;
        for (PCWSTR Name : Known)
            Ok = Ok || SameText(Item.Name, Name);
        if (!Ok)
            return false;
    }
    return true;
}

int CommandGet(const std::vector<Switch>& Switches)
{
    const Switch *Cat = nullptr, *Sub = nullptr, *Opt = nullptr, *User = nullptr;
    bool Report = Has(Switches, L"r");

    if (!OnlyKnown(Switches, { L"category", L"subcategory", L"option", L"user", L"sd", L"r" }))
        return Fail(ERROR_INVALID_PARAMETER, true);
    Has(Switches, L"category", &Cat);
    Has(Switches, L"subcategory", &Sub);
    Has(Switches, L"option", &Opt);
    Has(Switches, L"user", &User);

    if (Has(Switches, L"sd"))
        return Fail(ERROR_NOT_SUPPORTED);
    if (Opt)
    {
        const Option *Item = FindOption(Opt->Value);
        if (!Item)
            return Fail(ERROR_INVALID_PARAMETER, true);
        ConPuts(Pad(LoadText(IDS_HEADER_OPTION), 40) + LoadText(IDS_HEADER_VALUE) + L"\n");
        ConPuts(Pad(Opt->Value, 40) + LoadText(GetOption(*Item) ? IDS_ENABLED : IDS_DISABLED) + L"\n");
        return 0;
    }

    std::vector<Category> Model = LoadModel();
    if (Model.empty())
        return Fail(ModelError);
    std::vector<Selection> Selected;
    if ((!Cat && !Sub) ||
        (Cat && !SelectCategories(Model, Cat->Value, Selected)) ||
        (Sub && !SelectSubCategories(Model, Sub->Value, Selected)))
    {
        return Fail(ERROR_INVALID_PARAMETER, true);
    }
    if (User)
    {
        /* No per-user audit policy is stored on this system */
        ConPuts(LoadText(IDS_NO_USER_POLICY));
        return 0;
    }

    /*
     * Win11 lists named categories last-named first, and named subcategories grouped under their
     * categories (in first-named order), last-named first within a category.
     */
    std::vector<Selection> Ordered;
    for (auto Item = Selected.rbegin(); Item != Selected.rend(); ++Item)
    {
        if (Item->Sub < 0)
            Ordered.push_back(*Item);
    }
    std::vector<size_t> Groups;
    for (const Selection& Item : Selected)
    {
        bool Seen = false;
        for (size_t Group : Groups)
            Seen = Seen || Group == Item.Cat;
        if (Item.Sub >= 0 && !Seen)
            Groups.push_back(Item.Cat);
    }
    for (size_t Group : Groups)
    {
        for (auto Item = Selected.rbegin(); Item != Selected.rend(); ++Item)
        {
            if (Item->Sub >= 0 && Item->Cat == Group)
                Ordered.push_back(*Item);
        }
    }
    bool AllCategories = Cat && Cat->Value == L"*";
    if (AllCategories)
    {
        Ordered.clear();
        for (size_t c = 0; c < Model.size(); c++)
            Ordered.push_back({ c, -1 });
    }
    std::vector<Selection> Subs = Expand(Model, Ordered);
    std::vector<ULONG> Flags;
    DWORD Error = ERROR_SUCCESS;
    if (!QueryPolicy(Model, Subs, Flags, Error))
        return Fail(Error);

    if (Report)
    {
        std::wstring Machine = MachineName(), Target = LoadText(IDS_POLICY_TARGET);
        ConPuts(LoadText(IDS_CSV_GET));
        for (size_t i = 0; i < Subs.size(); i++)
        {
            const SubCategory& Item = Model[Subs[i].Cat].Subs[static_cast<size_t>(Subs[i].Sub)];
            ConPuts(Machine + L"," + Target + L"," + Item.Name + L"," + GuidText(Item.Guid) + L"," +
                    LoadText(SettingText(Flags[i])) + L",\n");
        }
        return 0;
    }

    ConPuts(LoadText(IDS_HEADER_POLICY));
    ConPuts(Pad(LoadText(IDS_HEADER_CATEGORY), 42) + LoadText(IDS_HEADER_SETTING) + L"\n");
    size_t Shown = static_cast<size_t>(-1);
    for (size_t i = 0; i < Subs.size(); i++)
    {
        if (Subs[i].Cat != Shown)
        {
            Shown = Subs[i].Cat;
            ConPuts(Model[Shown].Name + L"\n");
        }
        const SubCategory& Item = Model[Subs[i].Cat].Subs[static_cast<size_t>(Subs[i].Sub)];
        ConPuts(L"  " + Pad(Item.Name, 40) + LoadText(SettingText(Flags[i])) + L"\n");
    }
    return 0;
}

int CommandSet(const std::vector<Switch>& Switches)
{
    const Switch *Cat = nullptr, *Sub = nullptr, *Opt = nullptr, *Success = nullptr, *Failure = nullptr, *Value = nullptr;

    if (!OnlyKnown(Switches, { L"category", L"subcategory", L"option", L"value", L"success", L"failure",
                               L"user", L"include", L"exclude", L"sd" }))
    {
        return Fail(ERROR_INVALID_PARAMETER, true);
    }
    if (Has(Switches, L"user") || Has(Switches, L"sd"))
        return Fail(ERROR_NOT_SUPPORTED);
    Has(Switches, L"category", &Cat);
    Has(Switches, L"subcategory", &Sub);
    Has(Switches, L"option", &Opt);
    Has(Switches, L"success", &Success);
    Has(Switches, L"failure", &Failure);
    Has(Switches, L"value", &Value);

    auto Toggle = [](const Switch* Item, int& State) {
        if (!Item)
            return true;
        if (SameText(Item->Value, L"enable"))
            State = 1;
        else if (SameText(Item->Value, L"disable"))
            State = 0;
        else
            return false;
        return true;
    };

    if (Opt)
    {
        const Option *Item = FindOption(Opt->Value);
        int State = -1;
        if (!Item || !Value)
            return Fail(ERROR_INVALID_PARAMETER, true);
        if (!Toggle(Value, State))
            return Fail(ERROR_INVALID_PARAMETER);
        DWORD Error = SetOption(*Item, State == 1);
        if (Error != ERROR_SUCCESS)
            return Fail(Error);
        ConPuts(LoadText(IDS_SUCCESS));
        return 0;
    }

    std::vector<Category> Model = LoadModel();
    if (Model.empty())
        return Fail(ModelError);
    std::vector<Selection> Selected;
    int SuccessState = -1, FailureState = -1;
    if ((!Cat && !Sub) ||
        (Cat && !SelectCategories(Model, Cat->Value, Selected)) ||
        (Sub && !SelectSubCategories(Model, Sub->Value, Selected)) ||
        !Toggle(Success, SuccessState) || !Toggle(Failure, FailureState))
    {
        return Fail(ERROR_INVALID_PARAMETER);
    }

    std::vector<Selection> Subs = Expand(Model, Selected);
    std::vector<ULONG> Flags;
    DWORD Error = ERROR_SUCCESS;
    if (!QueryPolicy(Model, Subs, Flags, Error))
        return Fail(Error);
    for (ULONG& Item : Flags)
    {
        if (SuccessState >= 0)
            Item = SuccessState ? (Item | POLICY_AUDIT_EVENT_SUCCESS) : (Item & ~POLICY_AUDIT_EVENT_SUCCESS);
        if (FailureState >= 0)
            Item = FailureState ? (Item | POLICY_AUDIT_EVENT_FAILURE) : (Item & ~POLICY_AUDIT_EVENT_FAILURE);
    }
    if ((SuccessState >= 0 || FailureState >= 0) && !SetPolicy(Model, Subs, Flags, Error))
        return Fail(Error);
    ConPuts(LoadText(IDS_SUCCESS));
    return 0;
}

int CommandList(const std::vector<Switch>& Switches)
{
    const Switch *Cat = nullptr, *Sub = nullptr;
    bool Verbose = Has(Switches, L"v"), Report = Has(Switches, L"r");

    if (!OnlyKnown(Switches, { L"category", L"subcategory", L"user", L"v", L"r" }))
        return Fail(ERROR_INVALID_PARAMETER, true);
    Has(Switches, L"category", &Cat);
    Has(Switches, L"subcategory", &Sub);

    if (Has(Switches, L"user"))
    {
        /* No per-user audit policy is stored on this system */
        ConPuts(LoadText(IDS_USERS_DEFINED));
        return 0;
    }

    std::vector<Category> Model = LoadModel();
    if (Model.empty())
        return Fail(ModelError);
    if (Cat)
    {
        std::vector<Selection> Selected;
        if (Cat->HasValue && !Cat->Value.empty() && !SelectCategories(Model, Cat->Value, Selected))
            return Fail(ERROR_INVALID_PARAMETER);
        if (Selected.empty())
        {
            for (size_t c = 0; c < Model.size(); c++)
                Selected.push_back({ c, -1 });
        }
        /* Categories are listed by name */
        for (size_t i = 1; i < Selected.size(); i++)
        {
            for (size_t j = i; j > 0 && _wcsicmp(Model[Selected[j].Cat].Name.c_str(), Model[Selected[j - 1].Cat].Name.c_str()) < 0; j--)
                std::swap(Selected[j], Selected[j - 1]);
        }
        ConPuts(Report ? LoadText(IDS_CSV_LIST)
                       : Pad(LoadText(IDS_HEADER_CATEGORY), 40) + (Verbose ? LoadText(IDS_HEADER_GUID) : L"") + L"\n");
        for (const Selection& Item : Selected)
        {
            const Category& Entry = Model[Item.Cat];
            if (Report)
                ConPuts(Entry.Name + L"," + GuidText(Entry.Guid) + L"\n");
            else
                ConPuts(Pad(Entry.Name, 40) + (Verbose ? GuidText(Entry.Guid) : L"") + L"\n");
        }
        return 0;
    }
    if (Sub)
    {
        std::vector<Selection> Selected;
        if (!Sub->HasValue)
            return Fail(ERROR_INVALID_PARAMETER, true);
        if (!SelectCategories(Model, Sub->Value, Selected))
        {
            /* A subcategory where a category belongs is a syntax error to Win11; an unknown name is not */
            return Fail(ERROR_INVALID_PARAMETER);
        }
        ConPuts(Report ? LoadText(IDS_CSV_LIST)
                       : Pad(LoadText(IDS_HEADER_CATEGORY), 40) + (Verbose ? LoadText(IDS_HEADER_GUID) : L"") + L"\n");
        for (const Selection& Item : Selected)
        {
            const Category& Entry = Model[Item.Cat];
            if (Report)
                ConPuts(Entry.Name + L"," + GuidText(Entry.Guid) + L"\n");
            else
                ConPuts(Pad(Entry.Name, 40) + (Verbose ? GuidText(Entry.Guid) : L"") + L"\n");
            for (const SubCategory& Child : Entry.Subs)
            {
                if (Report)
                    ConPuts(L"  " + Child.Name + L"," + GuidText(Child.Guid) + L"\n");
                else
                    ConPuts(L"  " + Pad(Child.Name, 40) + (Verbose ? L"  " + GuidText(Child.Guid) : L"") + L"\n");
            }
        }
        return 0;
    }
    return Fail(ERROR_INVALID_PARAMETER, true);
}

/* Every subcategory, in the /get order */
std::vector<Selection> AllSubs(const std::vector<Category>& Model)
{
    std::vector<Selection> All;
    for (size_t c = 0; c < Model.size(); c++)
        All.push_back({ c, -1 });
    return Expand(Model, All);
}

int CommandBackup(const std::vector<Switch>& Switches)
{
    const Switch *File = nullptr;

    if (!OnlyKnown(Switches, { L"file" }))
        return Fail(ERROR_INVALID_PARAMETER, true);
    Has(Switches, L"file", &File);

    std::vector<Category> Model = LoadModel();
    if (Model.empty())
        return Fail(ModelError);
    std::vector<Selection> Subs = AllSubs(Model);
    std::vector<ULONG> Flags;
    DWORD Error = ERROR_SUCCESS;
    if (!QueryPolicy(Model, Subs, Flags, Error))
        return Fail(Error);

    std::wstring Machine = MachineName(), Target = LoadText(IDS_POLICY_TARGET);
    std::wstring Text = LoadText(IDS_CSV_BACKUP);
    for (size_t i = 0; i < Subs.size(); i++)
    {
        const SubCategory& Item = Model[Subs[i].Cat].Subs[static_cast<size_t>(Subs[i].Sub)];
        Text += Machine + L"," + Target + L"," + Item.Name + L"," + GuidText(Item.Guid) + L"," +
                LoadText(SettingText(Flags[i])) + L",," + static_cast<WCHAR>(L'0' + Flags[i]) + L"\n";
    }
    for (const Option& Item : Options)
    {
        bool On = GetOption(Item);
        Text += Machine + L",,Option:" + Item.Name + L",," + LoadText(On ? IDS_ENABLED : IDS_DISABLED) + L",," +
                (On ? L"1" : L"0") + L"\n";
    }
    /* Win11 always ends a backup with its global resource SACL rows; this system keeps none, so they are empty */
    for (PCWSTR Name : { L"FileGlobalSacl", L"RegistryGlobalSacl" })
        Text += Machine + L",," + Name + L",,,,\n";

    HANDLE Handle = CreateFileW(File ? File->Value.c_str() : L"", GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                FILE_ATTRIBUTE_NORMAL, nullptr);
    if (Handle == INVALID_HANDLE_VALUE)
    {
        Error = GetLastError();
        ConPuts(LoadText(IDS_OPEN_FAILED));
        return Fail(Error);
    }
    std::wstring Lines;
    for (WCHAR c : Text)
    {
        if (c == L'\n')
            Lines += L'\r';
        Lines += c;
    }
    int Size = WideCharToMultiByte(CP_ACP, 0, Lines.c_str(), static_cast<int>(Lines.size()), nullptr, 0, nullptr, nullptr);
    std::string Bytes(static_cast<size_t>(Size > 0 ? Size : 0), '\0');
    if (Size > 0)
        WideCharToMultiByte(CP_ACP, 0, Lines.c_str(), static_cast<int>(Lines.size()), &Bytes[0], Size, nullptr, nullptr);
    DWORD Written;
    BOOL Ok = WriteFile(Handle, Bytes.data(), static_cast<DWORD>(Bytes.size()), &Written, nullptr);
    Error = Ok ? ERROR_SUCCESS : GetLastError();
    CloseHandle(Handle);
    if (!Ok)
        return Fail(Error);
    ConPuts(LoadText(IDS_SUCCESS));
    return 0;
}

std::vector<std::wstring> SplitCsv(const std::wstring& Line)
{
    std::vector<std::wstring> Fields;
    size_t Start = 0;
    for (;;)
    {
        size_t Comma = Line.find(L',', Start);
        Fields.push_back(Line.substr(Start, Comma == std::wstring::npos ? std::wstring::npos : Comma - Start));
        if (Comma == std::wstring::npos)
            break;
        Start = Comma + 1;
    }
    return Fields;
}

int CommandRestore(const std::vector<Switch>& Switches)
{
    const Switch *File = nullptr;

    if (!OnlyKnown(Switches, { L"file" }))
        return Fail(ERROR_INVALID_PARAMETER, true);
    Has(Switches, L"file", &File);

    if (!File || File->Value.empty())
        return Fail(ERROR_FILE_NOT_FOUND);
    HANDLE Handle = CreateFileW(File->Value.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                FILE_ATTRIBUTE_NORMAL, nullptr);
    if (Handle == INVALID_HANDLE_VALUE)
        return Fail(GetLastError());
    std::string Bytes;
    char Buffer[4096];
    DWORD Read;
    BOOL ReadOk;
    while ((ReadOk = ReadFile(Handle, Buffer, sizeof(Buffer), &Read, nullptr)) && Read)
        Bytes.append(Buffer, Read);
    DWORD ReadError = ReadOk ? ERROR_SUCCESS : GetLastError();
    CloseHandle(Handle);
    /* a read or decode failure must not turn into restoring no auditing everywhere */
    if (ReadError != ERROR_SUCCESS)
        return Fail(ReadError);

    std::wstring Text;
    if (Bytes.size() >= 2 && static_cast<UCHAR>(Bytes[0]) == 0xFF && static_cast<UCHAR>(Bytes[1]) == 0xFE)
    {
        Text.assign(reinterpret_cast<const WCHAR*>(Bytes.data() + 2), (Bytes.size() - 2) / sizeof(WCHAR));
    }
    else
    {
        size_t Skip = (Bytes.size() >= 3 && Bytes.compare(0, 3, "\xEF\xBB\xBF") == 0) ? 3 : 0;
        UINT CodePage = Skip ? CP_UTF8 : CP_ACP;
        int Size = MultiByteToWideChar(CodePage, 0, Bytes.data() + Skip, static_cast<int>(Bytes.size() - Skip), nullptr, 0);
        if (Size > 0)
        {
            Text.resize(static_cast<size_t>(Size));
            Size = MultiByteToWideChar(CodePage, 0, Bytes.data() + Skip, static_cast<int>(Bytes.size() - Skip), &Text[0], Size);
        }
        if (Size <= 0 && Bytes.size() > Skip)
            return Fail(GetLastError());
    }

    std::vector<Category> Model = LoadModel();
    if (Model.empty())
        return Fail(ModelError);
    std::vector<Selection> Subs;
    std::vector<ULONG> Flags;
    std::vector<std::pair<const Option*, bool>> OptionValues;
    size_t Start = 0;
    bool Header = true;
    while (Start < Text.size())
    {
        size_t End = Text.find(L'\n', Start);
        std::wstring Line = Text.substr(Start, End == std::wstring::npos ? std::wstring::npos : End - Start);
        Start = End == std::wstring::npos ? Text.size() : End + 1;
        if (!Line.empty() && Line.back() == L'\r')
            Line.pop_back();
        if (Line.empty())
            continue;
        std::vector<std::wstring> Fields = SplitCsv(Line);
        if (Header)
        {
            /* the header names the backup columns (its text follows the language) */
            if (Fields.size() < 7)
                return Fail(ERROR_INVALID_DATA);
            Header = false;
            continue;
        }
        if (Fields.size() < 7)
            return Fail(ERROR_INVALID_DATA);
        if (Fields[2].compare(0, 7, L"Option:") == 0)
        {
            const Option *Item = FindOption(Fields[2].substr(7));
            if (!Item)
                return Fail(ERROR_INVALID_DATA);
            OptionValues.push_back({ Item, Fields[6] == L"1" });
            continue;
        }
        /* Win11 adds rows for its global resource SACLs, which this system does not keep */
        if (Fields[3].empty() && (Fields[2] == L"FileGlobalSacl" || Fields[2] == L"RegistryGlobalSacl"))
            continue;
        std::vector<Selection> One;
        if (!SelectSubCategories(Model, Fields[3], One) || Fields[6].size() != 1 || Fields[6][0] < L'0' || Fields[6][0] > L'3')
            return Fail(ERROR_INVALID_DATA);
        Subs.push_back(One[0]);
        Flags.push_back(static_cast<ULONG>(Fields[6][0] - L'0'));
    }

    if (Header)
        return Fail(ERROR_INVALID_DATA);

    /* A backup lists only audited subcategories: everything else is restored to no auditing */
    std::vector<Selection> All = AllSubs(Model);
    std::vector<ULONG> AllFlags(All.size(), 0);
    for (size_t i = 0; i < All.size(); i++)
    {
        for (size_t j = 0; j < Subs.size(); j++)
        {
            if (Subs[j].Cat == All[i].Cat && Subs[j].Sub == All[i].Sub)
                AllFlags[i] = Flags[j];
        }
    }
    DWORD Error = ERROR_SUCCESS;
    if (!SetPolicy(Model, All, AllFlags, Error))
        return Fail(Error);
    for (const auto& Item : OptionValues)
    {
        Error = SetOption(*Item.first, Item.second);
        if (Error != ERROR_SUCCESS)
            return Fail(Error);
    }
    ConPuts(LoadText(IDS_SUCCESS));
    return 0;
}

int CommandClear(const std::vector<Switch>& Switches)
{
    if (!OnlyKnown(Switches, { L"y" }))
        return Fail(ERROR_INVALID_PARAMETER, true);
    if (!Has(Switches, L"y"))
    {
        HANDLE Input = GetStdHandle(STD_INPUT_HANDLE);
        DWORD Mode, Read = 0;
        WCHAR Key = 0;
        INPUT_RECORD Record;

        ConPuts(LoadText(IDS_CLEAR_CONFIRM));
        /* only a key pressed at the console confirms: without one (no console, a read failure) nothing is cleared */
        if (GetConsoleMode(Input, &Mode))
        {
            SetConsoleMode(Input, 0);
            while (ReadConsoleInputW(Input, &Record, 1, &Read) && Read)
            {
                if (Record.EventType == KEY_EVENT && Record.Event.KeyEvent.bKeyDown &&
                    Record.Event.KeyEvent.uChar.UnicodeChar)
                {
                    Key = Record.Event.KeyEvent.uChar.UnicodeChar;
                    break;
                }
            }
            SetConsoleMode(Input, Mode);
        }
        /* N cancels, and so does Ctrl+C, which arrives as a character with processed input off */
        if (Key == 0 || Key == 3 || towupper(Key) == L'N')
        {
            ConPuts(L"\n");
            return 0;
        }
    }

    std::vector<Category> Model = LoadModel();
    if (Model.empty())
        return Fail(ModelError);
    std::vector<Selection> All = AllSubs(Model);
    std::vector<ULONG> None(All.size(), 0);
    DWORD Error = ERROR_SUCCESS;
    if (!SetPolicy(Model, All, None, Error))
        return Fail(Error);
    for (const Option& Item : Options)
    {
        Error = SetOption(Item, false);
        if (Error != ERROR_SUCCESS)
            return Fail(Error);
    }
    ConPuts(LoadText(IDS_SUCCESS));
    return 0;
}

int CommandRemove(const std::vector<Switch>& Switches)
{
    if (!OnlyKnown(Switches, { L"user", L"allusers" }) || Switches.empty())
        return Fail(ERROR_INVALID_PARAMETER, true);
    /* No per-user audit policy is stored on this system, so there is nothing to remove */
    ConPuts(LoadText(IDS_SUCCESS));
    return 0;
}

int CommandResourceSacl(const std::vector<Switch>& Switches)
{
    const Switch *Type = nullptr;

    if (!OnlyKnown(Switches, { L"view", L"type", L"user", L"set", L"remove", L"clear", L"success", L"failure",
                               L"access", L"condition" }))
    {
        return Fail(ERROR_INVALID_PARAMETER, true);
    }
    Has(Switches, L"type", &Type);
    if (Has(Switches, L"view") && Switches.size() == 2 && Type &&
        (SameText(Type->Value, L"File") || SameText(Type->Value, L"Key")))
    {
        ConPuts(LoadText(IDS_NO_GLOBAL_SACL));
        ConPuts(LoadText(IDS_SUCCESS));
        return 0;
    }
    if (Has(Switches, L"view") && !Type)
    {
        ConPuts(LoadText(IDS_USAGE_RESOURCESACL));
        return Fail(ERROR_INVALID_PARAMETER, false);
    }
    return Fail(ERROR_NOT_SUPPORTED);
}

} // namespace

int wmain(int argc, WCHAR* argv[])
{
    static const struct
    {
        PCWSTR Name;
        UINT Usage;
        int (*Run)(const std::vector<Switch>&);
    } Commands[] =
    {
        { L"get", IDS_USAGE_GET, CommandGet },
        { L"set", IDS_USAGE_SET, CommandSet },
        { L"list", IDS_USAGE_LIST, CommandList },
        { L"backup", IDS_USAGE_BACKUP, CommandBackup },
        { L"restore", IDS_USAGE_RESTORE, CommandRestore },
        { L"clear", IDS_USAGE_CLEAR, CommandClear },
        { L"remove", IDS_USAGE_REMOVE, CommandRemove },
        { L"resourceSACL", IDS_USAGE_RESOURCESACL, CommandResourceSacl },
    };

    if (argc < 2)
    {
        ConPuts(LoadText(IDS_USAGE));
        return 0;
    }
    std::wstring Command = argv[1];
    if (Command == L"/?" || Command == L"-?")
    {
        ConPuts(LoadText(IDS_USAGE));
        return 0;
    }
    for (const auto& Entry : Commands)
    {
        if (Command.size() < 2 || (Command[0] != L'/' && Command[0] != L'-') || !SameText(Command.substr(1), Entry.Name))
            continue;

        bool Ok;
        std::vector<Switch> Switches = ParseSwitches(argc, argv, 2, Ok);
        if (Has(Switches, L"?"))
        {
            ConPuts(LoadText(Entry.Usage));
            /* Win11 confirms the help of every command but /get and /list */
            if (Entry.Run != CommandGet && Entry.Run != CommandList)
                ConPuts(LoadText(IDS_SUCCESS));
            return 0;
        }
        if (!Ok)
            return Fail(ERROR_INVALID_PARAMETER, true);
        /* /list reads only names; every other command reads or writes the policy */
        DWORD Error = EnableSecurityPrivilege();
        if (Error != ERROR_SUCCESS && Entry.Run != CommandList)
            return Fail(Error);
        return Entry.Run(Switches);
    }
    return Fail(ERROR_INVALID_PARAMETER, true);
}
