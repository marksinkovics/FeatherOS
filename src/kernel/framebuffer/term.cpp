#include "term.h"
#include "kernel/framebuffer/framebuffer.h"

namespace FeatherOS
{

namespace
{

// Parsed once from the compiled-in font and then only read, so drawing never allocates.
Text::FontView console_font;
Text::FontStatus console_font_status = Text::FontStatus::Missing;

bool IsControl(char32_t code_point)
{
    return code_point < 0x20 || code_point == 0x7F;
}

bool IsC1Control(char32_t code_point)
{
    return code_point >= 0x80 && code_point <= 0x9F;
}

// Fills out with the code points of text, at most capacity of them, and returns how many.
uint32_t DecodeStatus(const char* text, char32_t* out, uint32_t capacity)
{
    uint32_t count = 0;
    Text::Utf8Decoder decoder;
    const auto keep = [&](char32_t code_point)
    {
        if (!IsC1Control(code_point) && count < capacity)
        {
            out[count++] = code_point;
        }
    };
    char32_t decoded[2];
    for (uint32_t index = 0; text != nullptr && text[index] != '\0'; ++index)
    {
        const size_t found = decoder.Push(static_cast<uint8_t>(text[index]), decoded);
        for (size_t item = 0; item < found; ++item)
        {
            keep(decoded[item]);
        }
    }
    const size_t found = decoder.Finish(decoded);
    for (size_t item = 0; item < found; ++item)
    {
        keep(decoded[item]);
    }
    return count;
}

} // namespace

Text::FontStatus Term::FontStatus()
{
    return console_font_status;
}

void Term::Init(Framebuffer* framebuffer)
{
    if (!console_font.Valid())
    {
        console_font_status =
            Text::FontView::Parse(ConsoleFontData, ConsoleFontSize, &console_font);
    }
    m_framebuffer = framebuffer;
    FitGrid();
    RebuildPalettes();

    for (Vt::Cell& cell : m_status)
    {
        cell = Vt::BlankCell;
    }
    m_vt = Vt::Screen(&m_main_cells[0][0], &m_alternate_cells[0][0], TermConfig::Column,
                      Vt::Features::Console, nullptr);
    m_vt.Resize(ContentRows(), m_columns);
}

void Term::FitGrid()
{
    m_rows = m_framebuffer == nullptr ? 0 : m_framebuffer->GetHeight() / TermConfig::CellHeight;
    m_columns = m_framebuffer == nullptr ? 0 : m_framebuffer->GetWidth() / TermConfig::CellWidth;
    m_redraw_all = true;
    m_cursor_visible = false;
    m_cursor_drawn = false;
    if (m_rows > TermConfig::Row)
    {
        m_rows = TermConfig::Row;
    }
    if (m_columns > TermConfig::Column)
    {
        m_columns = TermConfig::Column;
    }
    m_row_offset = m_rows > 2 * TermConfig::Padding ? TermConfig::Padding : 0;
    m_column_offset = m_columns > 2 * TermConfig::Padding ? TermConfig::Padding : 0;
    m_rows -= 2 * m_row_offset;
    m_columns -= 2 * m_column_offset;
}

void Term::Resize()
{
    const bool cursor_visible = m_cursor_visible;
    FitGrid();
    RebuildPalettes();
    m_cursor_visible = cursor_visible;
    for (Vt::Cell& cell : m_status)
    {
        cell = Vt::BlankCell;
    }
    m_vt.Resize(ContentRows(), m_columns);
    if (m_shown && !m_graphics)
    {
        Refresh();
    }
}

void Term::RebuildPalettes()
{
    if (m_framebuffer == nullptr)
    {
        return;
    }
    for (uint32_t coverage = 0; coverage < 16; ++coverage)
    {
        m_palette[coverage] =
            m_framebuffer->packColor(Text::Blend(m_bg_color, m_fg_color, coverage));
        m_reversed_palette[coverage] =
            m_framebuffer->packColor(Text::Blend(m_fg_color, m_bg_color, coverage));
    }
}

void Term::Print(const char* str)
{
    Write(str);
    Refresh();
    m_output_count.fetch_add(1, std::memory_order_release);
}

void Term::PrintLn(const char* str)
{
    Write(str);
    Write("\n");
    Refresh();
    m_output_count.fetch_add(1, std::memory_order_release);
}

void Term::Write(const char* str)
{
    if (str == nullptr)
    {
        return;
    }
    size_t length = 0;
    while (str[length] != '\0')
    {
        ++length;
    }
    m_vt.Feed(str, length);
}

void Term::EraseCharacter()
{
    if (m_vt.EraseCharacter())
    {
        Refresh();
    }
}

void Term::SetCursorVisible(bool visible)
{
    m_cursor_visible = visible;
    Refresh();
}

void Term::ResetModes()
{
    m_vt.ResetModes();
    Refresh();
}

void Term::EndSequence()
{
    m_vt.EndSequence();
}

void Term::SetStatus(const char* left, const char* right)
{
    if (m_rows == 0 || m_columns == 0)
    {
        return;
    }
    char32_t left_text[TermConfig::Column];
    char32_t right_text[TermConfig::Column];
    const uint32_t left_length = DecodeStatus(left, left_text, TermConfig::Column);
    const uint32_t right_length = DecodeStatus(right, right_text, TermConfig::Column);
    for (uint32_t column = 0; column < m_columns; ++column)
    {
        m_status[column] = Vt::BlankCell;
    }
    // One blank cell separates the text from each edge of the bar.
    const uint32_t right_end = m_columns > 1 ? m_columns - 1 : m_columns;
    const uint32_t right_start = right_length < right_end ? right_end - right_length : 0;
    for (uint32_t index = 0; right_start + index < right_end; ++index)
    {
        m_status[right_start + index] = right_text[index];
    }
    const uint32_t left_end = right_length == 0 ? right_end : right_start;
    for (uint32_t index = 0; index < left_length && 2 + index < left_end; ++index)
    {
        m_status[1 + index] = left_text[index];
    }
    Refresh();
}

const Vt::Cell* Term::RowCells(uint32_t row) const
{
    return row == StatusRow ? m_status : m_vt.RowCells(row - FirstContentRow);
}

char32_t Term::CharacterAt(uint32_t row, uint32_t column) const
{
    return row < m_rows && column < m_columns ? (RowCells(row)[column] & Vt::CodePointMask) : 0;
}

bool Term::ReversedAt(uint32_t row, uint32_t column) const
{
    return row < m_rows && column < m_columns && (RowCells(row)[column] & Vt::ReverseBit) != 0;
}

uint32_t Term::CursorRow() const
{
    return FirstContentRow + m_vt.CursorRow();
}

uint32_t Term::CursorColumn() const
{
    return m_vt.CursorColumn();
}

uint64_t Term::OutputCount() const
{
    return m_output_count.load(std::memory_order_acquire);
}

uint32_t Term::ContentRows() const
{
    return m_rows > FirstContentRow ? m_rows - FirstContentRow : 0;
}

uint32_t Term::Columns() const
{
    return m_columns;
}

bool Term::CursorAt(uint32_t row, uint32_t column) const
{
    return m_cursor_visible && m_vt.CursorShown() && row == CursorRow() && column == CursorColumn();
}

void Term::MarkDirty(uint32_t row, uint32_t* dirty_top, uint32_t* dirty_bottom) const
{
    const uint32_t top = (row + m_row_offset) * TermConfig::CellHeight;
    if (top < *dirty_top)
    {
        *dirty_top = top;
    }
    if (top + TermConfig::CellHeight > *dirty_bottom)
    {
        *dirty_bottom = top + TermConfig::CellHeight;
    }
}

void Term::Refresh()
{
    if (m_framebuffer == nullptr || !m_shown || m_graphics)
    {
        return;
    }

    // The screen's damaged rows go unused: comparing cells with m_screen finds the same ones, and
    // those of the status bar.
    Vt::DamageSet damaged;
    int32_t scrolled = 0;
    m_vt.TakeDamage(&damaged, &scrolled);

    if (m_redraw_all)
    {
        m_framebuffer->clear(m_bg_color);
        for (uint32_t row = 0; row < TermConfig::Row; ++row)
        {
            // Bar cells are drawn in inverted colors, so even its spaces must be painted.
            const uint32_t rendered = row == StatusRow ? 0 : Vt::BlankCell;
            for (uint32_t column = 0; column < TermConfig::Column; ++column)
            {
                m_screen[row][column] = rendered;
            }
        }
        scrolled = 0;
        m_cursor_drawn = false;
    }

    // Pixel rows [dirty_top, dirty_bottom) must be copied to the visible framebuffer.
    uint32_t dirty_top = UINT32_MAX;
    uint32_t dirty_bottom = 0;
    if (scrolled > 0)
    {
        ApplyPendingScroll(static_cast<uint32_t>(scrolled));
        MarkDirty(FirstContentRow, &dirty_top, &dirty_bottom);
        MarkDirty(m_rows - 1, &dirty_top, &dirty_bottom);
    }

    for (uint32_t row = 0; row < m_rows; ++row)
    {
        const Vt::Cell* cells = RowCells(row);
        for (uint32_t column = 0; column < m_columns; ++column)
        {
            if (cells[column] == m_screen[row][column])
            {
                continue;
            }
            DrawCell(row, column);
            m_screen[row][column] = cells[column];
            MarkDirty(row, &dirty_top, &dirty_bottom);
        }
    }

    const uint32_t cursor_row = CursorRow();
    const uint32_t cursor_column = CursorColumn();
    const bool cursor_moved =
        m_cursor_drawn != m_cursor_visible ||
        (m_cursor_drawn && (m_cursor_row != cursor_row || m_cursor_column != cursor_column));
    if (cursor_moved && m_rows > FirstContentRow && m_columns > 0)
    {
        if (m_cursor_drawn)
        {
            DrawCell(m_cursor_row, m_cursor_column);
            MarkDirty(m_cursor_row, &dirty_top, &dirty_bottom);
        }
        m_cursor_drawn = m_cursor_visible;
        m_cursor_row = cursor_row;
        m_cursor_column = cursor_column;
        if (m_cursor_drawn)
        {
            DrawCell(m_cursor_row, m_cursor_column);
            MarkDirty(m_cursor_row, &dirty_top, &dirty_bottom);
        }
    }

    if (m_redraw_all)
    {
        m_framebuffer->draw();
        m_redraw_all = false;
    }
    else if (dirty_top < dirty_bottom)
    {
        m_framebuffer->draw(dirty_top, dirty_bottom - dirty_top);
    }
}

void Term::Redraw()
{
    m_redraw_all = true;
    Refresh();
}

void Term::SetShown(bool shown)
{
    m_shown = shown;
    if (!shown)
    {
        return;
    }
    if (m_graphics)
    {
        Blank();
        return;
    }
    Redraw();
}

void Term::SetGraphics(bool graphics, bool keep_screen)
{
    if (m_graphics == graphics)
    {
        return;
    }
    m_graphics = graphics;
    if (graphics)
    {
        if (m_shown && !keep_screen)
        {
            Blank();
        }
        return;
    }
    m_redraw_all = true;
    if (m_shown)
    {
        Redraw();
    }
}

bool Term::Graphics() const
{
    return m_graphics;
}

void Term::DrawPlainRow(uint32_t x, uint32_t y, const char* text, uint32_t length, uint32_t width,
                        uint32_t foreground, uint32_t background)
{
    if (m_framebuffer == nullptr || width == 0)
    {
        return;
    }
    uint32_t palette[16];
    for (uint32_t coverage = 0; coverage < 16; ++coverage)
    {
        palette[coverage] = m_framebuffer->packColor(Text::Blend(background, foreground, coverage));
    }
    m_framebuffer->drawRectangle(x, y, width * TermConfig::CellWidth, TermConfig::CellHeight,
                                 background);
    for (uint32_t column = 0; column < width && column < length && console_font.Valid(); ++column)
    {
        const auto byte = static_cast<uint8_t>(text[column]);
        const char32_t code_point = byte >= 0x20 && byte <= 0x7E ? byte : U'?';
        if (code_point != U' ')
        {
            m_framebuffer->drawGlyph(console_font, console_font.Find(code_point),
                                     x + column * TermConfig::CellWidth, y, palette);
        }
    }
    m_framebuffer->draw(x, y, width * TermConfig::CellWidth, TermConfig::CellHeight);
}

void Term::DrawRule(uint32_t row, uint32_t color)
{
    if (m_framebuffer == nullptr || !m_shown || m_graphics || row >= ContentRows())
    {
        return;
    }
    constexpr uint32_t Thickness = 3;
    const uint32_t x = m_column_offset * TermConfig::CellWidth;
    const uint32_t y = (m_row_offset + FirstContentRow + row) * TermConfig::CellHeight +
                       (TermConfig::CellHeight - Thickness) / 2;
    const uint32_t width = m_columns * TermConfig::CellWidth;
    m_framebuffer->drawRectangle(x, y, width, Thickness, color);
    m_framebuffer->draw(x, y, width, Thickness);
}

void Term::Blank()
{
    if (m_framebuffer == nullptr)
    {
        return;
    }
    m_framebuffer->clear(FeatherOS::Color::Black);
    m_framebuffer->draw();
}

bool Term::Shown() const
{
    return m_shown;
}

void Term::ApplyPendingScroll(uint32_t scroll_rows)
{
    // Shift the rendered pixels and their cell record together so only the new rows differ.
    const uint32_t content_rows = m_rows - FirstContentRow;
    m_framebuffer->scrollUp((m_row_offset + FirstContentRow) * TermConfig::CellHeight,
                            content_rows * TermConfig::CellHeight,
                            scroll_rows * TermConfig::CellHeight, m_bg_color);
    for (uint32_t row = FirstContentRow; row < m_rows; ++row)
    {
        const uint32_t source_row = row + scroll_rows;
        for (uint32_t column = 0; column < m_columns; ++column)
        {
            m_screen[row][column] =
                source_row < m_rows ? m_screen[source_row][column] : Vt::BlankCell;
        }
    }
    // The rendered cursor moved up with the pixels, or scrolled off.
    if (m_cursor_drawn && m_cursor_row >= FirstContentRow + scroll_rows)
    {
        m_cursor_row -= scroll_rows;
    }
    else
    {
        m_cursor_drawn = false;
    }
}

void Term::DrawCell(uint32_t row, uint32_t column)
{
    const uint32_t x = (column + m_column_offset) * TermConfig::CellWidth;
    const uint32_t y = (row + m_row_offset) * TermConfig::CellHeight;
    const Vt::Cell cell = RowCells(row)[column];
    const char32_t code_point = cell & Vt::CodePointMask;
    // The cursor shows as the opposite of the cell's own colors.
    const bool reversed = row == StatusRow || (cell & Vt::ReverseBit) != 0;
    const bool inverted = CursorAt(row, column) ? !reversed : reversed;
    const uint32_t background = inverted ? m_fg_color : m_bg_color;
    const uint32_t foreground = inverted ? m_bg_color : m_fg_color;
    m_framebuffer->drawRectangle(x, y, TermConfig::CellWidth, TermConfig::CellHeight, background);
    if (row == StatusRow && (code_point == StatusGreenDot || code_point == StatusRedDot))
    {
        DrawDot(x, y, code_point == StatusGreenDot ? DotGreen : DotRed);
        return;
    }
    if (IsControl(code_point) || code_point == ' ')
    {
        return;
    }
    if (!console_font.Valid())
    {
        DrawMissingBox(x, y, foreground);
        return;
    }
    m_framebuffer->drawGlyph(console_font, console_font.Find(code_point), x, y,
                             inverted ? m_reversed_palette : m_palette);
}

void Term::DrawMissingBox(uint32_t x, uint32_t y, uint32_t color)
{
    constexpr uint32_t width = TermConfig::CellWidth - 2;
    constexpr uint32_t height = TermConfig::CellHeight - 4;
    m_framebuffer->drawRectangle(x + 1, y + 2, width, 1, color);
    m_framebuffer->drawRectangle(x + 1, y + 1 + height, width, 1, color);
    m_framebuffer->drawRectangle(x + 1, y + 2, 1, height, color);
    m_framebuffer->drawRectangle(x + width, y + 2, 1, height, color);
}

void Term::DrawDot(uint32_t x, uint32_t y, uint32_t color)
{
    const int32_t radius = TermConfig::CellWidth / 2 - 1;
    const int32_t center_x = TermConfig::CellWidth / 2;
    const int32_t center_y = TermConfig::CellHeight / 2;
    for (int32_t dy = -radius; dy <= radius; ++dy)
    {
        for (int32_t dx = -radius; dx <= radius; ++dx)
        {
            // The extra radius rounds off the corners less, so the dot looks round at this size.
            if (dx * dx + dy * dy <= radius * radius + radius)
            {
                m_framebuffer->drawPixel(x + static_cast<uint32_t>(center_x + dx),
                                         y + static_cast<uint32_t>(center_y + dy), color);
            }
        }
    }
}

}; // namespace FeatherOS
