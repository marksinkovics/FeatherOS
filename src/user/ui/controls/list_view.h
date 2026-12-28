#ifndef FEATHEROS_USER_UI_CONTROLS_LIST_VIEW_H
#define FEATHEROS_USER_UI_CONTROLS_LIST_VIEW_H

#include "../glyph_ids.h"
#include "../semantic.h"
#include "../text_cache.h"
#include "../widget.h"
#include "label.h"

#include <stddef.h>
#include <stdint.h>

#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace FeatherOS::UI
{

class Window;

// A single column of rows in a 1 px `line` box, `sunken`, radius 4 (design 1.6). Rows are 24 high
// with the radius and the 0 8 padding of a menu row; the selected one is `accent` with `on_accent`
// for its text and glyph; so is the row under the pointer, as in the prototype.
//
// The list is one widget that paints only the rows inside its clip, so it has no child per row,
// its height is the row count times 24 and scrolling it (inside a ScrollView) costs the visible
// rows, not the count. The box keeps its 4 px inset in every theme; a high-contrast theme draws a 2
// px border inside it.
//
// One Tab stop, with an item. Up and Down move the selection (from none, to the first or the last),
// Home and End go to the ends, and Enter activates the selection; a double click activates the row
// under it. A selection by key, by typing or by code is revealed in an enclosing ScrollView. A
// letter typed picks the next row whose text starts with it (case folded for ASCII, Latin-1, Greek
// and Cyrillic); the same letter again goes on to the next such row, and more letters within a
// second of each other make a prefix. A press on a row selects it; a press on the empty part does
// nothing but take the focus.
//
// The callbacks run last in the handler that caused them and may remove the list.
class ListView : public Widget
{
public:
    static constexpr int32_t RowHeight = 24;
    static constexpr int32_t Inset = 4;
    static constexpr int32_t RowPaddingX = 8;
    static constexpr int32_t GlyphSize = 14;
    static constexpr int32_t GlyphGap = 8;
    static constexpr uint32_t SearchTimeoutMs = 1000;
    // The most rows whose positions fit a 32-bit coordinate.
    static constexpr size_t MaximumItems = (INT32_MAX - 2 * Inset) / RowHeight;
    static constexpr size_t None = SIZE_MAX;

    // The window supplies the clock of the type-ahead search.
    explicit ListView(Window& window);

    // The new row's index, None at MaximumItems.
    size_t AddItem(std::string_view text, std::optional<GlyphId> glyph = std::nullopt);
    // A small button at the row's right end; `label` names it to assistive tools. A press there
    // neither selects nor activates the row.
    // The row's text color while it is not selected; none for the theme's text.
    void SetItemTone(size_t index, std::optional<Tone> tone);
    void SetTrailing(size_t index, GlyphId glyph, std::string_view label);
    void SetOnTrailing(std::function<void(size_t)> callback);
    // Empty for a row without a trailing button.
    Rectangle TrailingRectangle(size_t index) const;
    // Rows after it move up. A selection on it moves to the row that takes its place (the last
    // when it was the last, none when the list is empty); one after it follows its row. Never calls
    // the callbacks.
    void RemoveItem(size_t index);
    void Clear();
    size_t ItemCount() const;
    const std::string& ItemText(size_t index) const;
    // None when nothing is selected. An index past the last clears it. Never calls the callbacks;
    // reveals the row.
    size_t Selected() const;
    void SetSelected(size_t index);
    // Called with the index after a click, a key or a typed letter changed the selection.
    void SetOnChanged(std::function<void(size_t)> callback);
    // Called with the index on Enter and on a double click.
    void SetOnActivated(std::function<void(size_t)> callback);

    // The key of the row at `index`, kept through removals of other rows; 0 past the last. A key is
    // never given to another row. IndexOf is None for a key no row has.
    uint32_t KeyAt(size_t index) const;
    size_t IndexOf(uint32_t key) const;

    // The row's rectangle in the list's coordinates (full width less the inset).
    Rectangle RowRectangle(size_t index) const;
    // The row under a y in the list's coordinates, None between rows' ends and below the last.
    // The row a drag would be dropped onto, outlined in `accent`; None for no row.
    void SetDropTarget(size_t index);
    size_t DropTarget() const;
    size_t RowAt(int32_t y) const;

    Size Measure(int32_t available_width) override;
    void Paint(Graphics::Canvas& canvas, const PaintContext& context) override;
    bool Focusable() const override;
    bool ShowsFocusRing() const override;
    int32_t FocusRadius() const override;
    bool OnPointer(const PointerEvent& event) override;
    bool OnKey(const KeyEvent& event) override;
    bool OnText(char32_t code_point) override;
    void OnFocus(bool focused) override;
    // The list's node lists the rows that show and the selected one; a row's sub is its key.
    bool Describe(uint32_t sub, SemanticNode* node) const override;
    size_t SemanticChildren(uint32_t sub, size_t first, NodeId* out, size_t capacity,
                            size_t* total) const override;
    bool Perform(uint32_t sub, Action action, int32_t value, std::string_view text) override;

private:
    struct Item
    {
        std::string text;
        std::optional<GlyphId> glyph;
        std::optional<GlyphId> trailing;
        std::string trailing_label;
        std::optional<Tone> tone;
    };

    // Marks the semantic sub of a row's trailing button; keys count up from 1.
    static constexpr uint32_t TrailingBit = 0x80000000U;

    size_t TrailingUnder(Point position) const;
    void PressTrailing(size_t index);

    void PaintList(Graphics::Canvas& canvas, const Theme& theme);
    size_t RowUnder(Point position) const;
    void SetHover(size_t row);
    void Choose(size_t index);
    void Activate(size_t index);
    void Select(size_t index);
    void Search(char32_t letter);
    size_t FindPrefix(const std::vector<char32_t>& needle, size_t from) const;
    void RestartSearchTimer();
    void EndSearch();

    Window& m_window;
    mutable TextCache m_cache;
    std::vector<Item> m_items;
    ItemKeys m_keys;
    size_t m_selected;
    size_t m_hover;
    size_t m_drop_target = None;
    size_t m_armed = None;
    int64_t m_text_width;
    bool m_width_known;
    std::vector<char32_t> m_search;
    uint32_t m_search_timer;
    std::function<void(size_t)> m_on_changed;
    std::function<void(size_t)> m_on_activated;
    std::function<void(size_t)> m_on_trailing;
};

} // namespace FeatherOS::UI

#endif
