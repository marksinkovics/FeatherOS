#include "user/apps/terminal/grid_view.h"

#include <algorithm>
#include <string>

#include "user/apps/terminal/palette.h"
#include "user/text/utf8.h"
#include "user/ui/fonts.h"

namespace FeatherOS::Apps::Terminal
{

namespace
{

constexpr int32_t MinimumThumb = 16;

struct Colours
{
    Graphics::Color foreground;
    Graphics::Color background;

    bool operator==(const Colours&) const = default;
};

} // namespace

GridView::GridView(Emulator& emulator) : m_emulator(emulator)
{
    m_history_end = emulator.History().EndLine();
}

int32_t GridView::CellWidth(int32_t scale)
{
    return std::max(UI::FontOf(UI::TypeRole::Mono, scale).CellWidth(), 1);
}

int32_t GridView::CellHeight(int32_t scale)
{
    return std::max(UI::FontOf(UI::TypeRole::Mono, scale).LineHeight(), 1);
}

UI::Size GridView::SizeFor(uint32_t rows, uint32_t columns, int32_t scale)
{
    const int32_t padding = UI::ScalePx(Padding, scale);
    return {2 * padding + UI::ScalePx(ScrollbarWidth, scale) +
                static_cast<int32_t>(columns) * CellWidth(scale),
            2 * padding + static_cast<int32_t>(rows) * CellHeight(scale)};
}

UI::Size GridView::CellsFor(UI::Size pixels, int32_t scale)
{
    const int32_t padding = UI::ScalePx(Padding, scale);
    const int32_t columns =
        (pixels.width - 2 * padding - UI::ScalePx(ScrollbarWidth, scale)) / CellWidth(scale);
    const int32_t rows = (pixels.height - 2 * padding) / CellHeight(scale);
    return {std::max(columns, 1), std::max(rows, 1)};
}

void GridView::SetSelection(const Vt::Selection* selection)
{
    m_selection = selection;
    Invalidate();
}

void GridView::SelectionChanged()
{
    Invalidate();
}

uint32_t GridView::Offset() const
{
    return m_offset;
}

void GridView::ScrollBy(int32_t lines)
{
    const int64_t wanted = int64_t{m_offset} + lines;
    const auto offset =
        static_cast<uint32_t>(std::clamp<int64_t>(wanted, 0, m_emulator.History().Rows()));
    if (offset != m_offset)
    {
        m_offset = offset;
        Invalidate();
    }
}

void GridView::ScrollToEnd()
{
    ScrollBy(-static_cast<int32_t>(m_offset));
}

void GridView::InvalidateRow(uint32_t row)
{
    const int32_t height = CellHeight(Scale());
    Invalidate({0, Px(Padding) + static_cast<int32_t>(row) * height, Bounds().width, height});
}

void GridView::Update()
{
    Vt::DamageSet damage;
    int32_t scrolled = 0;
    m_emulator.Screen().TakeDamage(&damage, &scrolled);
    const Vt::Scrollback& history = m_emulator.History();
    const uint64_t pushed = history.EndLine() - m_history_end;
    m_history_end = history.EndLine();
    const uint32_t before = m_offset;
    if (m_offset > 0)
    {
        m_offset = static_cast<uint32_t>(std::min<uint64_t>(m_offset + pushed, history.Rows()));
    }
    m_offset = std::min(m_offset, history.Rows());

    const uint32_t rows = m_emulator.Rows();
    bool any = scrolled != 0 || pushed != 0 || before != m_offset;
    for (uint32_t row = 0; row < rows && !any; ++row)
    {
        any = damage.Has(row);
    }
    const Vt::Screen& screen = m_emulator.Screen();
    const bool moved = screen.CursorRow() != m_cursor_row ||
                       screen.CursorColumn() != m_cursor_column ||
                       screen.CursorShown() != m_cursor_shown;
    if (any && (m_offset > 0 || scrolled != 0 || pushed != 0 || before != m_offset))
    {
        Invalidate();
    }
    else
    {
        for (uint32_t row = 0; row < rows; ++row)
        {
            if (damage.Has(row))
            {
                InvalidateRow(row);
            }
        }
    }
    if (moved)
    {
        if (m_offset == 0)
        {
            InvalidateRow(m_cursor_row);
            InvalidateRow(screen.CursorRow());
        }
        m_cursor_row = screen.CursorRow();
        m_cursor_column = screen.CursorColumn();
        m_cursor_shown = screen.CursorShown();
    }
}

bool GridView::PositionAt(UI::Point point, Vt::Position* position) const
{
    const int32_t x = point.x - Px(Padding);
    const int32_t y = point.y - Px(Padding);
    const auto rows = static_cast<int32_t>(m_emulator.Rows());
    const auto columns = static_cast<int32_t>(m_emulator.Columns());
    const bool inside =
        x >= 0 && y >= 0 && x < columns * CellWidth(Scale()) && y < rows * CellHeight(Scale());
    const int32_t row = std::clamp(y / CellHeight(Scale()), 0, rows - 1);
    const int32_t column = std::clamp(x / CellWidth(Scale()), 0, columns - 1);
    const Vt::Transcript transcript(m_emulator.History(), m_emulator.Screen(), m_emulator.Rows(),
                                    m_emulator.Columns());
    position->line = transcript.ScreenLine() - m_offset + static_cast<uint64_t>(row);
    position->column = static_cast<uint32_t>(column);
    return inside;
}

uint64_t GridView::PaintedCells() const
{
    return m_painted;
}

void GridView::ResetPaintedCells()
{
    m_painted = 0;
}

UI::Size GridView::Measure(int32_t)
{
    return SizeFor(m_emulator.Rows(), m_emulator.Columns(), Scale());
}

bool GridView::Focusable() const
{
    return true;
}

bool GridView::ShowsFocusRing() const
{
    return false;
}

bool GridView::StateAffectsPaint() const
{
    return true;
}

void GridView::Paint(Graphics::Canvas& canvas, const UI::PaintContext& context)
{
    const Palette palette = PaletteFor(context.theme);
    const UI::Rectangle bounds = Bounds();
    canvas.FillRectangle({0, 0, bounds.width, bounds.height}, palette.background);
    const Vt::Transcript transcript(m_emulator.History(), m_emulator.Screen(), m_emulator.Rows(),
                                    m_emulator.Columns());
    const uint64_t top_line = transcript.ScreenLine() - m_offset;
    const UI::Rectangle clip = canvas.Clip();
    const int32_t height = CellHeight(Scale());
    const auto clip_top = static_cast<int64_t>(clip.y) - canvas.OriginY();
    const int64_t clip_bottom = clip_top + clip.height;
    for (uint32_t row = 0; row < m_emulator.Rows(); ++row)
    {
        const int64_t top = Px(Padding) + int64_t{row} * height;
        if (top + height > clip_top && top < clip_bottom)
        {
            PaintRow(canvas, transcript, top_line, row, palette);
        }
    }
    PaintScrollbar(canvas, context.theme);
}

void GridView::PaintRow(Graphics::Canvas& canvas, const Vt::Transcript& transcript,
                        uint64_t top_line, uint32_t row, const Palette& palette)
{
    const uint64_t line = top_line + row;
    uint32_t length = 0;
    const Vt::Cell* cells = transcript.Cells(line, &length);
    const uint32_t columns = m_emulator.Columns();
    const int32_t cell_width = CellWidth(Scale());
    const int32_t y = Px(Padding) + static_cast<int32_t>(row) * CellHeight(Scale());
    const Vt::Screen& screen = m_emulator.Screen();
    const bool cursor_row = m_offset == 0 && screen.CursorShown() && screen.CursorRow() == row;
    const uint32_t cursor_column = screen.CursorColumn();

    uint32_t start = 0;
    Colours current{};
    std::string text;
    bool inked = false;
    const auto flush = [&](uint32_t end)
    {
        if (end == start)
        {
            return;
        }
        const int32_t x = Px(Padding) + static_cast<int32_t>(start) * cell_width;
        if (current.background != palette.background)
        {
            canvas.FillRectangle(
                {x, y, static_cast<int32_t>(end - start) * cell_width, CellHeight(Scale())},
                current.background);
        }
        if (inked)
        {
            canvas.DrawText(UI::FontOf(UI::TypeRole::Mono, Scale()), x, y, text.c_str(),
                            current.foreground);
        }
        text.clear();
        inked = false;
    };
    for (uint32_t column = 0; column < columns; ++column)
    {
        const Vt::Cell cell = column < length ? cells[column] : Vt::BlankCell;
        Graphics::Color foreground =
            palette.Foreground((cell >> Vt::ForegroundShift) & Vt::ColourMask);
        Graphics::Color background =
            palette.Background((cell >> Vt::BackgroundShift) & Vt::ColourMask);
        if ((cell & Vt::ReverseBit) != 0)
        {
            std::swap(foreground, background);
        }
        if (m_selection != nullptr && m_selection->Contains(line, column))
        {
            background = palette.selection;
        }
        if (cursor_row && column == cursor_column && Focused())
        {
            background = palette.cursor;
            foreground = palette.background;
        }
        const Colours colours{foreground, background};
        if (column == 0)
        {
            current = colours;
        }
        else if (!(colours == current))
        {
            flush(column);
            start = column;
            current = colours;
        }
        char bytes[4];
        Vt::Cell code = cell & Vt::CodePointMask;
        if (code == 0)
        {
            code = ' ';
        }
        inked = inked || code != ' ';
        text.append(bytes, Text::EncodeUtf8(code, bytes));
    }
    flush(columns);
    m_painted += columns;
    if (cursor_row && !Focused() && cursor_column < columns)
    {
        const int32_t x = Px(Padding) + static_cast<int32_t>(cursor_column) * cell_width;
        const int32_t height = CellHeight(Scale());
        for (int32_t inset = 0; inset < Px(1); ++inset)
        {
            canvas.DrawHorizontalLine(x, y + inset, cell_width, palette.cursor);
            canvas.DrawHorizontalLine(x, y + height - 1 - inset, cell_width, palette.cursor);
            canvas.DrawVerticalLine(x + inset, y, height, palette.cursor);
            canvas.DrawVerticalLine(x + cell_width - 1 - inset, y, height, palette.cursor);
        }
    }
}

void GridView::PaintScrollbar(Graphics::Canvas& canvas, const UI::Theme& theme)
{
    const Vt::Scrollback& history = m_emulator.History();
    if (history.Rows() == 0)
    {
        return;
    }
    const UI::Rectangle bounds = Bounds();
    const int32_t track = bounds.height - 2 * Px(Padding);
    const int64_t rows = m_emulator.Rows();
    const int64_t total = history.Rows() + rows;
    const int32_t thumb =
        std::clamp<int32_t>(static_cast<int32_t>(track * rows / total), Px(MinimumThumb), track);
    const int64_t travel = track - thumb;
    const int64_t position = travel * (history.Rows() - m_offset) / history.Rows();
    const UI::Rectangle area{bounds.width - Px(ScrollbarWidth) + Px(3),
                             Px(Padding) + static_cast<int32_t>(position),
                             Px(ScrollbarWidth) - 2 * Px(3), thumb};
    canvas.FillRoundedRectangle(area, Px(3), m_offset > 0 ? theme.muted : theme.line);
}

} // namespace FeatherOS::Apps::Terminal
