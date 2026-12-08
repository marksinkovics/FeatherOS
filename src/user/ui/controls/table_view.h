#ifndef FEATHEROS_USER_UI_CONTROLS_TABLE_VIEW_H
#define FEATHEROS_USER_UI_CONTROLS_TABLE_VIEW_H

#include "../text_cache.h"
#include "../widget.h"
#include "scroll_view.h"

#include <stddef.h>
#include <stdint.h>

#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace FeatherOS::UI
{

// Rows of cells under a header that stays put while the rows scroll (design 1.6; the prototype's
// task table). The header is `raised` with `muted` titles padded 4 8 over a 1 px `line`; a click on
// a title sorts by that column, a second reverses, and the sorted column's title ends in an arrow
// (U+2191 ascending, U+2193 descending). Cells are padded 3 8; the first column is left aligned
// and the others right aligned; a column added as a Number is set in `mono-16`, the others in
// `sans-16`. The selected row is `accent` with `on_accent` text, the row under the pointer
// `raised`, both across the whole width.
//
// Column widths: each column's natural width is its widest cell, or its title with room for the
// arrow, plus the padding; the width the table has is shared in proportion to the natural widths
// (the first columns taking the odd pixels), so a table that is wider than it needs grows its
// columns and a narrower one cuts every cell with an ellipsis. The widths follow the viewport, not
// the bar's gutter.
//
// Rows are kept in the order they were added, which is their index. Sorting only changes the order
// they are shown in (a Position), stably in either direction, so equal rows keep the order they
// were added in. A Number column compares by the number a cell starts with (to six decimals, a
// cell without one before every number), a Text column by the bytes with ASCII case folded. The
// selection is a row, so it follows its row through a sort or an edit, and a sort reveals it.
//
// The widget holds a ScrollView of the rows and paints only the rows inside its clip, so 10000
// rows cost what shows. It is one Tab stop with a row. Up and Down move the selection a row (from
// none, to the last or the first), Page Up and Down by the rows that show, Home and End go to the
// ends, Enter activates the selection; a double click activates the row under it. A press on a
// row selects it. There is no type-ahead search (the list has one).
//
// Left and Right move a current column of the header (never past the first and the last; the
// first press goes to the first or the last), underlined while the table has the focus, and Space
// sorts by it as a click on its title does: a column that is not sorted ascending, the sorted
// one reversed. A click on the table clears the current column. A reader sees the header's
// titles, then the rows that show and the selected one, each row with its cells (the first 255
// columns); the sub of a column header is its index plus 1, of a row its key shifted by 8 bits and
// of a cell the row's with the index plus 1 added.
//
// The callbacks run last in the handler that caused them and may remove the table.
class TableView : public Widget
{
public:
    static constexpr int32_t CellPaddingX = 8;
    static constexpr int32_t CellPaddingY = 3;
    static constexpr int32_t HeaderPaddingY = 4;
    static constexpr int32_t DefaultVisibleRows = 6;
    // So that a row's key shifted by 8 bits is a 32-bit sub (design 2.2).
    static constexpr size_t MaximumRows = (1 << 24) - 1;
    static constexpr size_t None = SIZE_MAX;

    enum class ColumnKind : uint8_t
    {
        Text,
        Number,
    };

    TableView();

    // The new column's index. Rows that have fewer cells than columns show empty ones; cells past
    // the last column are kept and not shown.
    size_t AddColumn(std::string_view title, ColumnKind kind = ColumnKind::Text);
    size_t ColumnCount() const;
    const std::string& ColumnTitle(size_t column) const;

    // The new row's index, None at MaximumRows.
    size_t AddRow(std::vector<std::string> cells);
    // Rows after it move up. A selection on it moves to the row that takes its place in the shown
    // order (the last when it was last, none when the table is empty); one after it follows its
    // row. Never calls the callbacks.
    void RemoveRow(size_t row);
    void Clear();
    size_t RowCount() const;
    const std::string& Cell(size_t row, size_t column) const;
    // Sorting by that column, if any, shows the row elsewhere; the selection follows the row.
    void SetCell(size_t row, size_t column, std::string_view text);

    // The selected row, None when there is none. An index past the last clears it. Never calls the
    // callbacks; reveals the row.
    size_t Selected() const;
    void SetSelected(size_t row);
    // Called with the row after a click or a key changed the selection.
    void SetOnChanged(std::function<void(size_t)> callback);
    // Called with the row on Enter and on a double click.
    void SetOnActivated(std::function<void(size_t)> callback);
    // Called with the column and the direction after a click on a title sorted.
    void SetOnSorted(std::function<void(size_t, bool)> callback);

    // None when the rows are in the order they were added.
    size_t SortColumn() const;
    bool SortAscending() const;
    // Out of range columns clear the sort. Never calls the callback.
    void SortBy(size_t column, bool ascending);
    // The key of the row at `index` (0 past the last), kept through sorts and removals of other
    // rows, and the index of a key (None for none).
    uint32_t KeyAt(size_t index) const;
    size_t IndexOf(uint32_t key) const;

    // Where a row is shown, and the row shown at a position (None past the last).
    size_t PositionOf(size_t row) const;
    size_t RowAtPosition(size_t position) const;

    // The rows that show at the table's height, as Measure asks for; the layout may give more or
    // less.
    void SetVisibleRows(int32_t rows);
    // `scale` is the root's text scale in thousandths.
    static int32_t RowHeight(int32_t text_scale = 1000, int32_t scale = 1000);
    static int32_t HeaderHeight(int32_t text_scale = 1000, int32_t scale = 1000);
    // The columns' widths at the viewport's width, summing to it.
    std::vector<int32_t> ColumnWidths() const;
    // The title's cell in the table's coordinates.
    Rectangle HeaderRectangle(size_t column) const;
    // A shown row's rectangle in the table's coordinates, as scrolled at the moment.
    Rectangle RowRectangle(size_t position) const;
    // The shown position under a y in the table's coordinates, None over the header and past the
    // last row.
    size_t PositionAtY(int32_t y) const;
    // Rows drawn so far, for tests of what a frame costs.
    uint64_t PaintedRows() const;
    // The scrolling part below the header.
    ScrollView& Scroller();
    const ScrollView& Scroller() const;

    Size Measure(int32_t available_width) override;
    void Arrange(const Rectangle& bounds) override;
    void Paint(Graphics::Canvas& canvas, const PaintContext& context) override;
    bool Focusable() const override;
    bool ShowsFocusRing() const override;
    int32_t FocusRadius() const override;
    bool StateAffectsPaint() const override;
    bool OnPointer(const PointerEvent& event) override;
    bool OnKey(const KeyEvent& event) override;
    bool Describe(uint32_t sub, SemanticNode* node) const override;
    size_t SemanticChildren(uint32_t sub, size_t first, NodeId* out, size_t capacity,
                            size_t* total) const override;
    bool Perform(uint32_t sub, Action action, int32_t value, std::string_view text) override;

private:
    class Body;
    class RowScroller;

    struct Column
    {
        std::string title;
        ColumnKind kind;
    };

    struct Row
    {
        std::vector<std::string> cells;
    };

    void MarkDirty();
    void EnsureOrder() const;
    void EnsureWidths() const;
    std::vector<int32_t> WidthsFor(int32_t total) const;
    int32_t ViewportWidth() const;
    Rectangle BodyRow(size_t position, int32_t width) const;
    void InvalidatePosition(size_t position);
    void Select(size_t row);
    void Choose(size_t row);
    void Activate(size_t row);
    void SetHover(size_t position);
    void HeaderPress(int32_t x);
    // What a click on a title and Space on the current column do.
    void SortByUser(size_t column);
    void NotifyHeader(size_t column);
    size_t CurrentHeaderColumn();
    void MoveHeaderColumn(bool forward);
    void ClearHeaderColumn();
    void DrawCellText(Graphics::Canvas& canvas, const Text::Style& style, const Rectangle& area,
                      const std::string& text, bool right, Graphics::Color color);
    void PaintHeader(Graphics::Canvas& canvas, const Theme& theme);
    void PaintRows(Graphics::Canvas& canvas, const Theme& theme, int32_t width);
    bool BodyPointer(const PointerEvent& event);

    std::vector<Column> m_columns;
    std::vector<Row> m_rows;
    ItemKeys m_keys;
    size_t m_header_column;
    size_t m_selected;
    size_t m_hover;
    size_t m_sort_column;
    bool m_ascending;
    int32_t m_visible_rows;

    mutable bool m_order_valid;
    mutable std::vector<size_t> m_order;
    mutable std::vector<size_t> m_position;
    mutable bool m_widths_known;
    mutable std::vector<int64_t> m_natural;

    mutable TextCache m_cache;
    uint64_t m_painted;
    RowScroller* m_scroll;
    Body* m_body;
    std::function<void(size_t)> m_on_changed;
    std::function<void(size_t)> m_on_activated;
    std::function<void(size_t, bool)> m_on_sorted;
};

} // namespace FeatherOS::UI

#endif
