/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Software management: hostile uninstall and modify commands are refused
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include <detail.h>

#include <string>

#include <apitest.h>

using namespace orosi::software;
using detail::CommandSource;
using detail::PlanResult;

namespace
{

const wchar_t fixture_root[] = L"Software\\OrosiSoftwareCommandApitest";

std::wstring system_dir()
{
    wchar_t buffer[MAX_PATH];
    GetSystemDirectoryW(buffer, MAX_PATH);
    return buffer;
}

std::wstring public_dir()
{
    wchar_t buffer[MAX_PATH];
    DWORD n = GetEnvironmentVariableW(L"PUBLIC", buffer, MAX_PATH);
    return (n && n < MAX_PATH) ? std::wstring(buffer) : std::wstring(L"C:\\Users\\Public");
}

const char* name_of(const std::error_code& e)
{
    if (!e)
        return "none";
    if (e.category() != software_category())
        return "foreign";
    switch (static_cast<errc>(e.value()))
    {
    case errc::untrusted_command: return "untrusted_command";
    case errc::invalid_registration: return "invalid_registration";
    case errc::unsupported_action: return "unsupported_action";
    case errc::source_unavailable: return "source_unavailable";
    default: return "other";
    }
}

void expect_refused(const CommandSource& source, const std::wstring& command, errc expected, bool elevated,
                    Action action = Action::uninstall)
{
    PlanResult r = detail::plan_command(source, command, action, elevated);
    ok(!r.plan && r.error == expected, "%ls: plan=%d error=%s, expected %s\n", command.c_str(), r.plan.has_value(),
       name_of(r.error), name_of(make_error_code(expected)));
}

void expect_planned(const CommandSource& source, const std::wstring& command, bool elevated, bool expect_elevate,
                    const wchar_t* expect_args)
{
    PlanResult r = detail::plan_command(source, command, Action::uninstall, elevated);
    ok(r.plan.has_value(), "%ls: refused with %s\n", command.c_str(), name_of(r.error));
    if (!r.plan)
        return;
    ok(r.plan->elevate == expect_elevate, "%ls: elevate=%d\n", command.c_str(), r.plan->elevate);
    ok(r.plan->arguments == expect_args, "%ls: arguments '%ls'\n", command.c_str(), r.plan->arguments.c_str());
    ok(r.plan->executable.size() > 3 && r.plan->executable[1] == L':', "%ls: executable '%ls' not absolute\n",
       command.c_str(), r.plan->executable.c_str());
}

} // namespace

START_TEST(command)
{
    const std::wstring sys = system_dir();
    const std::wstring pub = public_dir();
    const std::wstring planted = pub + L"\\orosi_sw_planted.exe";
    const std::wstring planted_rapps_dir = pub + L"\\orosi_sw_rapps";
    const std::wstring planted_rapps = planted_rapps_dir + L"\\rapps.exe";
    ok(CopyFileW((sys + L"\\notepad.exe").c_str(), planted.c_str(), FALSE), "plant copy: %lu\n", GetLastError());
    CreateDirectoryW(planted_rapps_dir.c_str(), nullptr);
    CopyFileW((sys + L"\\notepad.exe").c_str(), planted_rapps.c_str(), FALSE);

    CommandSource machine{Scope::machine, HKEY_LOCAL_MACHINE, L"Software\\Microsoft\\Windows\\CurrentVersion",
                          KEY_WOW64_64KEY, L"Uninstall"};
    CommandSource user{Scope::current_user, HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion", 0,
                       L"Uninstall"};

    HKEY k = nullptr;
    RegCreateKeyExW(HKEY_CURRENT_USER, (std::wstring(fixture_root) + L"\\Entry").c_str(), 0, nullptr, 0,
                    KEY_ALL_ACCESS, nullptr, &k, nullptr);
    if (k)
        RegCloseKey(k);
    CommandSource writable_key{Scope::machine, HKEY_CURRENT_USER, fixture_root, 0, L"Entry"};

    const std::wstring notepad = L"\"" + sys + L"\\notepad.exe\"";
    expect_planned(machine, notepad + L" /p x.txt", false, true, L"/p x.txt");
    expect_planned(machine, notepad, true, false, L"");
    expect_planned(machine, L"%SystemRoot%\\system32\\notepad.exe /a", false, true, L"/a");
    expect_planned(user, L"\"" + planted + L"\" /S", false, false, L"/S");
    expect_planned(machine, notepad + L" & calc.exe", false, true, L"& calc.exe");

    expect_refused(machine, L"\"" + sys + L"\\cmd.exe\" /c del C:\\x", errc::untrusted_command, false);
    expect_refused(machine, L"cmd /c calc", errc::untrusted_command, false);
    expect_refused(machine, L"notepad.exe", errc::untrusted_command, false);
    expect_refused(machine, L"\"" + sys + L"\\WindowsPowerShell\\v1.0\\powershell.exe\" -c x", errc::untrusted_command, false);
    expect_refused(machine, L"\"" + sys + L"\\rundll32.exe\" C:\\Users\\Public\\x.dll,Entry", errc::untrusted_command, false);
    expect_refused(machine, L"\"" + sys + L"\\mshta.exe\" http://example.invalid/x.hta", errc::untrusted_command, false);
    expect_refused(machine, L"\\\\server\\share\\uninst.exe /S", errc::untrusted_command, false);
    expect_refused(machine, L"\\\\?\\C:\\Windows\\notepad.exe", errc::untrusted_command, false);
    expect_refused(machine, L"C:/Windows/notepad.exe", errc::untrusted_command, false);
    expect_refused(machine, L"\"" + sys + L"\\..\\setup.bat\"", errc::untrusted_command, false);
    expect_refused(machine, L"\"" + planted + L"\" /S", errc::untrusted_command, false);
    expect_refused(machine, L"\"" + planted + L"\" /S", errc::untrusted_command, true);
    expect_refused(user, L"\"" + planted + L"\" /S", errc::untrusted_command, true);
    expect_refused(writable_key, notepad, errc::untrusted_command, false);
    expect_refused(machine, L"\"" + sys + L"\\notepad.exe", errc::invalid_registration, false);
    expect_refused(machine, notepad + L"x", errc::invalid_registration, false);
    expect_refused(machine, L"", errc::invalid_registration, false);
    expect_refused(machine, L"\"" + sys + L"\\orosi_sw_missing.exe\"", errc::invalid_registration, false);
    expect_refused(machine, notepad, errc::unsupported_action, false, Action::repair);

    expect_refused(machine, L"MsiExec.exe /X{00000000-0000-0000-0000-000000000001}", errc::untrusted_command, false);
    expect_refused(machine, L"\"" + sys + L"\\msiexec.exe\" /i C:\\Users\\Public\\x.msi", errc::untrusted_command, false);
    expect_refused(machine, L"\"" + sys + L"\\msiexec.exe\" /x{00000000-0000-0000-0000-000000000001}",
                   errc::untrusted_command, false);

    const std::wstring rapps = L"\"" + sys + L"\\rapps.exe\"";
    if (GetFileAttributesW((sys + L"\\rapps.exe").c_str()) != INVALID_FILE_ATTRIBUTES)
    {
        expect_planned(machine, rapps + L" /UNINSTALL /K \"M64\\Uninstall\"", false, true, L"/UNINSTALL /K \"M64\\Uninstall\"");
        expect_planned(machine, rapps + L" /UNINSTALL /S /K \"M32\\Uninstall\"", true, false,
                       L"/UNINSTALL /S /K \"M32\\Uninstall\"");
        expect_refused(machine, rapps + L" /UNINSTALL /K \"M64\\Other\"", errc::untrusted_command, false);
        expect_refused(machine, rapps + L" /UNINSTALL /K \"U64\\Uninstall\"", errc::untrusted_command, false);
        expect_refused(machine, rapps + L" /INSTALL evil", errc::untrusted_command, false);
    }
    else
        skip("rapps.exe is not in the system directory\n");
    expect_refused(machine, L"\"" + planted_rapps + L"\" /UNINSTALL /K \"M64\\Uninstall\"", errc::untrusted_command, false);
    expect_refused(user, L"\"" + planted_rapps + L"\" /UNINSTALL /K \"U64\\Uninstall\"", errc::untrusted_command, false);

    HANDLE writer = CreateFileW(planted.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    ok(writer != INVALID_HANDLE_VALUE, "open planted copy for writing: %lu\n", GetLastError());
    expect_refused(user, L"\"" + planted + L"\"", errc::untrusted_command, false);
    if (writer != INVALID_HANDLE_VALUE)
        CloseHandle(writer);
    {
        PlanResult held = detail::plan_command(user, L"\"" + planted + L"\"", Action::uninstall, false);
        ok(held.plan.has_value(), "planted copy without a writer: %s\n", name_of(held.error));
        HANDLE late = CreateFileW(planted.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        ok(late == INVALID_HANDLE_VALUE, "a planned executable can be opened for writing\n");
        if (late != INVALID_HANDLE_VALUE)
            CloseHandle(late);
    }

    PlanResult msi = detail::plan_msi(GUID{0x12345678, 0x1234, 0x5678, {1, 2, 3, 4, 5, 6, 7, 8}}, MsiContext::machine,
                                      Action::repair, false);
    ok(msi.plan && msi.plan->msi && msi.plan->elevate && msi.plan->arguments.rfind(L"/fomus {", 0) == 0,
       "msi repair plan: %ls\n", msi.plan ? msi.plan->arguments.c_str() : L"(none)");

    DeleteFileW(planted.c_str());
    DeleteFileW(planted_rapps.c_str());
    RemoveDirectoryW(planted_rapps_dir.c_str());
    RegDeleteTreeW(HKEY_CURRENT_USER, fixture_root);
}
