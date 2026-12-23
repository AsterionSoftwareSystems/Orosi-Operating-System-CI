/*
 * PROJECT:     Orosi software management
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Error conditions, read-only action preparation, action execution
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "detail.h"

namespace orosi::software {

namespace {

class SoftwareCategory final : public std::error_category {
public:
    const char* name() const noexcept override { return "orosi.software"; }

    std::string message(int value) const override
    {
        switch (static_cast<errc>(value))
        {
        case errc::not_found: return "The program is not installed";
        case errc::stale_identity: return "The program registration changed";
        case errc::source_unavailable: return "The installed-program source could not be read";
        case errc::partial_inventory: return "Only part of the installed programs could be read";
        case errc::unsupported_action: return "The action is not supported for this program";
        case errc::invalid_registration: return "The program registration is invalid";
        case errc::untrusted_command: return "The uninstall command is not trusted";
        case errc::access_denied: return "Access denied";
        case errc::elevation_cancelled: return "The administrator prompt was cancelled";
        case errc::launch_failed: return "The installer could not be started";
        case errc::installer_busy: return "Another installation is in progress";
        case errc::installer_failed: return "The installer reported a failure";
        case errc::result_unknown: return "The result of the installer is unknown";
        }
        return "Unknown software management error";
    }
};

} // namespace

const std::error_category& software_category() noexcept
{
    static const SoftwareCategory category;
    return category;
}

std::error_code make_error_code(errc e) noexcept
{
    return std::error_code(static_cast<int>(e), software_category());
}

PrepareResult prepare(const PrepareRequest& request, std::stop_token stop)
{
    if (stop.stop_requested())
        return PrepareResult{ResolveStatus::source_unavailable, std::nullopt, std::make_error_code(std::errc::operation_canceled)};

    ResolveResult resolved = resolve(request.program);
    if (resolved.status != ResolveStatus::found)
        return PrepareResult{resolved.status, std::nullopt, resolved.error};

    const InstalledProgram& p = *resolved.program;
    PreparedAction action{};
    action.program = p.id;
    action.action = request.action;
    action.display_name = p.display_name;
    action.publisher = p.publisher;
    action.scope = std::holds_alternative<MsiProgramId>(p.id.source_identity)
        ? (std::get<MsiProgramId>(p.id.source_identity).context == MsiContext::machine ? Scope::machine : Scope::current_user)
        : std::get<ArpProgramId>(p.id.source_identity).scope;
    switch (request.action)
    {
    case Action::uninstall: action.capable = p.can_uninstall; break;
    case Action::modify: action.capable = p.can_modify; break;
    case Action::repair: action.capable = p.can_repair; break;
    }
    /* TODO: enable actions once the hostile-command fixtures land; until then every action is blocked */
    action.blocked_reason = make_error_code(errc::unsupported_action);
    action.elevation = ElevationExpectation::blocked;
    return PrepareResult{ResolveStatus::found, std::move(action), {}};
}

ActionResult execute(const ActionRequest&, std::stop_token)
{
    return ActionResult{Outcome::blocked, make_error_code(errc::unsupported_action), std::nullopt, Reboot::none, ChangeState::no};
}

} // namespace orosi::software
