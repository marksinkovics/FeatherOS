#ifndef FEATHEROS_USER_DESKTOP_WM_MENU_H
#define FEATHEROS_USER_DESKTOP_WM_MENU_H

#include "user/desktop/wm/geometry.h"

#include <stddef.h>
#include <stdint.h>

#include <string>
#include <vector>

// The window menu's model (design M40 1.7, D13): the prototype's windowItems(), the sizes of M41's
// `Menu` row, the selection and the keys' walk, and where it goes. Pure: no fonts (the width is the
// view's), no scene, no clock. What an item does is the compositor's.
namespace FeatherOS::Desktop::Wm
{

enum class MenuAction : uint8_t
{
    None,
    Minimize,
    // Maximize and Restore are the same action: setSnap(w, 'max') toggles.
    Snap,
    MoveToWorkspace,
    Close,
    ForceQuit,
};

enum class MenuIcon : uint8_t
{
    None,
    Minimize,
    Maximize,
    Close,
};

struct MenuItem
{
    enum class Kind : uint8_t
    {
        Action,
        Separator,
        Header,
    };

    Kind kind = Kind::Action;
    MenuAction action = MenuAction::None;
    // Snap's zone.
    Zone zone = Zone::None;
    // MoveToWorkspace's number, 1 to 9.
    uint32_t workspace = 0;
    MenuIcon icon = MenuIcon::None;
    // A check item shows a check column; `checked` fills it.
    bool check = false;
    bool checked = false;
    std::string text;
    std::string shortcut;
};

// What the rows depend on, read when the menu opens.
struct MenuContext
{
    Zone zone = Zone::None;
    uint32_t workspace = 1;
    uint32_t workspace_count = 4;
    // Only an unresponsive client's menu has Force Quit; the row is fixed at opening.
    bool unresponsive = false;
};

struct MenuChoice
{
    MenuAction action = MenuAction::None;
    Zone zone = Zone::None;
    uint32_t workspace = 0;

    bool operator==(const MenuChoice&) const = default;
};

// M41 1.6's `Menu`: padding 4 and a 1 px border round rows of 24, headers of 24 (padding 5 8 3 and
// a line of 16), separators of 9 (1 px and margins of 4); at least 190 wide; no taller than the
// output less 34, past which it scrolls.
constexpr int32_t MenuRowHeight = 24;
constexpr int32_t MenuHeaderHeight = 24;
constexpr int32_t MenuSeparatorHeight = 9;
constexpr int32_t MenuPadding = 4;
constexpr int32_t MenuBorder = 1;
constexpr int32_t MenuMinimumWidth = 190;
constexpr int32_t MenuOutputReserve = 34;
// D14: 3 px below the anchor, 6 px inside the output, never above the reserved top plus 2.
constexpr int32_t MenuAnchorGap = 3;
constexpr int32_t MenuOutputMargin = 6;
constexpr int32_t MenuTopMargin = 2;

class Menu
{
public:
    // The rows of windowItems() for the context.
    static std::vector<MenuItem> WindowItems(const MenuContext& context);

    // Opens the menu of `window` (not 0) on the output. `keyboard` selects the first action, as
    // Super+F5 does; a click leaves nothing selected until the pointer or a key chooses.
    void Open(uint32_t window, const MenuContext& context, bool keyboard, Size output);
    void Close();
    bool IsOpen() const;
    uint32_t Window() const;
    const std::vector<MenuItem>& Items() const;
    bool HasForceQuit() const;

    // The interface scale in thousandths (D35); the constants above are design pixels, and every
    // size and position this class gives is in device pixels.
    void SetScale(int32_t scale);
    int32_t Scale() const;
    // The border and the padding, on one side.
    int32_t Inset() const;

    // The box's size: the rows plus the padding and the border on both sides, and what shows of
    // it (the output less 34 at most).
    int32_t FullHeight() const;
    int32_t ShownHeight() const;
    // Rows only, from the padding's inside edge, before scrolling.
    int32_t ItemTop(size_t index) const;
    int32_t ItemHeight(size_t index) const;
    int32_t Scroll() const;
    // For restoring a state read from a scene file: cut to what the rows allow.
    void SetScroll(int32_t scroll);

    // The box's top-left for a menu `width` wide, anchored at the button, in the output.
    Rectangle Place(const Rectangle& anchor, int32_t width, int32_t reserved_top) const;

    // The action row at `y` pixels below the box's top, scrolling counted; -1 for a header, a
    // separator, the padding and the border, and anything outside the box's height.
    int ItemAt(int32_t y) const;
    int Selected() const;
    // Only an action row can be selected; -1 clears it.
    bool Select(int index);
    // Down and Up wrap; Home and End go to the first and last action row. From no selection Down
    // takes the first and Up the last.
    void Next();
    void Previous();
    void First();
    void Last();

    // The selected row's action; MenuAction::None for none.
    MenuChoice Choice() const;
    MenuChoice ChoiceOf(int index) const;

private:
    void Scrolled();

    bool m_open = false;
    uint32_t m_window = 0;
    std::vector<MenuItem> m_items;
    int m_selected = -1;
    int32_t m_scroll = 0;
    Size m_output{0, 0};
    int32_t m_scale = 1000;
};

} // namespace FeatherOS::Desktop::Wm

#endif
