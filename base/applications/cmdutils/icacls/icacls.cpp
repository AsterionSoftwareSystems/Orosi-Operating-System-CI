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
#include <vector>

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

std::wstring ToText(const std::wstring& Text)
{
    return Text;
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
        DisplayObject(Child);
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
                DisplayObject(Directory + Data.cFileName);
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

    DisplayObject(Name);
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
        else
        {
            ConResPrintf(StdErr, IDS_INVALID_PARAMETER, Argument);
            return ERROR_INVALID_PARAMETER;
        }
    }

    Display(argv[1]);

    if (!g_Options.Quiet || g_Failed)
        ConResPrintf(StdOut, IDS_SUMMARY, g_Processed, g_Failed);
    return g_Failed ? static_cast<int>(g_LastError) : ERROR_SUCCESS;
}
