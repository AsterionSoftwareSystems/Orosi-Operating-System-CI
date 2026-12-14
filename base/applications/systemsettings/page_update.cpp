/*
 * PROJECT:     LiberNT Settings
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Orosi Update page: status, check, packages, history; the state and the actions are the ones of
 *              orosi-update-ui (libernt-update-ui/state.cpp over libservicing), nothing is decided here
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "settings.h"
#include "../libernt-update-ui/state.h"
#include <string>
#include <commdlg.h>

static UpdateState CurrentState;
static bool StateLoaded;
static bool StateBusy;
static std::wstring StateNotice;
static std::wstring StateChecked;

static std::wstring
Widen(const std::string &text)
{
    int n = MultiByteToWideChar(CP_UTF8, 0, text.c_str(), (int)text.size(), NULL, 0);
    std::wstring out((size_t)(n > 0 ? n : 0), L'\0');

    if (n > 0)
        MultiByteToWideChar(CP_UTF8, 0, text.c_str(), (int)text.size(), &out[0], n);
    return out;
}

static void
ReloadState(SettingsHost *host, bool checked)
{
    UpdateState *fresh;

    if (StateBusy)
        return;
    fresh = new UpdateState();
    StateBusy = true;
    host->RunJob([fresh]() { ReadState(*fresh, true); },
                 [host, fresh, checked]()
                 {
                     CurrentState = *fresh;
                     delete fresh;
                     StateLoaded = true;
                     StateBusy = false;
                     if (checked)
                     {
                         SYSTEMTIME st;

                         GetLocalTime(&st);
                         StateChecked = Format(IDS_OU_LASTCHECKED, (unsigned)st.wHour, (unsigned)st.wMinute);
                     }
                     host->Refresh();
                 });
}

/* Servicing needs administrator rights and Settings runs as the user: the work is done by this same exe started
 * elevated (/ou-run), one UAC prompt per action; the page itself only reads the state */
#define OU_ACTION_APPLY_ALL 100
#define OU_REBOOT_EXIT      ERROR_SUCCESS_REBOOT_REQUIRED

static bool
NeedsApply(const PackageRow &p)
{
    return p.Phase.empty() || p.Phase == "staged" || p.Phase == "rolled-back" || p.Phase == "failed";
}

static std::string
Narrow(LPCWSTR text)
{
    int n = WideCharToMultiByte(CP_UTF8, 0, text, -1, NULL, 0, NULL, NULL);
    std::string out((size_t)(n > 0 ? n : 0), '\0');

    if (n > 0)
        WideCharToMultiByte(CP_UTF8, 0, text, -1, &out[0], n, NULL, NULL);
    if (!out.empty() && out[out.size() - 1] == '\0')
        out.erase(out.size() - 1);
    return out;
}

int
OrosiUpdateHelperMain(int argc, LPWSTR *argv)
{
    int what;
    bool reboot = false;
    DWORD error = ERROR_SUCCESS;

    if (argc < 6)
        return ERROR_INVALID_PARAMETER;
    what = _wtoi(argv[2]);
    if (what != OU_ACTION_APPLY_ALL && what != (int)Action::Apply && what != (int)Action::Confirm &&
        what != (int)Action::Rollback && what != (int)Action::Remove && what != (int)Action::InstallPackageExe)
        return ERROR_INVALID_PARAMETER;
    if (what == OU_ACTION_APPLY_ALL)
    {
        UpdateState state;

        ReadState(state, true);
        for (size_t i = 0; i < state.Packages.size() && error == ERROR_SUCCESS; i++)
        {
            const PackageRow &p = state.Packages[i];
            bool again = false;

            if (!NeedsApply(p) || p.VerifyError)
                continue;
            error = RunAction(Action::Apply, p.Id, p.Version, std::wstring(), &again);
            reboot = reboot || again;
        }
    }
    else
        error = RunAction((Action)what, Narrow(argv[3]), Narrow(argv[4]), argv[5], &reboot);
    if (error)
        return (int)error;
    return reboot ? (int)OU_REBOOT_EXIT : 0;
}

static DWORD
RunElevated(HWND owner, int what, const std::string &id, const std::string &version, const std::wstring &path,
            bool *reboot)
{
    WCHAR exe[MAX_PATH], num[16];
    std::wstring args;
    SHELLEXECUTEINFOW sei = { };
    DWORD code = 0;

    if (id.find('"') != std::string::npos || version.find('"') != std::string::npos ||
        path.find(L'"') != std::wstring::npos)
        return ERROR_INVALID_PARAMETER;
    /* ShellExecuteEx wants COM on the calling thread */
    HRESULT com = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);

    GetModuleFileNameW(NULL, exe, _countof(exe));
    swprintf(num, _countof(num), L"%d", what);
    args = L"/ou-run " + std::wstring(num) + L" \"" + Widen(id) + L"\" \"" + Widen(version) + L"\" \"" + path + L"\"";
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_NOCLOSEPROCESS;
    sei.hwnd = owner;
    sei.lpVerb = L"runas";
    sei.lpFile = exe;
    sei.lpParameters = args.c_str();
    sei.nShow = SW_HIDE;
    if (!ShellExecuteExW(&sei))
    {
        code = GetLastError();
        if (SUCCEEDED(com))
            CoUninitialize();
        return code;
    }
    WaitForSingleObject(sei.hProcess, INFINITE);
    GetExitCodeProcess(sei.hProcess, &code);
    CloseHandle(sei.hProcess);
    if (SUCCEEDED(com))
        CoUninitialize();
    if (code == OU_REBOOT_EXIT)
    {
        *reboot = true;
        return ERROR_SUCCESS;
    }
    return code;
}

struct UpdateJob
{
    int What;
    HWND Owner;
    std::string Id, Version;
    std::wstring Path;
    bool Reboot;
    DWORD Error;
};

static void
StartAction(SettingsHost *host, int what, const std::string &id, const std::string &version,
            const std::wstring &path)
{
    UpdateJob *job;

    if (StateBusy)
        return;
    job = new UpdateJob();
    job->What = what;
    job->Owner = host->Window();
    job->Id = id;
    job->Version = version;
    job->Path = path;
    job->Reboot = false;
    job->Error = ERROR_SUCCESS;
    StateBusy = true;
    StateNotice = Str(IDS_OU_WORKING);
    host->Refresh();
    host->RunJob([job]() { if (job->What == (int)Action::ExportLog)
                              job->Error = RunAction(Action::ExportLog, job->Id, job->Version, job->Path, &job->Reboot);
                          else
                              job->Error = RunElevated(job->Owner, job->What, job->Id, job->Version, job->Path, &job->Reboot); },
                 [host, job]()
                 {
                     if (job->Error == ERROR_CANCELLED)
                         StateNotice.clear();
                     else if (job->Error)
                         StateNotice = Printf(L"%s (0x%08lX)", ErrorSentence(job->Error), (unsigned long)job->Error);
                     else if (job->Reboot)
                         StateNotice = Str(IDS_OU_RESTART_NOTICE);
                     else
                         StateNotice = Str(IDS_OU_DONE);
                     delete job;
                     StateBusy = false;
                     ReloadState(host, true);
                 });
}

static void
BuildHistory(PageBuilder &page)
{
    page.Group(Str(IDS_OU_HISTORY));
    if (CurrentState.History.empty())
    {
        page.Text(Str(IDS_OU_NOHISTORY));
        return;
    }
    for (size_t i = 0; i < CurrentState.History.size(); i++)
    {
        const HistoryRow &row = CurrentState.History[i];

        page.Info(Widen(row.Id) + L" " + Widen(row.Version), Widen(row.Outcome) + L"   " + Widen(row.Time),
                  L"history_20_regular");
    }
}

void
BuildOrosiUpdate(PageBuilder &page)
{
    SettingsHost *host = page.Host;
    std::wstring status, primary;
    LPCWSTR icon = L"arrow_sync_circle_20_regular";
    std::string bannerId, bannerVersion;
    Head head = CurrentState.Header;

    if (!StateLoaded && !StateBusy && !page.Indexing)
        ReloadState(host, false);
    if (page.Param == L"history")
    {
        BuildHistory(page);
        return;
    }

    if (CurrentState.PackageForBanner >= 0 && (size_t)CurrentState.PackageForBanner < CurrentState.Packages.size())
    {
        bannerId = CurrentState.Packages[CurrentState.PackageForBanner].Id;
        bannerVersion = CurrentState.Packages[CurrentState.PackageForBanner].Version;
    }
    switch (head)
    {
        case Head::UpToDate:
            status = Str(IDS_OU_UPTODATE);
            primary = Str(IDS_OU_CHECK);
            icon = L"checkmark_circle_20_regular";
            break;
        case Head::Available:
            status = Str(IDS_OU_AVAILABLE);
            primary = Str(IDS_OU_UPDATEALL);
            break;
        case Head::Restart:
            status = Str(IDS_OU_RESTART);
            primary = Str(IDS_RESTART_NOW);
            icon = L"power_20_regular";
            break;
        case Head::Waiting:
            status = Str(IDS_OU_WAITING);
            primary = Str(IDS_OU_CONFIRM);
            icon = L"shield_20_regular";
            break;
        case Head::RolledBack:
            status = Str(IDS_OU_ROLLEDBACK);
            primary = Str(IDS_OU_CHECK);
            icon = L"arrow_counterclockwise_20_regular";
            break;
        case Head::Failed:
            status = Str(IDS_OU_FAILED);
            primary = Str(IDS_OU_ROLLBACK);
            icon = L"info_20_regular";
            break;
        default:
            status = Str(IDS_OU_NOTSETUP);
            primary = Str(IDS_OU_CHECK);
            icon = L"lock_closed_20_regular";
            break;
    }
    if (StateBusy)
        status = Str(IDS_OU_WORKING);

    page.Group(Str(IDS_PAGE_OROSIUPDATE));
    {
        std::wstring detail = !StateNotice.empty() ? StateNotice : StateChecked;

        if (detail.empty() && head == Head::NotSetup)
            detail = Str(IDS_OU_NOTSETUP_DETAIL);
        SettingRow &hero = page.Hero(status, detail, icon);

        if (!StateBusy && !primary.empty())
        {
            hero.Action = primary;
            hero.Elevate = head == Head::Available || head == Head::Waiting || head == Head::Failed;
            hero.Invoke = [host, head, bannerId, bannerVersion](int)
                    {
                        switch (head)
                        {
                            case Head::Available:
                                StartAction(host, OU_ACTION_APPLY_ALL, std::string(), std::string(), std::wstring());
                                return;
                            case Head::Restart:
                                PromptRestart(host->Window(), Str(IDS_OU_RESTART_NOTICE));
                                return;
                            case Head::Waiting:
                                StartAction(host, (int)Action::Confirm, bannerId, bannerVersion, std::wstring());
                                return;
                            case Head::Failed:
                                StartAction(host, (int)Action::Rollback, bannerId, bannerVersion, std::wstring());
                                return;
                            default:
                                break;
                        }
                        StateNotice.clear();
                        StateLoaded = false;
                        ReloadState(host, true);
                    };
        }
    }

    if (!CurrentState.Packages.empty())
    {
        page.Group(Str(IDS_OU_PACKAGES));
        for (size_t i = 0; i < CurrentState.Packages.size(); i++)
        {
            const PackageRow &p = CurrentState.Packages[i];
            std::wstring title = Widen(p.Id) + L" " + Widen(p.Version);
            std::string pid = p.Id, pver = p.Version;

            if (p.VerifyError)
                page.Info(title, Str(IDS_OU_NOTINSTALLABLE), L"info_20_regular");
            else if (NeedsApply(p))
                page.Button(title, Printf(L"%s, %u", Widen(p.Type).c_str(), (unsigned)p.Files), L"box_20_regular",
                            Str(IDS_OU_UPDATE),
                            [host, pid, pver](int) { StartAction(host, (int)Action::Apply, pid, pver, std::wstring()); })
                    .Elevate = true;
            else if (p.Phase == "confirmed")
                page.Button(title, Str(IDS_OU_INSTALLED), L"box_20_regular", Str(IDS_OU_UNINSTALL),
                            [host, pid, pver](int)
                            {
                                if (Confirm(host->Window(), Str(IDS_OU_UNINSTALL), Str(IDS_OU_UNINSTALL_ASK),
                                            Str(IDS_OU_UNINSTALL)))
                                    StartAction(host, (int)Action::Remove, pid, pver, std::wstring());
                            })
                    .Elevate = true;
            else
                page.Info(title, Str(IDS_OU_INPROGRESS), L"box_20_regular");
        }
    }

    page.Group(Str(IDS_OU_MORE));
    page.Text(Str(IDS_OU_ADMIN_NOTE));
    page.Button(Str(IDS_OU_INSTALLPKG), Str(IDS_OU_INSTALLPKG_DESC), L"arrow_download_20_regular", Str(IDS_OU_BROWSE),
                [host](int)
                {
                    WCHAR path[MAX_PATH] = L"";
                    OPENFILENAMEW ofn = { };

                    ofn.lStructSize = sizeof(ofn);
                    ofn.hwndOwner = host->Window();
                    ofn.lpstrFile = path;
                    ofn.nMaxFile = _countof(path);
                    ofn.lpstrFilter = L"Orosi update packages (*.exe)\0*.exe\0\0";
                    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
                    if (GetOpenFileNameW(&ofn))
                        StartAction(host, (int)Action::InstallPackageExe, std::string(), std::string(), path);
                })
        .Elevate = true;
    page.Navigate(Str(IDS_OU_HISTORY), std::wstring(), L"history_20_regular", PageId::OrosiUpdate, L"history");
    page.Button(Str(IDS_OU_EXPORT), Str(IDS_OU_EXPORT_DESC), L"document_arrow_right_20_regular", Str(IDS_OU_EXPORT),
                [host](int)
                {
                    WCHAR path[MAX_PATH] = L"orosi-update.log";
                    OPENFILENAMEW ofn = { };

                    ofn.lStructSize = sizeof(ofn);
                    ofn.hwndOwner = host->Window();
                    ofn.lpstrFile = path;
                    ofn.nMaxFile = _countof(path);
                    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;
                    if (GetSaveFileNameW(&ofn))
                        StartAction(host, (int)Action::ExportLog, std::string(), std::string(), path);
                });
}
