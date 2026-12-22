/*
 * PROJECT:     Orosi Applications
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Display and change file access control lists (ICACLS)
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include <wchar.h>

#include <windef.h>
#include <winbase.h>
#include <winnls.h>
#include <aclapi.h>
#include <sddl.h>

#include <string>
#include <utility>
#include <vector>

#include <reactos/aclcanonical.h>

#include "resource.h"

namespace
{

/*
 * Console output without CRT stdio. The C++ runtime makes this a UCRT module, and conutils
 * brings msvcrt's stdio, so one module would hold FILE* state from two runtimes.
 */
enum ConStream
{
    StdOut,
    StdErr,
};

void ConPuts(ConStream Stream, const std::wstring& Text)
{
    HANDLE Handle = GetStdHandle(Stream == StdOut ? STD_OUTPUT_HANDLE : STD_ERROR_HANDLE);
    DWORD Mode, Written;

    if (!Handle || Handle == INVALID_HANDLE_VALUE || Text.empty())
        return;
    if (GetConsoleMode(Handle, &Mode))
    {
        WriteConsoleW(Handle, Text.c_str(), static_cast<DWORD>(Text.size()), &Written, nullptr);
        return;
    }

    /* Redirected: CRLF line ends in the console code page, as conutils writes them */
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

std::wstring ToText(PCWSTR Text)
{
    return Text ? Text : L"";
}

std::wstring ToText(ULONG Value)
{
    std::wstring Text;
    do
    {
        Text.insert(Text.begin(), static_cast<WCHAR>(L'0' + Value % 10));
        Value /= 10;
    } while (Value);
    return Text;
}

/* Replaces %s, %u and %lu in order; the message tables use no other conversions */
template <typename... Args>
std::wstring FormatText(const std::wstring& Format, const Args&... Arguments)
{
    const std::wstring Values[] = { ToText(Arguments)..., std::wstring() };
    std::wstring Text;
    size_t Next = 0;

    for (size_t i = 0; i < Format.size(); i++)
    {
        if (Format[i] != L'%' || i + 1 >= Format.size())
        {
            Text += Format[i];
            continue;
        }
        size_t Skip = Format.compare(i + 1, 2, L"lu") ? (Format[i + 1] == L's' || Format[i + 1] == L'u' ? 1 : 0) : 2;
        if (Format[i + 1] == L'%')
        {
            Text += L'%';
            i++;
        }
        else if (Skip && Next < sizeof...(Arguments))
        {
            Text += Values[Next++];
            i += Skip;
        }
        else
        {
            Text += Format[i];
        }
    }
    return Text;
}

std::wstring LoadText(UINT Id)
{
    PCWSTR Resource = nullptr;
    int Length = LoadStringW(GetModuleHandleW(nullptr), Id, reinterpret_cast<PWSTR>(&Resource), 0);
    return Length > 0 ? std::wstring(Resource, static_cast<size_t>(Length)) : std::wstring();
}

template <typename... Args>
void ConPrintf(ConStream Stream, PCWSTR Format, const Args&... Arguments)
{
    ConPuts(Stream, FormatText(Format, Arguments...));
}

void ConResPuts(ConStream Stream, UINT Id)
{
    ConPuts(Stream, LoadText(Id));
}

template <typename... Args>
void ConResPrintf(ConStream Stream, UINT Id, const Args&... Arguments)
{
    ConPuts(Stream, FormatText(LoadText(Id), Arguments...));
}

struct Options
{
    bool Recurse = false;
    bool ContinueOnError = false;
    bool LinkItself = false;
    bool Quiet = false;
};

Options g_Options;
ULONG g_Processed = 0;
ULONG g_Failed = 0;
DWORD g_LastError = ERROR_SUCCESS;
bool g_Stop = false;

class LocalBuffer
{
public:
    LocalBuffer() = default;
    LocalBuffer(const LocalBuffer&) = delete;
    LocalBuffer& operator=(const LocalBuffer&) = delete;
    ~LocalBuffer() { if (m_Data) LocalFree(m_Data); }
    PVOID* Address() { return &m_Data; }
    PVOID Get() const { return m_Data; }
private:
    PVOID m_Data = nullptr;
};

class FileHandle
{
public:
    explicit FileHandle(HANDLE Handle) : m_Handle(Handle) {}
    FileHandle(const FileHandle&) = delete;
    FileHandle& operator=(const FileHandle&) = delete;
    ~FileHandle() { if (Valid()) CloseHandle(m_Handle); }
    bool Valid() const { return m_Handle != INVALID_HANDLE_VALUE && m_Handle != nullptr; }
    HANDLE Get() const { return m_Handle; }
private:
    HANDLE m_Handle;
};

class FindHandle
{
public:
    explicit FindHandle(HANDLE Handle) : m_Handle(Handle) {}
    FindHandle(const FindHandle&) = delete;
    FindHandle& operator=(const FindHandle&) = delete;
    ~FindHandle() { if (Valid()) FindClose(m_Handle); }
    bool Valid() const { return m_Handle != INVALID_HANDLE_VALUE; }
    HANDLE Get() const { return m_Handle; }
private:
    HANDLE m_Handle;
};

struct NamedRight
{
    PCWSTR Name;
    ACCESS_MASK Mask;
};

/* Simple rights, tried in this order when a mask is written as a combination */
constexpr ACCESS_MASK RightsFull = FILE_ALL_ACCESS;
constexpr ACCESS_MASK RightsModify = 0x001301BF;
constexpr ACCESS_MASK RightsReadExecute = 0x001200A9;
constexpr ACCESS_MASK RightsRead = 0x00120089;
constexpr ACCESS_MASK RightsWrite = 0x00100116;
constexpr ACCESS_MASK RightsDelete = 0x00110000;

/* Specific rights, in the order ICACLS lists them */
constexpr NamedRight SpecificRights[] =
{
    { L"DE", DELETE },
    { L"RC", READ_CONTROL },
    { L"WDAC", WRITE_DAC },
    { L"WO", WRITE_OWNER },
    { L"S", SYNCHRONIZE },
    { L"AS", ACCESS_SYSTEM_SECURITY },
    { L"MA", MAXIMUM_ALLOWED },
    { L"GR", GENERIC_READ },
    { L"GW", GENERIC_WRITE },
    { L"GE", GENERIC_EXECUTE },
    { L"GA", GENERIC_ALL },
    { L"RD", FILE_READ_DATA },
    { L"WD", FILE_WRITE_DATA },
    { L"AD", FILE_APPEND_DATA },
    { L"REA", FILE_READ_EA },
    { L"WEA", FILE_WRITE_EA },
    { L"X", FILE_EXECUTE },
    { L"DC", FILE_DELETE_CHILD },
    { L"RA", FILE_READ_ATTRIBUTES },
    { L"WA", FILE_WRITE_ATTRIBUTES },
};

constexpr NamedRight LabelPolicies[] =
{
    { L"NW", SYSTEM_MANDATORY_LABEL_NO_WRITE_UP },
    { L"NR", SYSTEM_MANDATORY_LABEL_NO_READ_UP },
    { L"NX", SYSTEM_MANDATORY_LABEL_NO_EXECUTE_UP },
};

bool IsSubset(ACCESS_MASK Mask, ACCESS_MASK Part)
{
    return (Mask & Part) == Part;
}

std::wstring FormatList(ACCESS_MASK Mask, const NamedRight* Table, size_t Count)
{
    std::wstring Text;
    ACCESS_MASK Left = Mask;

    for (size_t i = 0; i < Count; i++)
    {
        if (!IsSubset(Mask, Table[i].Mask))
            continue;
        if (!Text.empty())
            Text += L',';
        Text += Table[i].Name;
        Left &= ~Table[i].Mask;
    }
    if (Left)
    {
        /* Formatted by hand: CRT printf here would pull a second C runtime into the module */
        std::wstring Hex;
        for (ACCESS_MASK Value = Left; Value; Value >>= 4)
            Hex.insert(Hex.begin(), L"0123456789abcdef"[Value & 0xF]);
        if (!Text.empty())
            Text += L',';
        Text += L"0x" + Hex;
    }
    return L"(" + Text + L")";
}

std::wstring FormatRights(ACCESS_MASK Mask)
{
    if (Mask == 0)
        return L"(N)";
    if (Mask == RightsFull)
        return L"(F)";

    /* Prefer a combination of simple rights when it covers the mask exactly */
    std::vector<PCWSTR> Parts;
    ACCESS_MASK Covered = 0;

    if (IsSubset(Mask, RightsModify))
    {
        Parts.push_back(L"M");
        Covered |= RightsModify;
    }
    else
    {
        if (IsSubset(Mask, RightsReadExecute))
        {
            Parts.push_back(L"RX");
            Covered |= RightsReadExecute;
        }
        else if (IsSubset(Mask, RightsRead))
        {
            Parts.push_back(L"R");
            Covered |= RightsRead;
        }
        if (IsSubset(Mask, RightsWrite))
        {
            Parts.push_back(L"W");
            Covered |= RightsWrite;
        }
        if (IsSubset(Mask, RightsDelete))
        {
            Parts.push_back(L"D");
            Covered |= RightsDelete;
        }
    }

    if (!Parts.empty() && Covered == Mask)
    {
        std::wstring Text = L"(";
        for (size_t i = 0; i < Parts.size(); i++)
        {
            if (i)
                Text += L',';
            Text += Parts[i];
        }
        return Text + L")";
    }

    return FormatList(Mask, SpecificRights, ARRAYSIZE(SpecificRights));
}

std::wstring FormatFlags(BYTE Flags)
{
    std::wstring Text;

    if (Flags & INHERITED_ACE)
        Text += L"(I)";
    if (Flags & OBJECT_INHERIT_ACE)
        Text += L"(OI)";
    if (Flags & CONTAINER_INHERIT_ACE)
        Text += L"(CI)";
    if (Flags & NO_PROPAGATE_INHERIT_ACE)
        Text += L"(NP)";
    if (Flags & INHERIT_ONLY_ACE)
        Text += L"(IO)";
    return Text;
}

std::wstring FormatSid(PSID Sid)
{
    WCHAR Name[256], Domain[256];
    DWORD NameLength = ARRAYSIZE(Name), DomainLength = ARRAYSIZE(Domain);
    SID_NAME_USE Use;

    if (LookupAccountSidW(nullptr, Sid, Name, &NameLength, Domain, &DomainLength, &Use))
    {
        if (Domain[0])
            return std::wstring(Domain) + L"\\" + Name;
        return Name;
    }

    LocalBuffer String;
    if (ConvertSidToStringSidW(Sid, reinterpret_cast<PWSTR*>(String.Address())))
        return static_cast<PCWSTR>(String.Get());
    return L"?";
}

/* Returns the text of one ACE, or an empty string for an ACE type ICACLS does not show */
std::wstring FormatAce(PACE_HEADER Header)
{
    PSID Sid;
    ACCESS_MASK Mask;
    bool Deny = false;
    bool Label = false;

    switch (Header->AceType)
    {
        case ACCESS_ALLOWED_ACE_TYPE:
        {
            auto Ace = reinterpret_cast<PACCESS_ALLOWED_ACE>(Header);
            Sid = &Ace->SidStart;
            Mask = Ace->Mask;
            break;
        }
        case ACCESS_DENIED_ACE_TYPE:
        {
            auto Ace = reinterpret_cast<PACCESS_DENIED_ACE>(Header);
            Sid = &Ace->SidStart;
            Mask = Ace->Mask;
            Deny = true;
            break;
        }
        case SYSTEM_MANDATORY_LABEL_ACE_TYPE:
        {
            auto Ace = reinterpret_cast<PSYSTEM_MANDATORY_LABEL_ACE>(Header);
            Sid = &Ace->SidStart;
            Mask = Ace->Mask;
            Label = true;
            break;
        }
        default:
            return std::wstring();
    }

    std::wstring Text = FormatSid(Sid) + L":" + FormatFlags(Header->AceFlags);
    if (Deny)
        Text += L"(DENY)";
    if (Label)
        Text += FormatList(Mask, LabelPolicies, ARRAYSIZE(LabelPolicies));
    else
        Text += FormatRights(Mask);
    return Text;
}

void AppendAces(PACL Acl, bool LabelsOnly, std::vector<std::wstring>& Lines)
{
    if (!Acl)
        return;

    for (DWORD i = 0; i < Acl->AceCount; i++)
    {
        PACE_HEADER Header;

        if (!GetAce(Acl, i, reinterpret_cast<PVOID*>(&Header)))
            break;
        if (LabelsOnly && Header->AceType != SYSTEM_MANDATORY_LABEL_ACE_TYPE)
            continue;

        std::wstring Text = FormatAce(Header);
        if (!Text.empty())
            Lines.push_back(Text);
    }
}

void PrintError(const std::wstring& Name, DWORD Error)
{
    LocalBuffer Message;

    std::wstring Text;

    if (FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                       nullptr, Error, 0, reinterpret_cast<PWSTR>(Message.Address()), 0, nullptr))
    {
        Text = static_cast<PCWSTR>(Message.Get());
    }
    while (!Text.empty() && (Text.back() == L'\n' || Text.back() == L'\r'))
        Text.pop_back();
    ConPrintf(StdErr, L"%s: %s\n", Name.c_str(), Text.c_str());
}

void Fail(const std::wstring& Name, DWORD Error)
{
    PrintError(Name, Error);
    g_Failed++;
    g_LastError = Error;
    if (!g_Options.ContinueOnError)
        g_Stop = true;
}

DWORD QuerySecurity(const std::wstring& Name, PACL* Dacl, PACL* Sacl, PSECURITY_DESCRIPTOR* Descriptor)
{
    constexpr SECURITY_INFORMATION Information = DACL_SECURITY_INFORMATION | LABEL_SECURITY_INFORMATION;

    /* The named query opens with READ_CONTROL alone, so a deny of SYNCHRONIZE does not hide the ACL */
    if (!g_Options.LinkItself)
    {
        /* Our aclapi.h takes LPWSTR here; the name is only read */
        return GetNamedSecurityInfoW(const_cast<PWSTR>(Name.c_str()), SE_FILE_OBJECT, Information,
                                     nullptr, nullptr, Dacl, Sacl, Descriptor);
    }

    FileHandle File(CreateFileW(Name.c_str(), READ_CONTROL,
                                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT,
                                nullptr));
    if (!File.Valid())
        return GetLastError();
    return GetSecurityInfo(File.Get(), SE_FILE_OBJECT, Information, nullptr, nullptr, Dacl, Sacl, Descriptor);
}

void DisplayObject(const std::wstring& Name)
{
    LocalBuffer Descriptor;
    PACL Dacl = nullptr, Sacl = nullptr;
    DWORD Error = QuerySecurity(Name, &Dacl, &Sacl,
                                reinterpret_cast<PSECURITY_DESCRIPTOR*>(Descriptor.Address()));
    if (Error != ERROR_SUCCESS)
    {
        Fail(Name, Error);
        return;
    }

    BOOL DaclPresent = FALSE, DaclDefaulted = FALSE;
    PACL PresentDacl = nullptr;
    GetSecurityDescriptorDacl(Descriptor.Get(), &DaclPresent, &PresentDacl, &DaclDefaulted);

    std::vector<std::wstring> Lines;
    AppendAces(Dacl, false, Lines);
    AppendAces(Sacl, true, Lines);

    ConPuts(StdOut, Name.c_str());
    if (!DaclPresent || !PresentDacl)
    {
        ConResPuts(StdOut, IDS_NO_PERMISSIONS);
        ConPuts(StdOut, L"\n");
        for (const auto& Line : Lines)
            ConPuts(StdOut, std::wstring(Name.size() + 1, L' ') + Line + L"\n");
    }
    else
    {
        for (size_t i = 0; i < Lines.size(); i++)
        {
            if (i == 0)
                ConPuts(StdOut, L" " + Lines[i] + L"\n");
            else
                ConPuts(StdOut, std::wstring(Name.size() + 1, L' ') + Lines[i] + L"\n");
        }
        if (Lines.empty())
            ConPuts(StdOut, L"\n");
    }
    ConPuts(StdOut, L"\n");
    g_Processed++;
}

enum class AceOperation
{
    Grant,
    GrantReplace,
    Deny,
    Remove,
    RemoveGrants,
    RemoveDenies,
};

struct AceRequest
{
    AceOperation Operation;
    std::vector<BYTE> Sid;
    ACCESS_MASK Mask;
    BYTE Flags;
};

enum class InheritanceChange
{
    None,
    Enable,
    DisableCopy,
    DisableRemove,
};

std::vector<AceRequest> g_Requests;
InheritanceChange g_Inheritance = InheritanceChange::None;

bool IsModifying()
{
    return !g_Requests.empty() || g_Inheritance != InheritanceChange::None;
}

PSID SidOf(const AceRequest& Request)
{
    return const_cast<PSID>(static_cast<const void*>(Request.Sid.data()));
}

/* A copy of Acl holding only the ACEs Keep accepts; ClearInherited turns inherited ACEs into explicit ones */
template <typename Predicate>
std::vector<BYTE> FilterAcl(PACL Acl, Predicate Keep, bool ClearInherited)
{
    std::vector<BYTE> Buffer(Acl ? Acl->AclSize : sizeof(ACL));
    PACL Result = reinterpret_cast<PACL>(Buffer.data());

    InitializeAcl(Result, static_cast<DWORD>(Buffer.size()), Acl ? Acl->AclRevision : ACL_REVISION);
    for (DWORD i = 0; Acl && i < Acl->AceCount; i++)
    {
        PACE_HEADER Header;

        if (!GetAce(Acl, i, reinterpret_cast<PVOID*>(&Header)) || !Keep(Header))
            continue;
        if (!AddAce(Result, Acl->AclRevision, MAXDWORD, Header, Header->AceSize))
            break;
        if (ClearInherited)
        {
            PACE_HEADER Added;
            if (GetAce(Result, Result->AceCount - 1, reinterpret_cast<PVOID*>(&Added)))
                Added->AceFlags &= ~INHERITED_ACE;
        }
    }
    return Buffer;
}

PSID AceSid(PACE_HEADER Header)
{
    switch (Header->AceType)
    {
        case ACCESS_ALLOWED_ACE_TYPE:
            return &reinterpret_cast<PACCESS_ALLOWED_ACE>(Header)->SidStart;
        case ACCESS_DENIED_ACE_TYPE:
            return &reinterpret_cast<PACCESS_DENIED_ACE>(Header)->SidStart;
        default:
            return nullptr;
    }
}

DWORD ApplyRequest(const AceRequest& Request, std::vector<BYTE>& Acl)
{
    PACL Current = reinterpret_cast<PACL>(Acl.data());

    /* REVOKE_ACCESS drops only allow ACEs, so every remove form filters by hand */
    if (Request.Operation == AceOperation::Remove || Request.Operation == AceOperation::RemoveGrants ||
        Request.Operation == AceOperation::RemoveDenies)
    {
        bool Grants = Request.Operation != AceOperation::RemoveDenies;
        bool Denies = Request.Operation != AceOperation::RemoveGrants;
        Acl = FilterAcl(Current, [&](PACE_HEADER Header)
        {
            PSID Sid = AceSid(Header);
            bool Typed = (Grants && Header->AceType == ACCESS_ALLOWED_ACE_TYPE) ||
                         (Denies && Header->AceType == ACCESS_DENIED_ACE_TYPE);
            return !(Typed && Sid && EqualSid(Sid, SidOf(Request)));
        }, false);
        return ERROR_SUCCESS;
    }

    EXPLICIT_ACCESS_W Entry = {};
    switch (Request.Operation)
    {
        case AceOperation::Grant: Entry.grfAccessMode = GRANT_ACCESS; break;
        case AceOperation::GrantReplace: Entry.grfAccessMode = SET_ACCESS; break;
        case AceOperation::Deny: Entry.grfAccessMode = DENY_ACCESS; break;
        default: Entry.grfAccessMode = REVOKE_ACCESS; break;
    }
    Entry.grfAccessPermissions = Request.Mask;
    Entry.grfInheritance = Request.Flags;
    Entry.Trustee.TrusteeForm = TRUSTEE_IS_SID;
    Entry.Trustee.TrusteeType = TRUSTEE_IS_UNKNOWN;
    Entry.Trustee.ptstrName = static_cast<LPWSTR>(SidOf(Request));

    PACL NewAcl = nullptr;
    DWORD Error = SetEntriesInAclW(1, &Entry, Current, &NewAcl);
    if (Error != ERROR_SUCCESS)
        return Error;

    Acl.assign(reinterpret_cast<BYTE*>(NewAcl), reinterpret_cast<BYTE*>(NewAcl) + NewAcl->AclSize);
    LocalFree(NewAcl);
    return ERROR_SUCCESS;
}

void ModifyObject(const std::wstring& Name)
{
    LocalBuffer Descriptor;
    PACL Dacl = nullptr;
    DWORD Error = GetNamedSecurityInfoW(const_cast<PWSTR>(Name.c_str()), SE_FILE_OBJECT,
                                        DACL_SECURITY_INFORMATION, nullptr, nullptr, &Dacl, nullptr,
                                        reinterpret_cast<PSECURITY_DESCRIPTOR*>(Descriptor.Address()));
    if (Error != ERROR_SUCCESS)
    {
        Fail(Name, Error);
        return;
    }

    /* Inherited ACEs are recomputed by the system; only explicit ones are written back */
    bool CopyInherited = g_Inheritance == InheritanceChange::DisableCopy;
    std::vector<BYTE> Acl = FilterAcl(Dacl, [&](PACE_HEADER Header)
    {
        return CopyInherited || !(Header->AceFlags & INHERITED_ACE);
    }, CopyInherited);

    for (const auto& Request : g_Requests)
    {
        Error = ApplyRequest(Request, Acl);
        if (Error != ERROR_SUCCESS)
        {
            Fail(Name, Error);
            return;
        }
    }

    SECURITY_INFORMATION Information = DACL_SECURITY_INFORMATION;
    if (g_Inheritance == InheritanceChange::Enable)
        Information |= UNPROTECTED_DACL_SECURITY_INFORMATION;
    else if (g_Inheritance != InheritanceChange::None)
        Information |= PROTECTED_DACL_SECURITY_INFORMATION;

    Error = SetNamedSecurityInfoW(const_cast<PWSTR>(Name.c_str()), SE_FILE_OBJECT, Information,
                                  nullptr, nullptr, reinterpret_cast<PACL>(Acl.data()), nullptr);
    if (Error != ERROR_SUCCESS)
    {
        Fail(Name, Error);
        return;
    }
    if (!g_Options.Quiet)
        ConResPrintf(StdOut, IDS_PROCESSED_FILE, Name.c_str());
    g_Processed++;
}

enum class Verb
{
    Default,    /* display, or modify when grants/denies/removes/inheritance are given */
    SetOwner,
    FindSid,
    Verify,
    Reset,
    SetIntegrity,
    Save,
    Restore,
};

Verb g_Verb = Verb::Default;
std::vector<BYTE> g_VerbSid;
ULONG g_Matches = 0;
DWORD g_IntegrityRid = 0;
DWORD g_IntegrityPolicy = 0;
BYTE g_IntegrityFlags = 0;
std::wstring g_AclFile;
std::wstring g_SaveBase;
std::wstring g_SaveText;
std::vector<std::pair<std::vector<BYTE>, std::vector<BYTE>>> g_Substitutes;

void EnablePrivilege(PCWSTR Name)
{
    HANDLE Token;
    TOKEN_PRIVILEGES Privileges = {};

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES, &Token))
        return;
    Privileges.PrivilegeCount = 1;
    if (LookupPrivilegeValueW(nullptr, Name, &Privileges.Privileges[0].Luid))
    {
        Privileges.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
        AdjustTokenPrivileges(Token, FALSE, &Privileges, 0, nullptr, nullptr);
    }
    CloseHandle(Token);
}

void Succeeded(const std::wstring& Name)
{
    if (!g_Options.Quiet)
        ConResPrintf(StdOut, IDS_PROCESSED_FILE, Name.c_str());
    g_Processed++;
}

void SetOwnerObject(const std::wstring& Name)
{
    DWORD Error = SetNamedSecurityInfoW(const_cast<PWSTR>(Name.c_str()), SE_FILE_OBJECT,
                                        OWNER_SECURITY_INFORMATION,
                                        const_cast<PSID>(static_cast<const void*>(g_VerbSid.data())),
                                        nullptr, nullptr, nullptr);
    if (Error != ERROR_SUCCESS)
        Fail(Name, Error);
    else
        Succeeded(Name);
}

/* Replaces the DACL with what the parent hands down: no explicit ACEs, inheritance on */
void ResetObject(const std::wstring& Name)
{
    ACL Empty;

    InitializeAcl(&Empty, sizeof(Empty), ACL_REVISION);
    DWORD Error = SetNamedSecurityInfoW(const_cast<PWSTR>(Name.c_str()), SE_FILE_OBJECT,
                                        DACL_SECURITY_INFORMATION | UNPROTECTED_DACL_SECURITY_INFORMATION,
                                        nullptr, nullptr, &Empty, nullptr);
    if (Error != ERROR_SUCCESS)
        Fail(Name, Error);
    else
        Succeeded(Name);
}

/* Writes one explicit label ACE; the label part of the SACL is replaced, audit ACEs stay */
void SetIntegrityObject(const std::wstring& Name)
{
    SID_IDENTIFIER_AUTHORITY Authority = SECURITY_MANDATORY_LABEL_AUTHORITY;
    BYTE SidBuffer[SECURITY_MAX_SID_SIZE];
    PSID Sid = SidBuffer;
    BYTE AclBuffer[sizeof(ACL) + sizeof(SYSTEM_MANDATORY_LABEL_ACE) + SECURITY_MAX_SID_SIZE];
    PACL Sacl = reinterpret_cast<PACL>(AclBuffer);
    DWORD Attributes = GetFileAttributesW(Name.c_str());
    BYTE Flags = g_IntegrityFlags;

    if (Attributes != INVALID_FILE_ATTRIBUTES && !(Attributes & FILE_ATTRIBUTE_DIRECTORY))
        Flags = 0;
    InitializeSid(Sid, &Authority, 1);
    *GetSidSubAuthority(Sid, 0) = g_IntegrityRid;
    InitializeAcl(Sacl, sizeof(AclBuffer), ACL_REVISION);
    if (!AddMandatoryAce(Sacl, ACL_REVISION, Flags, g_IntegrityPolicy, Sid))
    {
        Fail(Name, GetLastError());
        return;
    }

    DWORD Error = SetNamedSecurityInfoW(const_cast<PWSTR>(Name.c_str()), SE_FILE_OBJECT,
                                        LABEL_SECURITY_INFORMATION, nullptr, nullptr, nullptr, Sacl);
    if (Error != ERROR_SUCCESS)
        Fail(Name, Error);
    else
        Succeeded(Name);
}

/* /save: the name relative to the command's directory, then the DACL as SDDL */
void SaveObject(const std::wstring& Name)
{
    LocalBuffer Descriptor;
    LocalBuffer Sddl;
    PACL Dacl = nullptr;
    DWORD Error = GetNamedSecurityInfoW(const_cast<PWSTR>(Name.c_str()), SE_FILE_OBJECT,
                                        DACL_SECURITY_INFORMATION, nullptr, nullptr, &Dacl, nullptr,
                                        reinterpret_cast<PSECURITY_DESCRIPTOR*>(Descriptor.Address()));
    if (Error == ERROR_SUCCESS &&
        !ConvertSecurityDescriptorToStringSecurityDescriptorW(Descriptor.Get(), SDDL_REVISION_1,
                                                              DACL_SECURITY_INFORMATION,
                                                              reinterpret_cast<PWSTR*>(Sddl.Address()), nullptr))
    {
        Error = GetLastError();
    }
    if (Error != ERROR_SUCCESS)
    {
        Fail(Name, Error);
        return;
    }

    std::wstring Relative = Name;
    if (!g_SaveBase.empty() && !_wcsnicmp(Name.c_str(), g_SaveBase.c_str(), g_SaveBase.size()))
        Relative = Name.substr(g_SaveBase.size());
    g_SaveText += Relative + L"\r\n" + static_cast<PCWSTR>(Sddl.Get()) + L"\r\n";
    Succeeded(Name);
}

DWORD WriteAclFile()
{
    FileHandle File(CreateFileW(g_AclFile.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                FILE_ATTRIBUTE_NORMAL, nullptr));
    DWORD Written;

    if (!File.Valid())
        return GetLastError();
    DWORD Size = static_cast<DWORD>(g_SaveText.size() * sizeof(WCHAR));
    if (Size && !WriteFile(File.Get(), g_SaveText.data(), Size, &Written, nullptr))
        return GetLastError();
    return ERROR_SUCCESS;
}

/* A copy of Acl with the explicit ACEs only, each /substitute SID replaced; empty if it would not fit an ACL */
std::vector<BYTE> SubstituteAcl(PACL Acl)
{
    std::vector<BYTE> Out(sizeof(ACL));

    for (DWORD i = 0; Acl && i < Acl->AceCount; i++)
    {
        PACE_HEADER Header;
        PSID Sid;

        if (!GetAce(Acl, i, reinterpret_cast<PVOID*>(&Header)) || (Header->AceFlags & INHERITED_ACE))
            continue;
        const BYTE* Begin = reinterpret_cast<const BYTE*>(Header);
        std::vector<BYTE> Ace(Begin, Begin + Header->AceSize);
        if ((Sid = AceSid(Header)))
        {
            for (const auto& Pair : g_Substitutes)
            {
                if (!EqualSid(Sid, const_cast<PSID>(static_cast<const void*>(Pair.first.data()))))
                    continue;
                size_t SidOffset = static_cast<BYTE*>(Sid) - Begin;
                Ace.resize(SidOffset);
                Ace.insert(Ace.end(), Pair.second.begin(), Pair.second.end());
                if (Ace.size() > MAXWORD)
                    return {};
                reinterpret_cast<PACE_HEADER>(Ace.data())->AceSize = static_cast<WORD>(Ace.size());
                break;
            }
        }
        Out.insert(Out.end(), Ace.begin(), Ace.end());
        if (Out.size() > MAXWORD)
            return {};
    }

    PACL Result = reinterpret_cast<PACL>(Out.data());
    Result->AclRevision = Acl ? Acl->AclRevision : ACL_REVISION;
    Result->Sbz1 = 0;
    Result->AclSize = static_cast<WORD>(Out.size());
    Result->AceCount = 0;
    Result->Sbz2 = 0;
    for (size_t Offset = sizeof(ACL); Offset < Out.size(); Offset += reinterpret_cast<PACE_HEADER>(&Out[Offset])->AceSize)
        Result->AceCount++;
    return Out;
}

void RestoreObject(const std::wstring& Name, const std::wstring& Sddl)
{
    LocalBuffer Descriptor;
    BOOL Present = FALSE, Defaulted = FALSE;
    PACL Dacl = nullptr;
    SECURITY_DESCRIPTOR_CONTROL Control = 0;
    DWORD Revision;

    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(Sddl.c_str(), SDDL_REVISION_1,
                                                              reinterpret_cast<PSECURITY_DESCRIPTOR*>(Descriptor.Address()),
                                                              nullptr) ||
        !GetSecurityDescriptorDacl(Descriptor.Get(), &Present, &Dacl, &Defaulted))
    {
        Fail(Name, GetLastError());
        return;
    }
    /* A line without D: would set a NULL DACL, which is full access for everyone */
    if (!Present)
    {
        Fail(Name, ERROR_INVALID_DATA);
        return;
    }
    GetSecurityDescriptorControl(Descriptor.Get(), &Control, &Revision);

    SECURITY_INFORMATION Information = DACL_SECURITY_INFORMATION |
        ((Control & SE_DACL_PROTECTED) ? PROTECTED_DACL_SECURITY_INFORMATION : UNPROTECTED_DACL_SECURITY_INFORMATION);
    std::vector<BYTE> Acl;
    if (Dacl && (Acl = SubstituteAcl(Dacl)).empty())
    {
        Fail(Name, ERROR_INVALID_DATA);
        return;
    }

    DWORD Error = SetNamedSecurityInfoW(const_cast<PWSTR>(Name.c_str()), SE_FILE_OBJECT, Information,
                                        nullptr, nullptr, Acl.empty() ? nullptr : reinterpret_cast<PACL>(Acl.data()),
                                        nullptr);
    if (Error != ERROR_SUCCESS)
        Fail(Name, Error);
    else
        Succeeded(Name);
}

/* /restore: the ACL file holds name/SDDL line pairs, names relative to Directory */
void Restore(std::wstring Directory)
{
    FileHandle File(CreateFileW(g_AclFile.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!File.Valid())
    {
        Fail(g_AclFile, GetLastError());
        return;
    }

    LARGE_INTEGER Size;
    DWORD Read = 0;
    if (!GetFileSizeEx(File.Get(), &Size) || Size.QuadPart > 0x10000000)
    {
        Fail(g_AclFile, ERROR_INVALID_DATA);
        return;
    }
    std::wstring Text(static_cast<size_t>(Size.QuadPart) / sizeof(WCHAR), L'\0');
    if (!Text.empty() && !ReadFile(File.Get(), &Text[0], static_cast<DWORD>(Text.size() * sizeof(WCHAR)), &Read, nullptr))
    {
        Fail(g_AclFile, GetLastError());
        return;
    }
    Text.resize(Read / sizeof(WCHAR));
    if (!Text.empty() && Text[0] == 0xFEFF)
        Text.erase(0, 1);

    std::vector<std::wstring> Lines;
    size_t Start = 0;
    while (Start < Text.size())
    {
        size_t End = Text.find(L'\n', Start);
        std::wstring Line = Text.substr(Start, End == std::wstring::npos ? End : End - Start);
        if (!Line.empty() && Line.back() == L'\r')
            Line.pop_back();
        if (!Line.empty())
            Lines.push_back(Line);
        if (End == std::wstring::npos)
            break;
        Start = End + 1;
    }
    if (Lines.size() % 2)
    {
        Fail(g_AclFile, ERROR_INVALID_DATA);
        return;
    }

    while (!Directory.empty() && (Directory.back() == L'\\' || Directory.back() == L'/'))
        Directory.pop_back();
    for (size_t i = 0; i < Lines.size() && !g_Stop; i += 2)
        RestoreObject(Directory + L"\\" + Lines[i], Lines[i + 1]);
}

void InspectObject(const std::wstring& Name)
{
    LocalBuffer Descriptor;
    PACL Dacl = nullptr;
    DWORD Error = GetNamedSecurityInfoW(const_cast<PWSTR>(Name.c_str()), SE_FILE_OBJECT,
                                        DACL_SECURITY_INFORMATION, nullptr, nullptr, &Dacl, nullptr,
                                        reinterpret_cast<PSECURITY_DESCRIPTOR*>(Descriptor.Address()));
    if (Error != ERROR_SUCCESS)
    {
        Fail(Name, Error);
        return;
    }

    if (g_Verb == Verb::Verify)
    {
        if (Dacl && !AclLengthIsConsistent(Dacl))
        {
            ConResPrintf(StdOut, IDS_ACL_LENGTH, Name.c_str());
            g_Matches++;
        }
        else if (Dacl && !AclIsCanonical(Dacl, nullptr))
        {
            ConResPrintf(StdOut, IDS_NOT_CANONICAL, Name.c_str());
            g_Matches++;
        }
    }
    else
    {
        for (DWORD i = 0; Dacl && i < Dacl->AceCount; i++)
        {
            PACE_HEADER Header;
            PSID Sid;

            if (!GetAce(Dacl, i, reinterpret_cast<PVOID*>(&Header)) || !(Sid = AceSid(Header)))
                continue;
            if (EqualSid(Sid, const_cast<PSID>(static_cast<const void*>(g_VerbSid.data()))))
            {
                ConResPrintf(StdOut, IDS_SID_FOUND, Name.c_str());
                g_Matches++;
                break;
            }
        }
    }
    g_Processed++;
}

void ProcessObject(const std::wstring& Name)
{
    switch (g_Verb)
    {
        case Verb::SetOwner: SetOwnerObject(Name); break;
        case Verb::Reset: ResetObject(Name); break;
        case Verb::SetIntegrity: SetIntegrityObject(Name); break;
        case Verb::Save: SaveObject(Name); break;
        case Verb::FindSid:
        case Verb::Verify: InspectObject(Name); break;
        default:
            if (IsModifying())
                ModifyObject(Name);
            else
                DisplayObject(Name);
            break;
    }
}

bool HasWildcard(const std::wstring& Name)
{
    return Name.find_first_of(L"*?") != std::wstring::npos;
}

/* The directory part of a name, including its trailing separator */
std::wstring DirectoryPart(const std::wstring& Name)
{
    size_t Last = Name.find_last_of(L"\\/:");
    return Last == std::wstring::npos ? std::wstring() : Name.substr(0, Last + 1);
}

bool IsDotEntry(PCWSTR Name)
{
    return !wcscmp(Name, L".") || !wcscmp(Name, L"..");
}

bool ShouldDescend(const WIN32_FIND_DATAW& Data)
{
    if (!(Data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || IsDotEntry(Data.cFileName))
        return false;
    /* Without /L a link is shown but its target is not walked */
    return !(Data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT);
}

void DisplayTree(const std::wstring& Directory)
{
    WIN32_FIND_DATAW Data;
    FindHandle Find(FindFirstFileW((Directory + L"\\*").c_str(), &Data));

    if (!Find.Valid())
        return;
    do
    {
        if (IsDotEntry(Data.cFileName))
            continue;
        std::wstring Child = Directory + L"\\" + Data.cFileName;
        ProcessObject(Child);
        if (g_Stop)
            return;
        if (ShouldDescend(Data))
            DisplayTree(Child);
        if (g_Stop)
            return;
    } while (FindNextFileW(Find.Get(), &Data));
}

/* Process the matches of a wildcard pattern in one directory, then, with /T, in every subdirectory */
bool DisplayPattern(const std::wstring& Directory, const std::wstring& Pattern)
{
    WIN32_FIND_DATAW Data;
    bool Matched = false;

    {
        FindHandle Find(FindFirstFileW((Directory + Pattern).c_str(), &Data));
        if (Find.Valid())
        {
            do
            {
                if (IsDotEntry(Data.cFileName))
                    continue;
                Matched = true;
                ProcessObject(Directory + Data.cFileName);
                if (g_Stop)
                    return true;
            } while (FindNextFileW(Find.Get(), &Data));
        }
    }

    if (!g_Options.Recurse)
        return Matched;

    FindHandle Find(FindFirstFileW((Directory + L"*").c_str(), &Data));
    if (!Find.Valid())
        return Matched;
    do
    {
        if (!ShouldDescend(Data))
            continue;
        if (DisplayPattern(Directory + Data.cFileName + L"\\", Pattern))
            Matched = true;
        if (g_Stop)
            return true;
    } while (FindNextFileW(Find.Get(), &Data));
    return Matched;
}

void Display(const std::wstring& Name)
{
    if (HasWildcard(Name))
    {
        std::wstring Directory = DirectoryPart(Name);
        if (!DisplayPattern(Directory, Name.substr(Directory.size())))
            Fail(Name, ERROR_FILE_NOT_FOUND);
        return;
    }

    ProcessObject(Name);
    if (g_Stop || !g_Options.Recurse)
        return;

    DWORD Attributes = GetFileAttributesW(Name.c_str());
    if (Attributes != INVALID_FILE_ATTRIBUTES && (Attributes & FILE_ATTRIBUTE_DIRECTORY) &&
        !(Attributes & FILE_ATTRIBUTE_REPARSE_POINT))
    {
        std::wstring Directory = Name;
        while (Directory.size() > 1 && (Directory.back() == L'\\' || Directory.back() == L'/') &&
               Directory[Directory.size() - 2] != L':')
        {
            Directory.pop_back();
        }
        if (!Directory.empty() && (Directory.back() == L'\\' || Directory.back() == L'/'))
            Directory.pop_back();
        DisplayTree(Directory);
    }
}

bool IsSwitch(PCWSTR Argument)
{
    return Argument[0] == L'/';
}

std::wstring Upper(std::wstring Text)
{
    for (auto& Char : Text)
        Char = towupper(Char);
    return Text;
}

/* A simple right may also stand alone in parentheses, as in (RX) */
const NamedRight* FindSimpleRight(const NamedRight* Table, size_t Count, const std::wstring& Name)
{
    for (size_t i = 0; i < Count; i++)
    {
        if (Name == Table[i].Name)
            return &Table[i];
    }
    return nullptr;
}

/* perm: inheritance flags, then simple rights (N F M RX R W D) or a list of specific rights */
bool ParsePermission(const std::wstring& Text, ACCESS_MASK& Mask, BYTE& Flags)
{
    std::wstring Perm = Upper(Text);
    size_t Position = 0;
    bool Rights = false;

    Mask = 0;
    Flags = 0;
    static const NamedRight SimpleRights[] =
    {
        { L"RX", RightsReadExecute }, { L"N", 0 }, { L"F", RightsFull }, { L"M", RightsModify },
        { L"R", RightsRead }, { L"W", RightsWrite }, { L"D", RightsDelete },
    };
    while (Position < Perm.size() && Perm[Position] == L'(')
    {
        size_t Close = Perm.find(L')', Position);
        if (Close == std::wstring::npos)
            return false;
        std::wstring Token = Perm.substr(Position + 1, Close - Position - 1);
        Position = Close + 1;

        if (Token == L"OI") Flags |= OBJECT_INHERIT_ACE;
        else if (Token == L"CI") Flags |= CONTAINER_INHERIT_ACE;
        else if (Token == L"IO") Flags |= INHERIT_ONLY_ACE;
        else if (Token == L"NP") Flags |= NO_PROPAGATE_INHERIT_ACE;
        else if (const NamedRight* Simple = FindSimpleRight(SimpleRights, ARRAYSIZE(SimpleRights), Token))
        {
            Mask |= Simple->Mask;
            Rights = true;
        }
        else
        {
            size_t Start = 0;
            for (;;)
            {
                size_t Comma = Token.find(L',', Start);
                std::wstring Name = Token.substr(Start, Comma == std::wstring::npos ? Comma : Comma - Start);
                const NamedRight* Match = nullptr;
                for (const auto& Right : SpecificRights)
                {
                    if (Name == Right.Name)
                        Match = &Right;
                }
                if (!Match)
                    return false;
                Mask |= Match->Mask;
                if (Comma == std::wstring::npos)
                    break;
                Start = Comma + 1;
            }
            Rights = true;
        }
    }

    while (Position < Perm.size())
    {
        const NamedRight* Match = nullptr;
        for (const auto& Right : SimpleRights)
        {
            size_t Length = wcslen(Right.Name);
            if (!Perm.compare(Position, Length, Right.Name))
            {
                Match = &Right;
                break;
            }
        }
        if (!Match)
            return false;
        Mask |= Match->Mask;
        Position += wcslen(Match->Name);
        Rights = true;
    }
    return Rights;
}

/* [(CI)(OI)(NP)(IO)]Level[:policy], Level L[ow] M[edium] H[igh], policy NW NR NX (default NW) */
bool ParseIntegrity(const std::wstring& Text)
{
    std::wstring Value = Upper(Text);
    size_t Position = 0;

    g_IntegrityFlags = 0;
    while (Position < Value.size() && Value[Position] == L'(')
    {
        size_t Close = Value.find(L')', Position);
        if (Close == std::wstring::npos)
            return false;
        std::wstring Token = Value.substr(Position + 1, Close - Position - 1);
        Position = Close + 1;

        if (Token == L"OI") g_IntegrityFlags |= OBJECT_INHERIT_ACE;
        else if (Token == L"CI") g_IntegrityFlags |= CONTAINER_INHERIT_ACE;
        else if (Token == L"IO") g_IntegrityFlags |= INHERIT_ONLY_ACE;
        else if (Token == L"NP") g_IntegrityFlags |= NO_PROPAGATE_INHERIT_ACE;
        else return false;
    }

    size_t Colon = Value.find(L':', Position);
    std::wstring Level = Value.substr(Position, Colon == std::wstring::npos ? Colon : Colon - Position);
    if (Level == L"L" || Level == L"LOW") g_IntegrityRid = SECURITY_MANDATORY_LOW_RID;
    else if (Level == L"M" || Level == L"MEDIUM") g_IntegrityRid = SECURITY_MANDATORY_MEDIUM_RID;
    else if (Level == L"H" || Level == L"HIGH") g_IntegrityRid = SECURITY_MANDATORY_HIGH_RID;
    else return false;

    g_IntegrityPolicy = SYSTEM_MANDATORY_LABEL_NO_WRITE_UP;
    if (Colon == std::wstring::npos)
        return true;
    g_IntegrityPolicy = 0;
    for (Position = Colon + 1; Position < Value.size(); Position += 2)
    {
        const NamedRight* Match = nullptr;
        for (const auto& Policy : LabelPolicies)
        {
            if (!Value.compare(Position, 2, Policy.Name))
                Match = &Policy;
        }
        if (!Match)
            return false;
        g_IntegrityPolicy |= Match->Mask;
        if (Position + 2 < Value.size() && Value[Position + 2] == L',')
            Position++;
    }
    return g_IntegrityPolicy != 0;
}

/* A SID as *S-1-... or as an account name */
DWORD ParseSid(const std::wstring& Text, std::vector<BYTE>& Sid)
{
    if (!Text.empty() && Text[0] == L'*')
    {
        PSID Converted = nullptr;
        if (!ConvertStringSidToSidW(Text.c_str() + 1, &Converted))
            return ERROR_INVALID_SID;
        Sid.assign(static_cast<BYTE*>(Converted), static_cast<BYTE*>(Converted) + GetLengthSid(Converted));
        LocalFree(Converted);
        return ERROR_SUCCESS;
    }

    DWORD SidLength = 0, DomainLength = 0;
    SID_NAME_USE Use;
    LookupAccountNameW(nullptr, Text.c_str(), nullptr, &SidLength, nullptr, &DomainLength, &Use);
    if (!SidLength)
        return GetLastError() == ERROR_INSUFFICIENT_BUFFER ? ERROR_NONE_MAPPED : GetLastError();
    std::vector<WCHAR> Domain(DomainLength + 1);
    Sid.resize(SidLength);
    if (!LookupAccountNameW(nullptr, Text.c_str(), Sid.data(), &SidLength, Domain.data(), &DomainLength, &Use))
        return GetLastError();
    return ERROR_SUCCESS;
}

/* Reads the operands of /grant, /deny or /remove; returns 0 on success, or the exit code */
int ParseOperands(int argc, WCHAR* argv[], int& Index, AceOperation Operation, bool WithPermission)
{
    int First = Index + 1;

    while (Index + 1 < argc && !IsSwitch(argv[Index + 1]))
    {
        std::wstring Operand = argv[++Index];
        AceRequest Request = { Operation, {}, 0, 0 };
        std::wstring Account = Operand;

        if (WithPermission)
        {
            size_t Colon = Operand.find_last_of(L':');
            if (Colon == std::wstring::npos || Colon == 0 ||
                !ParsePermission(Operand.substr(Colon + 1), Request.Mask, Request.Flags))
            {
                ConResPrintf(StdErr, IDS_INVALID_PARAMETER, Operand.c_str());
                return ERROR_INVALID_PARAMETER;
            }
            Account = Operand.substr(0, Colon);
        }

        DWORD Error = ParseSid(Account, Request.Sid);
        if (Error != ERROR_SUCCESS)
        {
            PrintError(Account, Error);
            return static_cast<int>(Error);
        }
        g_Requests.push_back(Request);
    }

    if (Index + 1 == First)
    {
        ConResPrintf(StdErr, IDS_INVALID_PARAMETER, argv[First - 1]);
        return ERROR_INVALID_PARAMETER;
    }
    return 0;
}

void Usage()
{
    ConResPuts(StdOut, IDS_USAGE1);
    ConResPuts(StdOut, IDS_USAGE2);
    ConResPuts(StdOut, IDS_USAGE3);
}

} // namespace

int wmain(int argc, WCHAR* argv[])
{
    if (argc < 2)
    {
        Usage();
        return ERROR_INVALID_PARAMETER;
    }
    if (!wcscmp(argv[1], L"/?"))
    {
        Usage();
        return ERROR_SUCCESS;
    }
    if (IsSwitch(argv[1]))
    {
        ConResPuts(StdErr, IDS_FIRST_PARAMETER);
        return ERROR_INVALID_PARAMETER;
    }

    for (int i = 2; i < argc; i++)
    {
        PCWSTR Argument = argv[i];

        if (!_wcsicmp(Argument, L"/T"))
            g_Options.Recurse = true;
        else if (!_wcsicmp(Argument, L"/C"))
            g_Options.ContinueOnError = true;
        else if (!_wcsicmp(Argument, L"/L"))
            g_Options.LinkItself = true;
        else if (!_wcsicmp(Argument, L"/Q"))
            g_Options.Quiet = true;
        else if (!_wcsicmp(Argument, L"/grant") || !_wcsicmp(Argument, L"/grant:r") ||
                 !_wcsicmp(Argument, L"/deny"))
        {
            AceOperation Operation = !_wcsicmp(Argument, L"/deny") ? AceOperation::Deny :
                                     !_wcsicmp(Argument, L"/grant") ? AceOperation::Grant :
                                     AceOperation::GrantReplace;
            int Result = ParseOperands(argc, argv, i, Operation, true);
            if (Result)
                return Result;
        }
        else if (!_wcsicmp(Argument, L"/remove") || !_wcsicmp(Argument, L"/remove:g") ||
                 !_wcsicmp(Argument, L"/remove:d"))
        {
            AceOperation Operation = !_wcsicmp(Argument, L"/remove") ? AceOperation::Remove :
                                     !_wcsicmp(Argument, L"/remove:g") ? AceOperation::RemoveGrants :
                                     AceOperation::RemoveDenies;
            int Result = ParseOperands(argc, argv, i, Operation, false);
            if (Result)
                return Result;
        }
        else if ((!_wcsicmp(Argument, L"/setowner") || !_wcsicmp(Argument, L"/findsid")) &&
                 g_Verb == Verb::Default)
        {
            if (i + 1 >= argc || IsSwitch(argv[i + 1]))
            {
                ConResPrintf(StdErr, IDS_INVALID_PARAMETER, Argument);
                return ERROR_INVALID_PARAMETER;
            }
            g_Verb = !_wcsicmp(Argument, L"/setowner") ? Verb::SetOwner : Verb::FindSid;
            DWORD Error = ParseSid(argv[++i], g_VerbSid);
            if (Error != ERROR_SUCCESS)
            {
                PrintError(argv[i], Error);
                return static_cast<int>(Error);
            }
        }
        else if (!_wcsicmp(Argument, L"/verify") && g_Verb == Verb::Default)
            g_Verb = Verb::Verify;
        else if (!_wcsicmp(Argument, L"/reset") && g_Verb == Verb::Default)
            g_Verb = Verb::Reset;
        else if ((!_wcsicmp(Argument, L"/save") || !_wcsicmp(Argument, L"/restore")) && g_Verb == Verb::Default)
        {
            if (i + 1 >= argc || IsSwitch(argv[i + 1]))
            {
                ConResPrintf(StdErr, IDS_INVALID_PARAMETER, Argument);
                return ERROR_INVALID_PARAMETER;
            }
            g_Verb = !_wcsicmp(Argument, L"/save") ? Verb::Save : Verb::Restore;
            g_AclFile = argv[++i];
        }
        else if (!_wcsicmp(Argument, L"/substitute"))
        {
            if (i + 2 >= argc || IsSwitch(argv[i + 1]) || IsSwitch(argv[i + 2]))
            {
                ConResPrintf(StdErr, IDS_INVALID_PARAMETER, Argument);
                return ERROR_INVALID_PARAMETER;
            }
            while (i + 2 < argc && !IsSwitch(argv[i + 1]) && !IsSwitch(argv[i + 2]))
            {
                std::vector<BYTE> Old, New;
                for (int Which = 1; Which <= 2; Which++)
                {
                    DWORD Error = ParseSid(argv[i + Which], Which == 1 ? Old : New);
                    if (Error != ERROR_SUCCESS)
                    {
                        PrintError(argv[i + Which], Error);
                        return static_cast<int>(Error);
                    }
                }
                g_Substitutes.emplace_back(std::move(Old), std::move(New));
                i += 2;
            }
        }
        else if (!_wcsicmp(Argument, L"/setintegritylevel") && g_Verb == Verb::Default)
        {
            if (i + 1 >= argc || IsSwitch(argv[i + 1]) || !ParseIntegrity(argv[i + 1]))
            {
                ConResPrintf(StdErr, IDS_INVALID_PARAMETER, i + 1 < argc ? argv[i + 1] : Argument);
                return ERROR_INVALID_PARAMETER;
            }
            g_Verb = Verb::SetIntegrity;
            i++;
        }
        else if (!_wcsicmp(Argument, L"/inheritance:e") && g_Inheritance == InheritanceChange::None)
            g_Inheritance = InheritanceChange::Enable;
        else if (!_wcsicmp(Argument, L"/inheritance:d") && g_Inheritance == InheritanceChange::None)
            g_Inheritance = InheritanceChange::DisableCopy;
        else if (!_wcsicmp(Argument, L"/inheritance:r") && g_Inheritance == InheritanceChange::None)
            g_Inheritance = InheritanceChange::DisableRemove;
        else
        {
            ConResPrintf(StdErr, IDS_INVALID_PARAMETER, Argument);
            return ERROR_INVALID_PARAMETER;
        }
    }

    /* A verb owns the whole command: it cannot be mixed with ACE edits */
    if (g_Verb != Verb::Default && IsModifying())
    {
        ConResPrintf(StdErr, IDS_INVALID_PARAMETER, argv[2]);
        return ERROR_INVALID_PARAMETER;
    }
    if (g_Verb == Verb::SetOwner || g_Verb == Verb::Reset)
    {
        EnablePrivilege(SE_RESTORE_NAME);
        EnablePrivilege(SE_TAKE_OWNERSHIP_NAME);
    }
    if (g_Verb == Verb::SetIntegrity)
        EnablePrivilege(SE_RELABEL_NAME);
    /* /substitute only means something while restoring */
    if (!g_Substitutes.empty() && g_Verb != Verb::Restore)
    {
        ConResPrintf(StdErr, IDS_INVALID_PARAMETER, L"/substitute");
        return ERROR_INVALID_PARAMETER;
    }

    if (g_Verb == Verb::Restore)
    {
        EnablePrivilege(SE_RESTORE_NAME);
        Restore(argv[1]);
    }
    else
    {
        if (g_Verb == Verb::Save)
        {
            std::wstring Base = argv[1];
            if (!HasWildcard(Base))
            {
                while (Base.size() > 1 && (Base.back() == L'\\' || Base.back() == L'/'))
                    Base.pop_back();
            }
            g_SaveBase = DirectoryPart(Base);
        }
        Display(argv[1]);
        if (g_Verb == Verb::Save)
        {
            DWORD Error = WriteAclFile();
            if (Error != ERROR_SUCCESS)
                Fail(g_AclFile, Error);
        }
    }

    if (g_Verb == Verb::FindSid && !g_Matches)
        ConResPuts(StdOut, IDS_NO_SID_FOUND);
    else if (g_Verb == Verb::Verify && !g_Matches && !g_Failed)
        ConResPuts(StdOut, IDS_VERIFY_OK);
    if (!g_Options.Quiet || g_Failed)
        ConResPrintf(StdOut, IDS_SUMMARY, g_Processed, g_Failed);
    return g_Failed ? static_cast<int>(g_LastError) : ERROR_SUCCESS;
}
