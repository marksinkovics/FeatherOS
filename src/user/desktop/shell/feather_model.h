#ifndef FEATHEROS_USER_DESKTOP_SHELL_FEATHER_MODEL_H
#define FEATHEROS_USER_DESKTOP_SHELL_FEATHER_MODEL_H

#include "user/desktop/session/registry.h"
#include "user/desktop/shell/bar_model.h"

#include <string_view>

namespace FeatherOS::Desktop::Shell
{

// What a row of the Feather menu that is not a command of shell/commands names (D16).
constexpr std::string_view BarCommandForceQuitList = "system.force_quit";

constexpr std::string_view FeatherNeedsSettings = "Needs the Settings app";

// The Feather menu (M42 1.7, D16, D18): About, System Settings, Force Quit…, Lock Screen, Sleep,
// Restart…, Shut Down…, Log Out…. The rows that ask first only name their command; the shell's
// dialogs (A4) do the asking. Lock Screen and Sleep are disabled with the reason the command
// registry gives, System Settings while no app of that ID is registered.
BarMenu BuildFeatherMenu(const Session::Registry& registry);

} // namespace FeatherOS::Desktop::Shell

#endif
