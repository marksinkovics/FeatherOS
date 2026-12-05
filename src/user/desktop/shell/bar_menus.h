#ifndef FEATHEROS_USER_DESKTOP_SHELL_BAR_MENUS_H
#define FEATHEROS_USER_DESKTOP_SHELL_BAR_MENUS_H

#include "user/desktop/shell/bar_model.h"
#include "user/text/foreign.h"
#include "user/ui/menu.h"

#include <functional>
#include <string>

namespace FeatherOS::Desktop::Shell
{

// Text of another process in a toolkit menu, which draws plain strings (I15): invalid UTF-8,
// controls, and invisible or direction-changing code points become U+FFFD.
std::string MenuText(const Text::Foreign& text);

// The popup of a bar menu. A chosen row calls `choose` with a copy of the row; a disabled row
// shows its reason where the keys go, and can not be chosen. `edge` is the model's OnEdge: Left
// and Right while the menu is open.
UI::MenuModel MakeBarMenu(const BarMenu& menu, const std::function<void(const BarRow&)>& choose,
                          std::function<void(bool right)> edge);

} // namespace FeatherOS::Desktop::Shell

#endif
