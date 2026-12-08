#ifndef FEATHEROS_USER_APPS_CALC_VIEW_H
#define FEATHEROS_USER_APPS_CALC_VIEW_H

#include "keypad.h"

#include "user/ui/controls/button.h"
#include "user/ui/controls/label.h"
#include "user/ui/menu_bar_model.h"
#include "user/ui/window.h"

#include <array>
#include <functional>
#include <string>

namespace FeatherOS::CalcApp
{

constexpr UI::Size WindowSize{250, 340};

// The Calculator's window (design M44 1.8): the display over the twenty keys. The keyboard works
// through shortcuts, not through a focused button, so Enter is always "=".
class View
{
public:
    // `finish` ends the window.
    View(UI::Window& window, std::function<void()> finish);
    View(const View&) = delete;
    View& operator=(const View&) = delete;

    void Press(Key key);
    // Called with the display after every key.
    void SetOnChange(std::function<void(const std::string&)> onChange);
    // Super+C and Ctrl+C: the display as it is, to the clipboard.
    void Copy();
    const UI::MenuBarModel& Menus() const;

    const Keypad& GetKeypad() const;
    UI::PushButton& ButtonFor(Key key);
    const UI::Label& DisplayLabel() const;

    // The key a keyboard key presses, if any: digits, the point, the four operators, "=", "%",
    // Enter and the keypad's, Backspace, and Escape for Clear.
    static bool KeyFor(uint16_t code, uint8_t modifiers, Key* key);

private:
    void Build();
    void BuildShortcuts();
    void BuildMenus();

    UI::Window& m_window;
    std::function<void()> m_finish;
    std::function<void(const std::string&)> m_onChange;
    Keypad m_keypad;
    UI::MenuBarModel m_menus;
    UI::Label* m_display = nullptr;
    std::array<UI::PushButton*, KeyCount> m_buttons{};
};

} // namespace FeatherOS::CalcApp

#endif
