/*
 * PROJECT:     Orosi software management
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Trust validation of registry uninstall and modify commands
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "detail.h"

#include <aclapi.h>
#include <sddl.h>

#include <algorithm>
#include <cwctype>

namespace orosi::software::detail {

namespace {

PlanResult refuse(errc e)
{
    return PlanResult{std::nullopt, make_error_code(e)};
}

std::wstring lower(std::wstring_view text)
{
    std::wstring out(text);
    for (wchar_t& c : out)
        c = static_cast<wchar_t>(std::towlower(c));
    return out;
}

bool ends_with_ci(std::wstring_view text, std::wstring_view suffix)
{
    return text.size() >= suffix.size() && lower(text.substr(text.size() - suffix.size())) == lower(suffix);
}

std::wstring system_directory()
{
    wchar_t buffer[MAX_PATH];
    UINT n = GetSystemDirectoryW(buffer, MAX_PATH);
    return (n && n < MAX_PATH) ? std::wstring(buffer, n) : std::wstring();
}

std::wstring trim(std::wstring_view text)
{
    size_t b = 0, e = text.size();
    while (b < e && (text[b] == L' ' || text[b] == L'\t'))
        b++;
    while (e > b && (text[e - 1] == L' ' || text[e - 1] == L'\t'))
        e--;
    return std::wstring(text.substr(b, e - b));
}

struct Split {
    std::wstring executable, arguments;
};

std::optional<Split> split_command(std::wstring_view command)
{
    std::wstring text = trim(command);
    if (text.empty())
        return std::nullopt;
    if (text.front() == L'"')
    {
        size_t close = text.find(L'"', 1);
        if (close == std::wstring::npos || close == 1)
            return std::nullopt;
        if (close + 1 < text.size() && text[close + 1] != L' ' && text[close + 1] != L'\t')
            return std::nullopt;
        return Split{text.substr(1, close - 1), trim(std::wstring_view(text).substr(close + 1))};
    }
    std::wstring folded = lower(text);
    for (size_t at = folded.find(L".exe"); at != std::wstring::npos; at = folded.find(L".exe", at + 1))
    {
        size_t end = at + 4;
        if (end == text.size() || text[end] == L' ' || text[end] == L'\t')
            return Split{text.substr(0, end), trim(std::wstring_view(text).substr(end))};
    }
    size_t space = text.find_first_of(L" \t");
    return Split{text.substr(0, space), space == std::wstring::npos ? std::wstring() : trim(std::wstring_view(text).substr(space))};
}

bool sid_is_trusted(PSID sid)
{
    static const WELL_KNOWN_SID_TYPE trusted[] = {WinLocalSystemSid, WinBuiltinAdministratorsSid, WinCreatorOwnerRightsSid};
    for (WELL_KNOWN_SID_TYPE type : trusted)
        if (IsWellKnownSid(sid, type))
            return true;
    PSID installer = nullptr;
    bool match = false;
    if (ConvertStringSidToSidW(L"S-1-5-80-956008885-3418522649-1831038044-1853292631-2271478464", &installer))
    {
        match = EqualSid(sid, installer) != FALSE;
        LocalFree(installer);
    }
    return match;
}

bool writable_by_others(HANDLE object, SE_OBJECT_TYPE type, ACCESS_MASK write_mask)
{
    PSID owner = nullptr;
    PACL dacl = nullptr;
    PSECURITY_DESCRIPTOR sd = nullptr;
    if (GetSecurityInfo(object, type, OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION, &owner, nullptr, &dacl,
                        nullptr, &sd) != ERROR_SUCCESS)
        return true;
    bool writable = !owner || !sid_is_trusted(owner) || !dacl;
    for (DWORD i = 0; !writable && i < dacl->AceCount; i++)
    {
        PACE_HEADER header = nullptr;
        if (!GetAce(dacl, i, reinterpret_cast<void**>(&header)))
        {
            writable = true;
            break;
        }
        if (header->AceFlags & INHERIT_ONLY_ACE)
            continue;
        if (header->AceType != ACCESS_ALLOWED_ACE_TYPE && header->AceType != ACCESS_ALLOWED_CALLBACK_ACE_TYPE)
            continue;
        auto* ace = reinterpret_cast<ACCESS_ALLOWED_ACE*>(header);
        if ((ace->Mask & write_mask) && !sid_is_trusted(reinterpret_cast<PSID>(&ace->SidStart)))
            writable = true;
    }
    LocalFree(sd);
    return writable;
}

constexpr ACCESS_MASK object_write = WRITE_DAC | WRITE_OWNER | DELETE | GENERIC_WRITE | GENERIC_ALL;
constexpr ACCESS_MASK file_write = object_write | FILE_WRITE_DATA | FILE_APPEND_DATA;
constexpr ACCESS_MASK parent_write = object_write | FILE_ADD_FILE | FILE_ADD_SUBDIRECTORY | FILE_DELETE_CHILD;
constexpr ACCESS_MASK ancestor_write = object_write | FILE_DELETE_CHILD;
constexpr ACCESS_MASK key_write = object_write | KEY_SET_VALUE;

bool path_writable_by_others(const std::wstring& final_path)
{
    size_t root = final_path.find(L'\\');
    if (root == std::wstring::npos)
        return true;
    std::wstring dir = final_path.substr(0, final_path.find_last_of(L'\\'));
    bool first = true;
    while (dir.size() > root)
    {
        HANDLE h = CreateFileW(dir.c_str(), READ_CONTROL, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                               nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
        if (h == INVALID_HANDLE_VALUE)
            return true;
        bool w = writable_by_others(h, SE_FILE_OBJECT, first ? parent_write : ancestor_write);
        CloseHandle(h);
        if (w)
            return true;
        first = false;
        size_t cut = dir.find_last_of(L'\\');
        if (cut == std::wstring::npos || cut < root)
            break;
        dir.resize(cut);
    }
    return false;
}

struct PinnedFile {
    HANDLE handle = INVALID_HANDLE_VALUE;
    ~PinnedFile()
    {
        if (handle != INVALID_HANDLE_VALUE)
            CloseHandle(handle);
    }
};

std::optional<std::wstring> strip_final_prefix(std::wstring path)
{
    if (path.rfind(L"\\\\?\\UNC\\", 0) == 0)
        return std::nullopt;
    if (path.rfind(L"\\\\?\\", 0) == 0)
        path.erase(0, 4);
    if (path.size() < 3 || path[1] != L':' || path[2] != L'\\')
        return std::nullopt;
    return path;
}

bool executable_name_banned(const std::wstring& name)
{
    static const wchar_t* banned[] = {L"cmd.exe", L"powershell.exe", L"pwsh.exe", L"wscript.exe", L"cscript.exe",
                                      L"mshta.exe", L"rundll32.exe", L"regsvr32.exe", L"conhost.exe", L"explorer.exe",
                                      L"forfiles.exe", L"wmic.exe"};
    std::wstring n = lower(name);
    return std::any_of(std::begin(banned), std::end(banned), [&](const wchar_t* b) { return n == b; });
}

std::optional<GUID> msiexec_product(std::wstring_view arguments)
{
    std::wstring a = trim(arguments);
    if (a.size() < 3 || (a[0] != L'/' && a[0] != L'-'))
        return std::nullopt;
    wchar_t verb = static_cast<wchar_t>(std::towlower(a[1]));
    if (verb != L'x' && verb != L'i')
        return std::nullopt;
    return parse_guid(trim(std::wstring_view(a).substr(2)));
}

bool rapps_arguments_match(std::wstring_view arguments, const CommandSource& source)
{
    std::wstring a = trim(arguments);
    std::wstring prefix = L"/UNINSTALL ";
    if (a.size() <= prefix.size() || lower(a.substr(0, prefix.size())) != lower(prefix))
        return false;
    a = trim(std::wstring_view(a).substr(prefix.size()));
    if (a.size() > 3 && lower(a.substr(0, 3)) == L"/s ")
        a = trim(std::wstring_view(a).substr(3));
    if (a.size() < 4 || lower(a.substr(0, 3)) != L"/k ")
        return false;
    a = trim(std::wstring_view(a).substr(3));
    if (a.size() < 2 || a.front() != L'"' || a.back() != L'"')
        return false;
    a = a.substr(1, a.size() - 2);
    wchar_t mode = source.scope == Scope::machine ? L'M' : L'U';
    std::wstring expected_tail = L"\\" + source.key_name;
    if (a.size() < 4 || a[0] != mode || !ends_with_ci(a, expected_tail))
        return false;
    std::wstring bits = a.substr(1, a.size() - 1 - expected_tail.size());
    return bits == L"32" || bits == L"64";
}

} // namespace

bool process_is_elevated()
{
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
        return true;
    TOKEN_ELEVATION elevation{};
    DWORD size = 0;
    BOOL ok = GetTokenInformation(token, TokenElevation, &elevation, sizeof(elevation), &size);
    CloseHandle(token);
    return !ok || elevation.TokenIsElevated != 0;
}

PlanResult plan_msi(const GUID& product, MsiContext context, Action action, bool process_elevated)
{
    std::wstring sys = system_directory();
    if (sys.empty())
        return refuse(errc::launch_failed);
    CommandPlan plan;
    plan.executable = sys + L"\\msiexec.exe";
    plan.directory = sys;
    plan.msi = true;
    const wchar_t* verb = action == Action::uninstall ? L"/x " : action == Action::modify ? L"/i " : L"/fomus ";
    plan.arguments = verb + guid_text(product);
    plan.elevate = context == MsiContext::machine && !process_elevated;
    return PlanResult{std::move(plan), {}};
}

PlanResult plan_command(const CommandSource& source, const std::wstring& command, Action action, bool process_elevated)
{
    if (action == Action::repair)
        return refuse(errc::unsupported_action);
    std::optional<Split> split = split_command(command);
    if (!split || split->executable.empty())
        return refuse(errc::invalid_registration);

    std::wstring exe = split->executable;
    if (exe.find(L'%') != std::wstring::npos)
    {
        wchar_t expanded[MAX_PATH];
        DWORD n = ExpandEnvironmentStringsW(exe.c_str(), expanded, MAX_PATH);
        if (!n || n > MAX_PATH)
            return refuse(errc::invalid_registration);
        exe = expanded;
    }
    if (exe.size() < 3 || exe[1] != L':' || exe[2] != L'\\' || exe.find(L'/') != std::wstring::npos)
        return refuse(errc::untrusted_command);
    if (!ends_with_ci(exe, L".exe") || executable_name_banned(exe.substr(exe.find_last_of(L'\\') + 1)))
        return refuse(errc::untrusted_command);

    auto pinned = std::make_shared<PinnedFile>();
    pinned->handle = CreateFileW(exe.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                                 OPEN_EXISTING, 0, nullptr);
    if (pinned->handle == INVALID_HANDLE_VALUE)
        return refuse(GetLastError() == ERROR_ACCESS_DENIED || GetLastError() == ERROR_SHARING_VIOLATION
                          ? errc::untrusted_command
                          : errc::invalid_registration);
    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandle(pinned->handle, &info) || (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
        return refuse(errc::invalid_registration);
    if (GetFileType(pinned->handle) != FILE_TYPE_DISK)
        return refuse(errc::untrusted_command);

    wchar_t final_buffer[1024];
    DWORD n = GetFinalPathNameByHandleW(pinned->handle, final_buffer, 1024, FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    if (!n || n >= 1024)
        return refuse(errc::untrusted_command);
    std::optional<std::wstring> final_path = strip_final_prefix(std::wstring(final_buffer, n));
    if (!final_path)
        return refuse(errc::untrusted_command);

    std::wstring name = final_path->substr(final_path->find_last_of(L'\\') + 1);
    std::wstring dir = final_path->substr(0, final_path->find_last_of(L'\\'));
    std::wstring sys = system_directory();
    bool in_system = !sys.empty() && lower(dir) == lower(sys);

    if (lower(name) == L"msiexec.exe")
    {
        std::optional<GUID> product = msiexec_product(split->arguments);
        if (!in_system || !product)
            return refuse(errc::untrusted_command);
        std::error_code error;
        MsiContext context = source.scope == Scope::machine ? MsiContext::machine : MsiContext::user_unmanaged;
        if (!msi_product_known(*product, context, current_user_sid(), error))
            return refuse(error ? errc::source_unavailable : errc::untrusted_command);
        return plan_msi(*product, context, action, process_elevated);
    }
    if (executable_name_banned(name))
        return refuse(errc::untrusted_command);
    if (lower(name) == L"rapps.exe" && (!in_system || !rapps_arguments_match(split->arguments, source)))
        return refuse(errc::untrusted_command);

    if (source.scope == Scope::current_user)
    {
        if (process_elevated)
            return refuse(errc::untrusted_command);
    }
    else
    {
        HKEY key = nullptr;
        std::wstring path = source.key_path + L"\\" + source.key_name;
        if (RegOpenKeyExW(source.hive, path.c_str(), 0, READ_CONTROL | source.wow, &key) != ERROR_SUCCESS)
            return refuse(errc::untrusted_command);
        bool key_open = writable_by_others(key, SE_REGISTRY_KEY, key_write);
        RegCloseKey(key);
        if (key_open || writable_by_others(pinned->handle, SE_FILE_OBJECT, file_write) ||
            path_writable_by_others(*final_path))
            return refuse(errc::untrusted_command);
    }

    CommandPlan plan;
    plan.executable = *final_path;
    plan.arguments = split->arguments;
    plan.directory = dir;
    plan.elevate = source.scope == Scope::machine && !process_elevated;
    plan.identity = FileIdentity{info.dwVolumeSerialNumber, info.nFileIndexHigh, info.nFileIndexLow};
    plan.pin = std::move(pinned);
    return PlanResult{std::move(plan), {}};
}

} // namespace orosi::software::detail
