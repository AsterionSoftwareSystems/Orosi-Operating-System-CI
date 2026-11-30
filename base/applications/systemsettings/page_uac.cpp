/*
 * PROJECT:     LiberNT Settings
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     User Account Control page: effective EnableLUA state, restart ask, notify slider
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "settings.h"

static const LPCWSTR UacPolicyKey = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Policies\\System";
static const LPCWSTR UacBootKey = L"SYSTEM\\CurrentControlSet\\Control\\Session Manager";

static int
SliderPosition(DWORD admin, DWORD secureDesktop)
{
    if (admin == 0 && secureDesktop == 0)
        return 0;
    if (secureDesktop == 0)
        return 1;
    if (admin == 2 && secureDesktop == 1)
        return 3;
    return 2;
}

static std::wstring
SliderLabel(int position)
{
    switch (position)
    {
        case 0: return Str(IDS_UAC_LVL_NEVER);
        case 1: return Str(IDS_UAC_LVL_NODIM);
        case 3: return Str(IDS_UAC_LVL_ALWAYS);
        default: return Str(IDS_UAC_LVL_DEFAULT);
    }
}

static void
ApplySlider(int position, HWND owner)
{
    DWORD admin = 5, secureDesktop = 1;
    LONG error;

    switch (position)
    {
        case 0:
            admin = 0;
            secureDesktop = 0;
            break;
        case 1:
            admin = 5;
            secureDesktop = 0;
            break;
        case 3:
            admin = 2;
            secureDesktop = 1;
            break;
        default:
            break;
    }

    error = RegSetKeyValueW(HKEY_LOCAL_MACHINE, UacPolicyKey, L"ConsentPromptBehaviorAdmin",
                            REG_DWORD, &admin, sizeof(admin));
    if (error == ERROR_SUCCESS)
    {
        error = RegSetKeyValueW(HKEY_LOCAL_MACHINE, UacPolicyKey, L"PromptOnSecureDesktop",
                                REG_DWORD, &secureDesktop, sizeof(secureDesktop));
    }
    if (error != ERROR_SUCCESS)
    {
        /* TODO: elevate this write through AppInfo once Settings runs with a filtered token */
        ShowError(owner, error);
    }
}

void
BuildUac(PageBuilder &page)
{
    SettingsHost *host = page.Host;
    DWORD boot = ReadDword(HKEY_LOCAL_MACHINE, UacBootKey, L"EnableLUABoot", (DWORD)-1);
    DWORD current = ReadDword(HKEY_LOCAL_MACHINE, UacPolicyKey, L"EnableLUA", 0);
    DWORD admin = ReadDword(HKEY_LOCAL_MACHINE, UacPolicyKey, L"ConsentPromptBehaviorAdmin", 5);
    DWORD secureDesktop = ReadDword(HKEY_LOCAL_MACHINE, UacPolicyKey, L"PromptOnSecureDesktop", 1);
    DWORD effective = boot == (DWORD)-1 ? current : boot;

    page.Group(Str(IDS_PAGE_UAC));
    page.Info(Str(IDS_UAC_STATE), effective ? Str(IDS_UAC_ON) : Str(IDS_UAC_OFF), L"shield_20_regular");

    if (boot != (DWORD)-1 && current != boot)
    {
        page.Button(Str(IDS_UAC_RESTART_TITLE), Str(IDS_UAC_RESTART_DESC), L"arrow_clockwise_20_regular",
                    Str(IDS_RESTART_NOW),
                    [host](int)
                    {
                        PromptRestart(host->Window(), Str(IDS_UAC_RESTART_DESC));
                    });
    }

    page.Group(Str(IDS_UAC_NOTIFY));
    page.Slider(Str(IDS_UAC_NOTIFY), Str(IDS_UAC_NOTIFY_DESC), L"shield_checkmark_20_regular", 0, 3,
                SliderPosition(admin, secureDesktop),
                [host](int position) { ApplySlider(position, host->Window()); })
        .Label = [](int position) { return SliderLabel(position); };
}
