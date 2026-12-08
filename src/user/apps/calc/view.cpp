#include "view.h"

#include "user/ui/clipboard.h"
#include "user/ui/event.h"
#include "user/ui/keymap.h"
#include "user/ui/layout.h"

#include <utility>

namespace FeatherOS::CalcApp
{

namespace
{

constexpr uint16_t KeyEscape = 1;
constexpr uint16_t KeyBackspace = 14;
constexpr uint16_t KeyEnter = 28;
constexpr uint16_t KeyC = 46;
constexpr uint16_t KeypadEnter = 96;
constexpr uint16_t LastKeyCode = 127;
constexpr int32_t Margin = 12;

struct Cell
{
    Key key;
    const char* text;
};

// The prototype's order, four to a row.
constexpr Cell Cells[KeyCount] = {
    {Key::Clear, "C"},         {Key::Negate, "\xC2\xB1"},   {Key::Percent, "%"},
    {Key::Divide, "\xC3\xB7"}, {Key::Digit7, "7"},          {Key::Digit8, "8"},
    {Key::Digit9, "9"},        {Key::Multiply, "\xC3\x97"}, {Key::Digit4, "4"},
    {Key::Digit5, "5"},        {Key::Digit6, "6"},          {Key::Subtract, "-"},
    {Key::Digit1, "1"},        {Key::Digit2, "2"},          {Key::Digit3, "3"},
    {Key::Add, "+"},           {Key::Digit0, "0"},          {Key::Point, "."},
    {Key::Backspace, "Del"},   {Key::Equals, "="},
};

bool IsOperator(Key key)
{
    return key == Key::Divide || key == Key::Multiply || key == Key::Subtract || key == Key::Add ||
           key == Key::Equals;
}

// A click presses it; the keyboard has its own path, so it never takes the focus, and Enter
// cannot press the button the pointer last used.
class KeyButton : public UI::PushButton
{
public:
    using PushButton::PushButton;

    bool Focusable() const override
    {
        return false;
    }
};

} // namespace

View::View(UI::Window& window, std::function<void()> finish)
    : m_window(window), m_finish(std::move(finish))
{
    Build();
    BuildShortcuts();
    BuildMenus();
}

void View::Build()
{
    auto content = std::make_unique<UI::Box>(UI::Box::Direction::Column);
    content->SetRole(UI::Role::Window);
    content->SetLabel("Calculator");
    content->SetSpacing(Margin);
    content->SetPadding({Margin, Margin, Margin, Margin});

    auto display = std::make_unique<UI::Label>(m_keypad.Display(), UI::TypeRole::Display);
    display->SetLabel("Display");
    UI::LayoutParams right;
    right.align = UI::Align::End;
    display->SetLayout(right);
    m_display = display.get();
    content->Add(std::move(display));

    UI::LayoutParams grows;
    grows.stretch = 1;
    UI::LayoutParams cell_layout;
    cell_layout.stretch = 1;
    cell_layout.align = UI::Align::Center;
    auto grid = std::make_unique<UI::Box>(UI::Box::Direction::Column);
    grid->SetSpacing(1);
    grid->SetLayout(grows);
    for (size_t row = 0; row < KeyCount / 4; ++row)
    {
        auto line = std::make_unique<UI::Box>(UI::Box::Direction::Row);
        line->SetSpacing(1);
        line->SetLayout(grows);
        for (size_t column = 0; column < 4; ++column)
        {
            const Cell& cell = Cells[row * 4 + column];
            auto button = std::make_unique<KeyButton>(cell.text, IsOperator(cell.key)
                                                                     ? UI::ButtonKind::Primary
                                                                     : UI::ButtonKind::Default);
            // A push button is ControlHeight tall whatever its cell is.
            button->SetLayout(cell_layout);
            const Key key = cell.key;
            button->SetOnActivated([this, key] { Press(key); });
            m_buttons[static_cast<size_t>(key)] = button.get();
            line->Add(std::move(button));
        }
        grid->Add(std::move(line));
    }
    content->Add(std::move(grid));
    m_window.GetRoot().SetContent(std::move(content));
}

bool View::KeyFor(uint16_t code, uint8_t modifiers, Key* key)
{
    if (code == KeyEnter || code == KeypadEnter)
    {
        *key = Key::Equals;
        return modifiers == 0;
    }
    if (code == KeyEscape)
    {
        *key = Key::Clear;
        return modifiers == 0;
    }
    if (code == KeyBackspace)
    {
        *key = Key::Backspace;
        return modifiers == 0;
    }
    if (modifiers != 0 && modifiers != UI::Mask(UI::Modifier::Shift))
    {
        return false;
    }
    const char32_t point = UI::KeyToCodePoint(code, modifiers);
    switch (point)
    {
    case '.':
        *key = Key::Point;
        return true;
    case '%':
        *key = Key::Percent;
        return true;
    case '/':
        *key = Key::Divide;
        return true;
    case '*':
        *key = Key::Multiply;
        return true;
    case '-':
        *key = Key::Subtract;
        return true;
    case '+':
        *key = Key::Add;
        return true;
    case '=':
        *key = Key::Equals;
        return true;
    default:
        break;
    }
    if (point >= '0' && point <= '9')
    {
        *key = static_cast<Key>(point - '0');
        return true;
    }
    return false;
}

void View::BuildShortcuts()
{
    for (uint16_t code = 1; code <= LastKeyCode; ++code)
    {
        for (const uint8_t modifiers : {uint8_t{0}, UI::Mask(UI::Modifier::Shift)})
        {
            Key key;
            if (KeyFor(code, modifiers, &key))
            {
                m_window.AddShortcut(code, modifiers, [this, key] { Press(key); });
            }
        }
    }
    for (const uint8_t command : {UI::Mask(UI::Modifier::Super), UI::Mask(UI::Modifier::Control)})
    {
        m_window.AddShortcut(KeyC, command, [this] { Copy(); });
    }
}

void View::BuildMenus()
{
    UI::MenuModel* file = m_menus.AddMenu("File");
    file->AddItem("Close", [this] { m_finish(); }).shortcut = "Super+W";
    UI::MenuModel* edit = m_menus.AddMenu("Edit");
    edit->AddItem("Copy", [this] { Copy(); }).shortcut = "Super+C";
}

void View::Press(Key key)
{
    m_keypad.Press(key);
    m_display->SetText(m_keypad.Display());
    if (m_onChange)
    {
        m_onChange(m_keypad.Display());
    }
}

void View::SetOnChange(std::function<void(const std::string&)> onChange)
{
    m_onChange = std::move(onChange);
}

void View::Copy()
{
    UI::Clipboard::Set(m_keypad.Display());
}

const UI::MenuBarModel& View::Menus() const
{
    return m_menus;
}

const Keypad& View::GetKeypad() const
{
    return m_keypad;
}

UI::PushButton& View::ButtonFor(Key key)
{
    return *m_buttons[static_cast<size_t>(key)];
}

const UI::Label& View::DisplayLabel() const
{
    return *m_display;
}

} // namespace FeatherOS::CalcApp
