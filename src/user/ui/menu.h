#ifndef FEATHEROS_USER_UI_MENU_H
#define FEATHEROS_USER_UI_MENU_H

#include "glyph_ids.h"
#include "widget.h"

#include <stddef.h>
#include <stdint.h>

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace FeatherOS::UI
{

class MenuModel;

struct MenuItem
{
    enum class Kind : uint8_t
    {
        Item,
        Separator,
        Header,
    };

    Kind kind = Kind::Item;
    std::string text;
    std::optional<GlyphId> glyph;
    // Shown right-aligned in the mono font; the menu does not act on it.
    std::string shortcut;
    // A check item: every row of a menu with one has the 12 px column for the mark, which shows
    // when `checked`. The menu never changes `checked`; the action does.
    bool check = false;
    bool checked = false;
    bool enabled = true;
    std::function<void()> action;
    // A row with a child menu opens it and never runs `action`.
    std::shared_ptr<MenuModel> submenu;
};

// What a menu shows and does (design 1.8.2). The reference an Add returns is valid until the next
// Add.
class MenuModel
{
public:
    MenuItem& AddItem(std::string_view text, std::function<void()> action = {});
    MenuItem& AddCheckItem(std::string_view text, bool checked, std::function<void()> action = {});
    // The child's rows; the reference stays valid as long as this model or a copy of it.
    MenuModel& AddSubmenu(std::string_view text);
    void AddSeparator();
    void AddHeader(std::string_view text);
    void Clear();

    size_t Count() const;
    const MenuItem& At(size_t index) const;
    MenuItem& At(size_t index);
    bool HasChecks() const;

    // The menu bar's neighbours: Left and Right (false and true) while the menu is open call
    // this; the menu itself stays open and does nothing else with them.
    void SetOnEdge(std::function<void(bool right)> callback);
    const std::function<void(bool right)>& OnEdge() const;

    // The menu is at least this many device pixels wide instead of its usual minimum; 0 keeps it.
    void SetMinimumWidth(int32_t pixels);
    int32_t MinimumWidth() const;

private:
    std::vector<MenuItem> m_items;
    std::function<void(bool)> m_on_edge;
    int32_t m_minimum_width = 0;
};

// The box of a menu: `raised`, a 1 px `line` border, radius 6, padding 4, at least 190 wide, and
// rows of 24 (design 1.6). The row under the pointer or the keyboard is `accent`. A menu taller
// than its maximum height scrolls, by wheel and by keeping the active row in view; it shows no bar.
//
// A press chooses nothing: the row is chosen when the left button is released over the row it
// was pressed on, or by Enter and Space. Choosing calls `OnChosen` and leaves the closing and the
// action to the owner. The shadow is the popup's, not the menu's.
class Menu : public Widget
{
public:
    static constexpr int32_t MinimumWidth = 190;
    static constexpr int32_t BorderWidth = 1;
    static constexpr int32_t Padding = 4;
    static constexpr int32_t Inset = BorderWidth + Padding;
    static constexpr int32_t RowHeight = 24;
    static constexpr int32_t RowPaddingX = 8;
    static constexpr int32_t RowGap = 8;
    static constexpr int32_t CheckSize = 12;
    static constexpr int32_t GlyphSize = 14;
    static constexpr int32_t ShortcutGap = 18;
    static constexpr int32_t SeparatorHeight = 9;
    static constexpr int32_t HeaderTop = 5;
    static constexpr int32_t HeaderBottom = 3;
    static constexpr int32_t ChevronSize = 8;
    static constexpr int32_t WheelStep = 48;
    static constexpr size_t None = SIZE_MAX;

    explicit Menu(MenuModel model);

    const MenuModel& Model() const;
    // The tallest the menu may be, scrolling beyond it; 0 for no limit.
    void SetMaximumHeight(int32_t height);
    // Called with the row's index when it is chosen.
    void SetOnChosen(std::function<void(size_t)> callback);
    // Instead of OnChosen for a row with a child menu.
    void SetOnSubmenu(std::function<void(size_t)> callback);
    // After a Press action chose a row: the owner finishes the choice outside the access call.
    void SetOnPressed(std::function<void()> callback);
    // The pointer moved onto another row (None between rows), or the rows scrolled under it.
    void SetOnPointerRow(std::function<void()> callback);
    bool HasSubmenu(size_t index) const;

    // The row the pointer or the keyboard is on, None for no row; only an enabled item can be.
    size_t ActiveRow() const;
    void SetActive(size_t index);
    // Up, Down, Home and End; they wrap, and skip separators, headers and disabled rows.
    void MoveNext();
    void MovePrevious();
    void MoveFirst();
    void MoveLast();
    // Calls OnChosen for the active row; false with none.
    bool ChooseActive();

    // The row's rectangle in the menu's coordinates, scrolling applied.
    Rectangle RowRectangle(size_t index) const;
    // The row at a point in the menu's coordinates, None between rows and outside the box.
    size_t RowAt(Point position) const;
    int32_t Scroll() const;
    int32_t MaximumScroll() const;

    Size Measure(int32_t available_width) override;
    void Paint(Graphics::Canvas& canvas, const PaintContext& context) override;
    // The rows say what is active; the widget's own hover and press change nothing.
    bool StateAffectsPaint() const override;
    bool OnPointer(const PointerEvent& event) override;
    // Up, Down, Home, End, Enter and Space; true when taken. Escape, Left and Right are the
    // window's.
    bool OnKey(const KeyEvent& event) override;

    // Sub 0 is the menu; row `index` of the model is sub `index + 1`, separators and headers
    // included.
    bool Describe(uint32_t sub, SemanticNode* node) const override;
    size_t SemanticChildren(uint32_t sub, size_t first, NodeId* out, size_t capacity,
                            size_t* total) const override;
    bool Perform(uint32_t sub, Action action, int32_t value, std::string_view text) override;

private:
    struct Row
    {
        int32_t top;
        int32_t height;
    };

    void Layout();
    bool Selectable(size_t index) const;
    void Choose(size_t index);
    void SetScroll(int64_t scroll);
    void Reveal(size_t index);
    void PaintRow(Graphics::Canvas& canvas, const Theme& theme, size_t index, bool active);

    MenuModel m_model;
    int32_t m_maximum_height;
    std::function<void(size_t)> m_on_chosen;
    std::function<void(size_t)> m_on_submenu;
    std::function<void()> m_on_pressed;
    std::function<void()> m_on_pointer_row;
    std::vector<Row> m_rows;
    int32_t m_width;
    int32_t m_content_height;
    int32_t m_scroll;
    size_t m_active;
    bool m_active_by_pointer;
    size_t m_press;
};

} // namespace FeatherOS::UI

#endif
