#ifndef FEATHEROS_USER_DESKTOP_SHELL_BAR_TRACKING_H
#define FEATHEROS_USER_DESKTOP_SHELL_BAR_TRACKING_H

#include "user/desktop/shell/bar_model.h"

#include <stddef.h>
#include <stdint.h>

namespace FeatherOS::Desktop::Shell
{

enum class BarMode : uint8_t
{
    Idle,
    // The keyboard is on an item of the bar (Super+F2) and no menu is open.
    Focused,
    Open,
};

// Which menu of the bar is open or has the keyboard (M42 1.7, "Tracking"). It moves among the
// shown items that open a menu, the Feather first, and wraps. Every call returns whether the
// mode or the item changed; the shell then opens, moves or closes the menu to match.
class BarTracking final
{
public:
    explicit BarTracking(const BarModel& model);

    BarMode Mode() const;
    // NoBarItem while Idle.
    size_t Item() const;

    // A press on an item: opens its menu; on the open item it closes; on another item that opens
    // no menu, or on the bar's rest, it ends the tracking.
    bool Press(size_t item);
    // The pointer reaching an item: with a menu open, opens that item's menu instead.
    bool Hover(size_t item);
    // Super+F2: the keyboard on the Feather; from an open menu, on its title.
    bool Focus();
    // Super+Shift+Space: the Feather's menu, or closes it when it is the open one.
    bool ToggleFeather();
    // Focused: Left and Right.
    bool Move(int delta);
    // Open: Left and Right of a menu.
    bool Edge(bool right);
    // Focused: Down, Enter, Space.
    bool Enter();
    // Focused: Escape.
    bool Leave();
    // The popup went, by a choice, Escape or a press elsewhere.
    bool MenuClosed();
    // After the model changed: ends the tracking if the item no longer opens a menu.
    bool Reconcile();

private:
    bool Set(BarMode mode, size_t item);
    bool Step(int delta);

    const BarModel& m_model;
    BarMode m_mode = BarMode::Idle;
    size_t m_item = NoBarItem;
};

} // namespace FeatherOS::Desktop::Shell

#endif
