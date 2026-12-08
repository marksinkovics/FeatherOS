#ifndef FEATHEROS_APPS_TERMINAL_GRID_VIEW_H
#define FEATHEROS_APPS_TERMINAL_GRID_VIEW_H

#include <stdint.h>

#include "user/apps/terminal/emulator.h"
#include "user/apps/terminal/palette.h"
#include "user/ui/widget.h"
#include "user/vt/selection.h"

namespace FeatherOS::Apps::Terminal
{

// The emulator's rows as a grid of cells of the code font, over the history when scrolled back.
// It paints what the emulator has when the toolkit asks; Update tells the toolkit which rows
// changed. Pointer and key handling belong to the program.
class GridView : public UI::Widget
{
public:
    static constexpr int32_t Padding = 8;
    static constexpr int32_t ScrollbarWidth = 12;

    explicit GridView(Emulator& emulator);

    // The cell box of the code font.
    static int32_t CellWidth(int32_t scale = 1000);
    static int32_t CellHeight(int32_t scale = 1000);
    static UI::Size SizeFor(uint32_t rows, uint32_t columns, int32_t scale = 1000);
    // Whole cells that fit `pixels`, at least 1 x 1.
    static UI::Size CellsFor(UI::Size pixels, int32_t scale = 1000);

    // Not owned; null for none. After the selection changes, call SelectionChanged.
    void SetSelection(const Vt::Selection* selection);
    void SelectionChanged();

    // Rows scrolled back from the screen.
    uint32_t Offset() const;
    void ScrollBy(int32_t lines);
    void ScrollToEnd();

    // Repaints what the emulator changed since the last call. While scrolled back, new output
    // moves the offset so the same lines stay in view.
    void Update();

    // The line and column under a point of the widget; false outside the grid.
    bool PositionAt(UI::Point point, Vt::Position* position) const;

    // Cells drawn since ResetPaintedCells.
    uint64_t PaintedCells() const;
    void ResetPaintedCells();

    UI::Size Measure(int32_t available_width) override;
    void Paint(Graphics::Canvas& canvas, const UI::PaintContext& context) override;
    bool Focusable() const override;
    bool ShowsFocusRing() const override;
    bool StateAffectsPaint() const override;

private:
    Emulator& m_emulator;
    const Vt::Selection* m_selection = nullptr;
    uint32_t m_offset = 0;
    uint64_t m_history_end = 0;
    uint32_t m_cursor_row = 0;
    uint32_t m_cursor_column = 0;
    bool m_cursor_shown = true;
    uint64_t m_painted = 0;

    void InvalidateRow(uint32_t row);
    void PaintRow(Graphics::Canvas& canvas, const Vt::Transcript& transcript, uint64_t top_line,
                  uint32_t row, const Palette& palette);
    void PaintScrollbar(Graphics::Canvas& canvas, const UI::Theme& theme);
};

} // namespace FeatherOS::Apps::Terminal

#endif
