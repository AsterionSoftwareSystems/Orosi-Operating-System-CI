/*
 * PROJECT:     LiberNT Settings
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Orosi Update page: status, check, packages, history; the state and the actions are the ones of
 *              orosi-update-ui (libernt-update-ui/state.cpp over libservicing), nothing is decided here
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "settings.h"
#include "../libernt-update-ui/state.h"
#include <commdlg.h>

static UpdateState CurrentState;
static bool StateLoaded;
static bool StateBusy;
static std::wstring StateNotice;
static std::wstring StateChecked;

static std::wstring
Widen(const std::string &text)
{
    return std::wstring(text.begin(), text.end());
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

struct UpdateJob
{
    Action What;
    std::string Id, Version;
    std::wstring Path;
    bool Reboot;
    DWORD Error;
};

static void
StartAction(SettingsHost *host, Action what, const std::string &id, const std::string &version,
            const std::wstring &path)
{
    UpdateJob *job;

    if (StateBusy)
        return;
    job = new UpdateJob();
    job->What = what;
    job->Id = id;
    job->Version = version;
    job->Path = path;
    job->Reboot = false;
    job->Error = ERROR_SUCCESS;
    StateBusy = true;
    StateNotice = Str(IDS_OU_WORKING);
    host->Refresh();
    host->RunJob([job]() { job->Error = RunAction(job->What, job->Id, job->Version, job->Path, &job->Reboot); },
                 [host, job]()
                 {
                     if (job->Error)
                         StateNotice = Printf(L"%s (0x%08lX)", ErrorSentence(job->Error), (unsigned long)job->Error);
                     else if ((job->What == Action::Apply || job->What == Action::InstallPackageExe) && job->Reboot)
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

static bool
NeedsApply(const PackageRow &p)
{
    return p.Phase.empty() || p.Phase == "staged" || p.Phase == "rolled-back" || p.Phase == "failed";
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
            hero.Invoke = [host, head, bannerId, bannerVersion](int)
                    {
                        switch (head)
                        {
                            case Head::Available:
                                for (size_t i = 0; i < CurrentState.Packages.size(); i++)
                                {
                                    const PackageRow &p = CurrentState.Packages[i];

                                    if (NeedsApply(p))
                                    {
                                        StartAction(host, Action::Apply, p.Id, p.Version, std::wstring());
                                        return;
                                    }
                                }
                                break;
                            case Head::Restart:
                                PromptRestart(host->Window(), Str(IDS_OU_RESTART_NOTICE));
                                return;
                            case Head::Waiting:
                                StartAction(host, Action::Confirm, bannerId, bannerVersion, std::wstring());
                                return;
                            case Head::Failed:
                                StartAction(host, Action::Rollback, bannerId, bannerVersion, std::wstring());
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
            else if (p.Phase.empty() || p.Phase == "staged")
                page.Button(title, Printf(L"%s, %u", Widen(p.Type).c_str(), (unsigned)p.Files), L"box_20_regular",
                            Str(IDS_OU_UPDATE),
                            [host, pid, pver](int) { StartAction(host, Action::Apply, pid, pver, std::wstring()); });
            else if (p.Phase == "confirmed")
                page.Button(title, Str(IDS_OU_INSTALLED), L"box_20_regular", Str(IDS_OU_UNINSTALL),
                            [host, pid, pver](int)
                            {
                                if (Confirm(host->Window(), Str(IDS_OU_UNINSTALL), Str(IDS_OU_UNINSTALL_ASK),
                                            Str(IDS_OU_UNINSTALL)))
                                    StartAction(host, Action::Remove, pid, pver, std::wstring());
                            });
            else
                page.Info(title, Str(IDS_OU_INPROGRESS), L"box_20_regular");
        }
    }

    page.Group(Str(IDS_OU_MORE));
    page.Button(Str(IDS_OU_INSTALLPKG), std::wstring(), L"arrow_download_20_regular", Str(IDS_OU_BROWSE),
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
                        StartAction(host, Action::InstallPackageExe, std::string(), std::string(), path);
                });
    page.Navigate(Str(IDS_OU_HISTORY), std::wstring(), L"history_20_regular", PageId::OrosiUpdate, L"history");
    page.Button(Str(IDS_OU_EXPORT), std::wstring(), L"document_arrow_right_20_regular", Str(IDS_OU_EXPORT),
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
                        StartAction(host, Action::ExportLog, std::string(), std::string(), path);
                });
}
