#ifndef FEATHEROS_USER_DESKTOP_SHELL_BAR_CONTROLLER_H
#define FEATHEROS_USER_DESKTOP_SHELL_BAR_CONTROLLER_H

#include "user/desktop/shell/bar_model.h"
#include "user/desktop/shell/bar_tracking.h"
#include "user/desktop/shell/bar_view.h"
#include "user/ui/window.h"

#include <stddef.h>

#include <functional>
#include <string>

namespace FeatherOS::Desktop::Shell
{

// The bar's menus at work (M42 1.7, "Tracking"): the tracking says which item is open or has the
// keyboard, and the controller opens, moves and closes the popup and the keyboard to match.
class BarController final
{
public:
    struct Hooks
    {
        // A row of a menu was chosen; the popup is closed.
        std::function<void(const BarRow& row)> choose;
        // The bar needs the layer's keyboard (ShellFocus) while an item has it, and gives it back.
        std::function<void(bool on)> keyboard;
        std::function<void(const std::string& line)> say;
    };

    BarController(const BarModel& model, Hooks hooks);

    // The view's callbacks, to build it with; Attach follows before any event.
    BarView::Callbacks Callbacks();
    void Attach(UI::Window& window, BarView& view);

    BarMode Mode() const;
    size_t Item() const;
    // The item whose menu is open, or NoBarItem.
    size_t MenuItem() const;

    // Super+F2 and Super+Shift+Space.
    void Focus();
    void ToggleFeather();
    // The keyboard went elsewhere (the dock's).
    void Release();
    // After the model was arranged again.
    void Refresh();

private:
    void Track(bool changed, bool by_key = false);
    void Apply();
    void OpenMenu(size_t item);
    void MenuClosed();

    BarTracking m_tracking;
    const BarModel& m_model;
    Hooks m_hooks;
    UI::Window* m_window = nullptr;
    BarView* m_view = nullptr;
    size_t m_menu_item = NoBarItem;
    bool m_replacing = false;
    bool m_by_key = false;
    bool m_keyboard = false;
};

} // namespace FeatherOS::Desktop::Shell

#endif
