#ifndef FEATHEROS_USER_UI_CONTROLS_ICON_GRID_H
#define FEATHEROS_USER_UI_CONTROLS_ICON_GRID_H

#include "../glyph_ids.h"
#include "../tokens.h"
#include "../text_cache.h"
#include "../widget.h"

#include <stddef.h>
#include <stdint.h>

#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace FeatherOS::UI
{

// Cells in rows, each a 32 px picture above a label of at most two lines (design 1.6; the
// prototype's file grid): as many columns as fit at least MinimumCellWidth wide, Gap apart, in a
// Padding border, the cells sharing the width and the first columns the odd pixels. The picture is
// a glyph in `accent` or `muted`, or an app's tile. A cell is `raised` under the pointer, and the
// selected one `accent_soft`, radius 6 both. The label is `text`, centred, broken at a space or
// anywhere it must, and cut with an ellipsis after the second line. Every cell is as tall as one
// with two lines, so the rows keep their place whatever the labels.
//
// Like ListView the grid is one widget that paints the cells inside its clip, so it has no child
// per cell and a long grid costs what it shows. It is one Tab stop with an item, and the ring is
// drawn round the whole grid. Left and Right move by one cell (to the next or the previous row at
// the ends), Up and Down by a row (Down from a row above a shorter last row goes to its last cell,
// and from the last row does nothing), Home and End to the first and last cell, Enter activates; a
// double click activates the cell. A press on a cell selects it, on a gap or the border only takes
// the focus. A selection by key or by code is revealed in an enclosing ScrollView. There is no
// type-ahead search (the list has one).
//
// With multiple selection (off by default) Super+click toggles a cell, Shift+click and Shift with a
// move key select the cells from the anchor (the last cell clicked alone or toggled), a drag from
// a gap selects the cells the band touches (adding to the selection with Shift, toggling with
// Super), Super+A selects every cell and Escape and a click on a gap clear. A press on one of
// several selected cells keeps them, for a drag, and selects it alone on a release that did not
// move; a double click then activates with the selection restored. Selected() is the lead cell,
// selected whenever any is; on_changed also reports a selection that became empty, with None.
//
// The callbacks run last in the handler that caused them and may remove the grid.
class IconGrid : public Widget
{
public:
    static constexpr int32_t MinimumCellWidth = 76;
    static constexpr int32_t Gap = 3;
    static constexpr int32_t Padding = 8;
    static constexpr int32_t IconSize = 32;
    static constexpr int32_t MaximumIconSize = 256;
    // Room beside an icon that is wider than the minimum cell.
    static constexpr int32_t IconPadding = 12;
    static constexpr int32_t CellPaddingX = 2;
    static constexpr int32_t CellPaddingY = 6;
    static constexpr int32_t LabelGap = 3;
    static constexpr int32_t LabelLines = 2;
    static constexpr size_t MaximumItems = 1 << 24;
    static constexpr size_t None = SIZE_MAX;

    enum class Tone : uint8_t
    {
        Accent,
        Muted,
    };

    IconGrid();

    // The new cell's index, None at MaximumItems.
    size_t AddItem(std::string_view text, GlyphId glyph, Tone tone = Tone::Accent);
    size_t AddAppItem(std::string_view text, AppId app);
    // An app-style tile of `glyph` in `color` (0xRRGGBB).
    size_t AddTileItem(std::string_view text, GlyphId glyph, uint32_t color);
    // Cells after it move up. A selection on it moves to the cell that takes its place (the last
    // when it was the last, none when the grid is empty); one after it follows its cell. Never
    // calls the callbacks.
    void RemoveItem(size_t index);
    void Clear();
    size_t ItemCount() const;
    const std::string& ItemText(size_t index) const;
    // None when nothing is selected. An index past the last clears it. Never calls the callbacks;
    // reveals the cell.
    size_t Selected() const;
    void SetSelected(size_t index);
    void SetMultipleSelection(bool on);
    bool IsSelected(size_t index) const;
    size_t SelectedCount() const;
    // In index order.
    std::vector<size_t> SelectedItems() const;
    // Never calls the callbacks. Indices past the last are skipped; a lead that is not selected
    // becomes the first selected. Only the lead without multiple selection.
    void SetSelectedItems(const std::vector<size_t>& items, size_t lead = None);
    // The drag's band in the grid's coordinates; empty when there is none.
    Rectangle Band() const;
    // The cell a drag would be dropped into, outlined in `accent`; None for no cell.
    void SetDropTarget(size_t index);
    size_t DropTarget() const;
    // Called with the index after a click or a key changed the selection.
    void SetOnChanged(std::function<void(size_t)> callback);
    // Called with the index on Enter and on a double click.
    void SetOnActivated(std::function<void(size_t)> callback);
    // A click alone activates, as in a list of destinations.
    void SetActivateOnClick(bool on);
    // A cell is at least as wide as the widest word of any label, so no word breaks onto a second
    // line. Measured over every item: for small grids only.
    void SetWholeWords(bool on);
    // The icon's side in design pixels, 16 to MaximumIconSize; the cell grows with it.
    void SetIconSize(int32_t design_px);
    int32_t IconSizeDesign() const;

    // The key of the cell at `index` (0 past the last) and the index of a key (None for none).
    uint32_t KeyAt(size_t index) const;
    size_t IndexOf(uint32_t key) const;

    // As of the grid's width.
    int32_t Columns() const;
    // `scale` is the root's text scale in thousandths.
    static int32_t CellHeight(int32_t text_scale = 1000, int32_t scale = 1000,
                              int32_t icon_size = IconSize);
    // The cell's rectangle in the grid's coordinates; empty past the last cell.
    Rectangle CellRectangle(size_t index) const;
    // Cells drawn so far, for tests of what a frame costs.
    uint64_t PaintedCells() const;
    // The cell under a point, None on a gap, the border, below the last row and past the last cell.
    size_t CellAt(Point point) const;
    // The label's lines as drawn at a cell width; the second is empty for a label of one line. The
    // second is not yet cut with an ellipsis.
    static void SplitLabel(std::string_view text, int32_t width, std::string* first,
                           std::string* second, int32_t scale = 1000);

    Size Measure(int32_t available_width) override;
    void Arrange(const Rectangle& bounds) override;
    void Paint(Graphics::Canvas& canvas, const PaintContext& context) override;
    bool Focusable() const override;
    bool ShowsFocusRing() const override;
    int32_t FocusRadius() const override;
    bool StateAffectsPaint() const override;
    bool OnPointer(const PointerEvent& event) override;
    bool OnKey(const KeyEvent& event) override;
    // The grid's node lists the cells that show and the selected one; a cell's sub is its key.
    bool Describe(uint32_t sub, SemanticNode* node) const override;
    size_t SemanticChildren(uint32_t sub, size_t first, NodeId* out, size_t capacity,
                            size_t* total) const override;
    bool Perform(uint32_t sub, Action action, int32_t value, std::string_view text) override;

private:
    struct Item
    {
        std::string text;
        std::optional<GlyphId> glyph;
        std::optional<AppId> app;
        Tone tone;
        std::optional<uint32_t> color;
    };

    struct Plan
    {
        int32_t columns;
        int64_t base;
        int64_t remainder;
    };

    Plan PlanFor(int32_t width) const;
    int32_t MinimumCell() const;
    Rectangle CellAtPosition(const Plan& plan, size_t index) const;
    size_t Add(Item item);
    void Choose(size_t index);
    void Select(size_t index);
    void Activate(size_t index);
    void SetHover(size_t index);
    bool PressMultiple(const PointerEvent& event, size_t cell);
    void MoveBand(Point point);
    void EndBand();
    std::vector<bool> Range(size_t from, size_t to) const;
    // Marks the cells and calls on_changed when anything changed.
    void ChooseMarks(std::vector<bool> marks, size_t lead);
    bool ApplyMarks(std::vector<bool> marks, size_t lead);
    void InvalidateCell(size_t index);
    void PaintCell(Graphics::Canvas& canvas, const Theme& theme, const Rectangle& cell,
                   const Item& item, bool selected, bool hovered);
    void PaintGrid(Graphics::Canvas& canvas, const Theme& theme);

    mutable TextCache m_cache;
    std::vector<Item> m_items;
    ItemKeys m_keys;
    size_t m_selected;
    size_t m_hover;
    size_t m_drop_target = None;
    uint64_t m_painted;
    int32_t m_columns;
    bool m_reveal_after_layout;
    bool m_activate_on_click = false;
    bool m_multiple = false;
    // Parallel to m_items; only read with multiple selection.
    std::vector<bool> m_marks;
    size_t m_mark_count = 0;
    size_t m_anchor = None;
    // A press on one of several selected cells, which selects it alone on a release without a move.
    size_t m_pending = None;
    Point m_press{0, 0};
    std::vector<bool> m_collapsed_from;
    size_t m_collapsed_cell = None;
    bool m_banding = false;
    uint8_t m_band_modifiers = 0;
    Rectangle m_band{0, 0, 0, 0};
    std::vector<bool> m_band_base;
    bool m_whole_words = false;
    int32_t m_icon_size = IconSize;
    mutable int32_t m_word_width = 0;
    mutable int32_t m_word_text_scale = 0;
    mutable int32_t m_word_scale = 0;
    mutable bool m_word_stale = true;
    std::function<void(size_t)> m_on_changed;
    std::function<void(size_t)> m_on_activated;
};

} // namespace FeatherOS::UI

#endif
