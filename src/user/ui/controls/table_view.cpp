#include "table_view.h"

#include "../art.h"
#include "../fade.h"
#include "../fonts.h"

#include <algorithm>
#include <numeric>
#include <utility>

namespace FeatherOS::UI
{

namespace
{

constexpr uint16_t KeyHome = 102;
constexpr uint16_t KeyUp = 103;
constexpr uint16_t KeyPageUp = 104;
constexpr uint16_t KeyLeft = 105;
constexpr uint16_t KeyRight = 106;
constexpr uint16_t KeyEnd = 107;
constexpr uint16_t KeyDown = 108;
constexpr uint16_t KeyPageDown = 109;
constexpr uint16_t KeyKeypadEnter = 96;
constexpr uint16_t KeyA = 30;
constexpr uint32_t BandAlpha = 0x33;

constexpr const char* ArrowUp = "\xE2\x86\x91";
constexpr const char* ArrowDown = "\xE2\x86\x93";
constexpr int64_t NoNumber = INT64_MIN;
constexpr int64_t WholeLimit = 9'000'000'000'000;

const std::string& Empty()
{
    static const std::string empty;
    return empty;
}

bool IsDigit(char c)
{
    return c >= '0' && c <= '9';
}

// The number a cell starts with, in millionths: an optional sign, digits and up to six decimals;
// whatever follows is a unit and ignored.
int64_t ParseNumber(const std::string& text)
{
    size_t at = 0;
    while (at < text.size() && text[at] == ' ')
    {
        ++at;
    }
    bool negative = false;
    if (at < text.size() && (text[at] == '-' || text[at] == '+'))
    {
        negative = text[at] == '-';
        ++at;
    }
    const bool point_first = at + 1 < text.size() && text[at] == '.' && IsDigit(text[at + 1]);
    if (at >= text.size() || (!IsDigit(text[at]) && !point_first))
    {
        return NoNumber;
    }
    int64_t whole = 0;
    while (at < text.size() && IsDigit(text[at]))
    {
        whole = std::min(whole * 10 + (text[at] - '0'), WholeLimit);
        ++at;
    }
    int64_t fraction = 0;
    int32_t digits = 0;
    if (at < text.size() && text[at] == '.')
    {
        ++at;
        while (at < text.size() && IsDigit(text[at]))
        {
            if (digits < 6)
            {
                fraction = fraction * 10 + (text[at] - '0');
                ++digits;
            }
            ++at;
        }
    }
    for (; digits < 6; ++digits)
    {
        fraction *= 10;
    }
    const int64_t value = whole * 1'000'000 + fraction;
    return negative ? -value : value;
}

char Lower(char c)
{
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 0x20) : c;
}

int CompareText(const std::string& first, const std::string& second)
{
    const size_t common = std::min(first.size(), second.size());
    for (size_t index = 0; index < common; ++index)
    {
        const unsigned char a = static_cast<unsigned char>(Lower(first[index]));
        const unsigned char b = static_cast<unsigned char>(Lower(second[index]));
        if (a != b)
        {
            return a < b ? -1 : 1;
        }
    }
    return first.size() == second.size() ? 0 : (first.size() < second.size() ? -1 : 1);
}

} // namespace

// A cell's text on one line in `area`'s height, left or right aligned, or cut with an ellipsis
// across the whole width when it does not fit.
void TableView::DrawCellText(Graphics::Canvas& canvas, const Text::Style& style,
                             const Rectangle& area, const std::string& text, bool right,
                             Graphics::Color color)
{
    if (text.empty() || area.width <= 0)
    {
        return;
    }
    const int32_t line = FontSetOf(style).LineHeight();
    const int32_t top = area.y + (area.height - line) / 2;
    const Text::Layout& whole = m_cache.Lay(text, style);
    const int32_t width = whole.Extent().width;
    if (width > area.width)
    {
        canvas.DrawLayout(m_cache.Line(text, style, area.width), {area.x, top, area.width, line},
                          color);
        return;
    }
    whole.Draw(canvas, {right ? area.x + area.width - width : area.x, top}, color);
}

class TableView::Body : public Widget
{
public:
    explicit Body(TableView& owner) : m_owner(owner) {}

    Size Measure(int32_t available_width) override
    {
        return {std::max(0, available_width), Saturate(static_cast<int64_t>(m_owner.m_rows.size()) *
                                                       RowHeight(TextScale(), Scale()))};
    }

    bool StateAffectsPaint() const override
    {
        return false;
    }

    bool SemanticTransparent() const override
    {
        return true;
    }

    void Paint(Graphics::Canvas& canvas, const PaintContext& context) override
    {
        if (!Faded(*this))
        {
            m_owner.PaintRows(canvas, context.theme, Bounds().width);
            return;
        }
        const Rectangle bounds = Bounds();
        PaintFaded(canvas, {0, 0, bounds.width, bounds.height}, DisabledOpacity,
                   [&](Graphics::Canvas& scratch)
                   { m_owner.PaintRows(scratch, context.theme, bounds.width); });
    }

    bool OnPointer(const PointerEvent& event) override
    {
        return m_owner.BodyPointer(event);
    }

private:
    TableView& m_owner;
};

// The rows' scroller is part of the table: a reader sees the table's rows and no widget between.
class TableView::RowScroller : public ScrollView
{
public:
    bool SemanticTransparent() const override
    {
        return true;
    }
};

TableView::TableView()
    : m_keys((1U << 24) - 1), m_header_column(None), m_selected(None), m_hover(None),
      m_sort_column(None), m_ascending(true), m_visible_rows(DefaultVisibleRows),
      m_order_valid(false), m_widths_known(false), m_painted(0), m_scroll(nullptr), m_body(nullptr)
{
    SetRole(Role::Table);
    auto scroll = std::make_unique<RowScroller>();
    scroll->SetScrollAxes(false, true);
    m_scroll = scroll.get();
    auto body = std::make_unique<Body>(*this);
    m_body = body.get();
    scroll->SetContent(std::move(body));
    Add(std::move(scroll));
}

size_t TableView::AddColumn(std::string_view title, ColumnKind kind)
{
    m_columns.push_back({std::string(title), kind});
    MarkDirty();
    Invalidate();
    m_body->Invalidate();
    InvalidateLayout();
    Notify(SemanticEvent::Children);
    return m_columns.size() - 1;
}

size_t TableView::ColumnCount() const
{
    return m_columns.size();
}

const std::string& TableView::ColumnTitle(size_t column) const
{
    return column < m_columns.size() ? m_columns[column].title : Empty();
}

size_t TableView::AddRow(std::vector<std::string> cells)
{
    if (m_rows.size() >= MaximumRows)
    {
        return None;
    }
    m_rows.push_back({std::move(cells), std::nullopt, false});
    m_marks.push_back(false);
    m_keys.Add();
    MarkDirty();
    if (m_rows.size() == 1)
    {
        FocusableChanged();
    }
    Invalidate({0, 0, Bounds().width, HeaderHeight(TextScale(), Scale())});
    m_body->Invalidate();
    m_body->InvalidateLayout();
    Notify(SemanticEvent::Children);
    return m_rows.size() - 1;
}

void TableView::RemoveRow(size_t row)
{
    if (row >= m_rows.size())
    {
        return;
    }
    EnsureOrder();
    const size_t position = m_selected != None ? m_position[m_selected] : None;
    m_rows.erase(m_rows.begin() + static_cast<std::ptrdiff_t>(row));
    if (m_marks[row])
    {
        --m_mark_count;
    }
    m_marks.erase(m_marks.begin() + static_cast<std::ptrdiff_t>(row));
    m_pending = None;
    m_collapsed_row = None;
    if (m_anchor == row)
    {
        m_anchor = None;
    }
    else if (m_anchor != None && m_anchor > row)
    {
        --m_anchor;
    }
    m_keys.Remove(row);
    const bool lost = m_selected == row;
    if (m_selected != None && m_selected > row)
    {
        --m_selected;
    }
    MarkDirty();
    if (m_rows.empty())
    {
        m_selected = None;
        FocusableChanged();
    }
    else if (lost)
    {
        EnsureOrder();
        m_selected = m_order[std::min(position, m_rows.size() - 1)];
    }
    if (m_multiple && m_selected != None && !m_marks[m_selected])
    {
        if (m_mark_count > 0)
        {
            m_selected = static_cast<size_t>(std::find(m_marks.begin(), m_marks.end(), true) -
                                             m_marks.begin());
        }
        else
        {
            m_marks[m_selected] = true;
            m_mark_count = 1;
        }
    }
    Invalidate({0, 0, Bounds().width, HeaderHeight(TextScale(), Scale())});
    m_body->Invalidate();
    m_body->InvalidateLayout();
    Notify(SemanticEvent::Children);
}

void TableView::Clear()
{
    if (m_rows.empty())
    {
        return;
    }
    m_rows.clear();
    m_marks.clear();
    m_mark_count = 0;
    m_anchor = None;
    m_pending = None;
    m_collapsed_row = None;
    m_keys.Clear();
    m_selected = None;
    MarkDirty();
    FocusableChanged();
    Invalidate({0, 0, Bounds().width, HeaderHeight(TextScale(), Scale())});
    m_body->Invalidate();
    m_body->InvalidateLayout();
    Notify(SemanticEvent::Children);
}

size_t TableView::RowCount() const
{
    return m_rows.size();
}

const std::string& TableView::Cell(size_t row, size_t column) const
{
    if (row >= m_rows.size() || column >= m_rows[row].cells.size())
    {
        return Empty();
    }
    return m_rows[row].cells[column];
}

void TableView::SetCell(size_t row, size_t column, std::string_view text)
{
    if (row >= m_rows.size() || column >= m_columns.size())
    {
        return;
    }
    std::vector<std::string>& cells = m_rows[row].cells;
    if (cells.size() <= column)
    {
        cells.resize(column + 1);
    }
    if (cells[column] == text)
    {
        return;
    }
    cells[column].assign(text);
    MarkDirty();
    Invalidate({0, 0, Bounds().width, HeaderHeight(TextScale(), Scale())});
    m_body->Invalidate();
    if (column < 255)
    {
        const uint32_t row_sub = m_keys.KeyAt(row) << 8;
        Notify(SemanticEvent::State, row_sub | static_cast<uint32_t>(column + 1));
        Notify(SemanticEvent::State, row_sub);
    }
    if (m_sort_column == column)
    {
        Notify(SemanticEvent::Children);
    }
}

void TableView::SetRowIcon(size_t row, GlyphId glyph, bool muted)
{
    if (row >= m_rows.size())
    {
        return;
    }
    m_rows[row].glyph = glyph;
    m_rows[row].muted = muted;
    MarkDirty();
    m_body->Invalidate();
}

void TableView::SetDropRow(size_t row)
{
    if (row != m_drop_row)
    {
        m_drop_row = row;
        m_body->Invalidate();
    }
}

void TableView::SetOrderKept(bool kept)
{
    m_order_kept = kept;
    MarkDirty();
    m_body->Invalidate();
}

int32_t TableView::IconSide() const
{
    return FontSetOf(TextStyle(TypeRole::Body)).LineHeight();
}

size_t TableView::Selected() const
{
    return m_selected;
}

void TableView::SetSelected(size_t row)
{
    Select(row < m_rows.size() ? row : None);
}

void TableView::SetMultipleSelection(bool on)
{
    m_multiple = on;
    std::vector<bool> marks(m_rows.size(), false);
    if (m_selected != None)
    {
        marks[m_selected] = true;
    }
    ApplyMarks(std::move(marks), m_selected);
}

bool TableView::IsSelected(size_t row) const
{
    return m_multiple ? row < m_marks.size() && m_marks[row] : row == m_selected && row != None;
}

size_t TableView::SelectedCount() const
{
    return m_multiple ? m_mark_count : (m_selected != None ? 1 : 0);
}

std::vector<size_t> TableView::SelectedRows() const
{
    std::vector<size_t> rows;
    for (size_t row = 0; row < m_rows.size(); ++row)
    {
        if (IsSelected(row))
        {
            rows.push_back(row);
        }
    }
    return rows;
}

void TableView::SetSelectedRows(const std::vector<size_t>& rows, size_t lead)
{
    if (!m_multiple)
    {
        SetSelected(lead);
        return;
    }
    std::vector<bool> marks(m_rows.size(), false);
    for (const size_t row : rows)
    {
        if (row < marks.size())
        {
            marks[row] = true;
        }
    }
    m_anchor = lead < marks.size() && marks[lead] ? lead : None;
    ApplyMarks(std::move(marks), lead);
    if (m_selected != None)
    {
        m_body->Reveal(BodyRow(m_position[m_selected], m_body->Bounds().width));
    }
}

Rectangle TableView::Band() const
{
    return m_banding ? m_band : Rectangle{0, 0, 0, 0};
}

std::vector<bool> TableView::Range(size_t from, size_t to) const
{
    EnsureOrder();
    std::vector<bool> marks(m_rows.size(), false);
    if (from >= m_rows.size() || to >= m_rows.size())
    {
        return marks;
    }
    const size_t first = std::min(m_position[from], m_position[to]);
    const size_t last = std::max(m_position[from], m_position[to]);
    for (size_t position = first; position <= last; ++position)
    {
        marks[m_order[position]] = true;
    }
    return marks;
}

bool TableView::ApplyMarks(std::vector<bool> marks, size_t lead)
{
    EnsureOrder();
    size_t count = 0;
    bool changed = false;
    for (size_t row = 0; row < marks.size(); ++row)
    {
        count += marks[row] ? 1 : 0;
        if (marks[row] != m_marks[row])
        {
            InvalidatePosition(m_position[row]);
            changed = true;
        }
    }
    if (count == 0)
    {
        lead = None;
    }
    else if (lead >= marks.size() || !marks[lead])
    {
        lead = static_cast<size_t>(std::find(marks.begin(), marks.end(), true) - marks.begin());
    }
    m_marks = std::move(marks);
    m_mark_count = count;
    if (lead != m_selected)
    {
        m_selected = lead;
        changed = true;
    }
    if (changed)
    {
        if (m_selected != None)
        {
            m_body->Reveal(BodyRow(m_position[m_selected], m_body->Bounds().width));
        }
        Notify(SemanticEvent::Selection);
    }
    return changed;
}

void TableView::ChooseMarks(std::vector<bool> marks, size_t lead)
{
    if (ApplyMarks(std::move(marks), lead) && m_on_changed)
    {
        const std::function<void(size_t)> callback = m_on_changed;
        callback(m_selected);
    }
}

void TableView::SetOnChanged(std::function<void(size_t)> callback)
{
    m_on_changed = std::move(callback);
}

void TableView::SetOnActivated(std::function<void(size_t)> callback)
{
    m_on_activated = std::move(callback);
}

void TableView::SetOnSorted(std::function<void(size_t, bool)> callback)
{
    m_on_sorted = std::move(callback);
}

size_t TableView::SortColumn() const
{
    return m_sort_column;
}

bool TableView::SortAscending() const
{
    return m_ascending;
}

void TableView::SortBy(size_t column, bool ascending)
{
    const size_t before = m_sort_column;
    const bool was_ascending = m_ascending;
    m_sort_column = column < m_columns.size() ? column : None;
    m_ascending = ascending;
    MarkDirty();
    Invalidate({0, 0, Bounds().width, HeaderHeight(TextScale(), Scale())});
    m_body->Invalidate();
    if (m_selected != None && m_multiple)
    {
        EnsureOrder();
        m_body->Reveal(BodyRow(m_position[m_selected], m_body->Bounds().width));
    }
    else if (m_selected != None)
    {
        Select(m_selected);
    }
    if (before != m_sort_column || was_ascending != m_ascending)
    {
        NotifyHeader(before);
        NotifyHeader(m_sort_column);
        Notify(SemanticEvent::Children);
    }
}

void TableView::NotifyHeader(size_t column)
{
    if (column < 255 && column < m_columns.size())
    {
        Notify(SemanticEvent::State, static_cast<uint32_t>(column + 1));
    }
}

uint32_t TableView::KeyAt(size_t index) const
{
    return m_keys.KeyAt(index);
}

size_t TableView::IndexOf(uint32_t key) const
{
    const size_t index = m_keys.IndexOf(key);
    return index == SIZE_MAX ? None : index;
}

size_t TableView::PositionOf(size_t row) const
{
    EnsureOrder();
    return row < m_position.size() ? m_position[row] : None;
}

size_t TableView::RowAtPosition(size_t position) const
{
    EnsureOrder();
    return position < m_order.size() ? m_order[position] : None;
}

void TableView::SetVisibleRows(int32_t rows)
{
    rows = std::max(1, rows);
    if (m_visible_rows != rows)
    {
        m_visible_rows = rows;
        InvalidateLayout();
    }
}

int32_t TableView::RowHeight(int32_t text_scale, int32_t scale)
{
    return std::max(FontSetOf(StyleOf(TypeRole::Body, text_scale)).LineHeight(),
                    FontSetOf(StyleOf(TypeRole::Mono, text_scale)).LineHeight()) +
           2 * ScalePx(CellPaddingY, scale);
}

int32_t TableView::HeaderHeight(int32_t text_scale, int32_t scale)
{
    return FontSetOf(StyleOf(TypeRole::Body, text_scale)).LineHeight() +
           2 * ScalePx(HeaderPaddingY, scale) + ScalePx(1, scale);
}

void TableView::MarkDirty()
{
    m_order_valid = false;
    m_widths_known = false;
    m_hover = None;
}

void TableView::EnsureOrder() const
{
    if (m_order_valid)
    {
        return;
    }
    const size_t count = m_rows.size();
    m_order.resize(count);
    std::iota(m_order.begin(), m_order.end(), size_t{0});
    if (m_sort_column < m_columns.size() && !m_order_kept)
    {
        const size_t column = m_sort_column;
        const bool ascending = m_ascending;
        if (m_columns[column].kind == ColumnKind::Number)
        {
            std::vector<int64_t> keys(count);
            for (size_t row = 0; row < count; ++row)
            {
                keys[row] = ParseNumber(Cell(row, column));
            }
            std::stable_sort(m_order.begin(), m_order.end(), [&](size_t a, size_t b)
                             { return ascending ? keys[a] < keys[b] : keys[a] > keys[b]; });
        }
        else
        {
            std::stable_sort(m_order.begin(), m_order.end(),
                             [&](size_t a, size_t b)
                             {
                                 const int order = CompareText(Cell(a, column), Cell(b, column));
                                 return ascending ? order < 0 : order > 0;
                             });
        }
    }
    m_position.resize(count);
    for (size_t position = 0; position < count; ++position)
    {
        m_position[m_order[position]] = position;
    }
    m_order_valid = true;
}

void TableView::EnsureWidths() const
{
    if (m_widths_known)
    {
        return;
    }
    const Text::Style body = TextStyle(TypeRole::Body);
    const Text::Style mono = TextStyle(TypeRole::Mono);
    const int64_t arrow = int64_t{m_cache.Width(" ", body)} +
                          std::max(m_cache.Width(ArrowUp, body), m_cache.Width(ArrowDown, body));
    m_natural.assign(m_columns.size(), 0);
    for (size_t column = 0; column < m_columns.size(); ++column)
    {
        int64_t widest = int64_t{m_cache.Width(m_columns[column].title, body)} + arrow;
        const Text::Style& style = m_columns[column].kind == ColumnKind::Number ? mono : body;
        for (const Row& row : m_rows)
        {
            if (column < row.cells.size())
            {
                const int64_t icon = column == 0 && row.glyph ? IconSide() + Px(CellPaddingX) : 0;
                widest = std::max<int64_t>(widest, m_cache.Width(row.cells[column], style) + icon);
            }
        }
        m_natural[column] = widest + int64_t{2} * Px(CellPaddingX);
    }
    m_widths_known = true;
}

std::vector<int32_t> TableView::WidthsFor(int32_t total) const
{
    EnsureWidths();
    std::vector<int32_t> widths(m_columns.size(), 0);
    int64_t natural = 0;
    for (const int64_t width : m_natural)
    {
        natural += width;
    }
    if (widths.empty() || natural <= 0 || total <= 0)
    {
        return widths;
    }
    int64_t given = 0;
    for (size_t column = 0; column < widths.size(); ++column)
    {
        widths[column] = static_cast<int32_t>(int64_t{total} * m_natural[column] / natural);
        given += widths[column];
    }
    for (size_t column = 0; given < total; column = (column + 1) % widths.size(), ++given)
    {
        ++widths[column];
    }
    return widths;
}

std::vector<int32_t> TableView::ColumnWidths() const
{
    return WidthsFor(ViewportWidth());
}

int32_t TableView::ViewportWidth() const
{
    return m_scroll->ViewportSize().width;
}

Rectangle TableView::HeaderRectangle(size_t column) const
{
    const std::vector<int32_t> widths = ColumnWidths();
    if (column >= widths.size())
    {
        return {0, 0, 0, 0};
    }
    int64_t x = 0;
    for (size_t index = 0; index < column; ++index)
    {
        x += widths[index];
    }
    return {Saturate(x), 0, widths[column], HeaderHeight(TextScale(), Scale())};
}

Rectangle TableView::BodyRow(size_t position, int32_t width) const
{
    return {0, Saturate(static_cast<int64_t>(position) * RowHeight(TextScale(), Scale())), width,
            RowHeight(TextScale(), Scale())};
}

Rectangle TableView::RowRectangle(size_t position) const
{
    const Rectangle row = BodyRow(position, ViewportWidth());
    return {row.x,
            Saturate(int64_t{row.y} + HeaderHeight(TextScale(), Scale()) - m_scroll->OffsetY()),
            row.width, row.height};
}

size_t TableView::PositionAtY(int32_t y) const
{
    if (y < HeaderHeight(TextScale(), Scale()))
    {
        return None;
    }
    const int64_t document = int64_t{y} - HeaderHeight(TextScale(), Scale()) + m_scroll->OffsetY();
    const size_t position = static_cast<size_t>(document / RowHeight(TextScale(), Scale()));
    return position < m_rows.size() ? position : None;
}

uint64_t TableView::PaintedRows() const
{
    return m_painted;
}

ScrollView& TableView::Scroller()
{
    return *m_scroll;
}

const ScrollView& TableView::Scroller() const
{
    return *m_scroll;
}

bool TableView::Describe(uint32_t sub, SemanticNode* node) const
{
    if (sub == 0)
    {
        if (!Widget::Describe(0, node))
        {
            return false;
        }
        node->set_size = static_cast<uint32_t>(m_rows.size());
        return true;
    }
    const uint32_t key = sub >> 8;
    const uint32_t part = sub & 0xFFU;
    if (key == 0)
    {
        const size_t column = part - 1;
        if (column >= m_columns.size())
        {
            return false;
        }
        DescribeItem(node, sub, {Id(), 0}, Role::ColumnHeader, m_columns[column].title,
                     HeaderRectangle(column), Mask(Action::Sort));
        if (column == m_sort_column)
        {
            node->states |= m_ascending ? Mask(State::SortedUp) : Mask(State::SortedDown);
        }
        node->set_size = static_cast<uint32_t>(m_columns.size());
        node->set_index = static_cast<uint32_t>(column + 1);
        return true;
    }
    const size_t row = IndexOf(key);
    if (row == None)
    {
        return false;
    }
    const size_t position = PositionOf(row);
    const Rectangle line = RowRectangle(position);
    Rectangle area = line;
    if (part == 0)
    {
        DescribeItem(node, sub, {Id(), 0}, Role::Row, Cell(row, 0), line,
                     Mask(Action::Press) | Mask(Action::Select));
        node->states |= IsSelected(row) ? Mask(State::Selected) : 0;
        node->set_size = static_cast<uint32_t>(m_rows.size());
        node->set_index = static_cast<uint32_t>(position + 1);
    }
    else
    {
        const size_t column = part - 1;
        if (column >= m_columns.size())
        {
            return false;
        }
        const Rectangle header = HeaderRectangle(column);
        area = {header.x, line.y, header.width, line.height};
        DescribeItem(node, sub, {Id(), key << 8}, Role::Cell, Cell(row, column), area, 0);
        node->set_size = static_cast<uint32_t>(m_columns.size());
        node->set_index = static_cast<uint32_t>(column + 1);
    }
    // The scrolling part hides what lies above and below it.
    const Rectangle view = m_scroll->Bounds();
    if (area.y + area.height <= view.y || area.y >= view.y + view.height)
    {
        node->states |= Mask(State::Clipped);
    }
    return true;
}

size_t TableView::SemanticChildren(uint32_t sub, size_t first, NodeId* out, size_t capacity,
                                   size_t* total) const
{
    std::vector<NodeId> nodes;
    if (sub == 0)
    {
        const size_t columns = std::min<size_t>(m_columns.size(), 255);
        for (size_t column = 0; column < columns; ++column)
        {
            nodes.push_back({Id(), static_cast<uint32_t>(column + 1)});
        }
        EnsureOrder();
        const int64_t row_height = RowHeight(TextScale(), Scale());
        const int64_t viewport = m_scroll->ViewportSize().height;
        const int64_t count = static_cast<int64_t>(m_rows.size());
        int64_t from = 1;
        int64_t to = 0;
        if (viewport > 0 && count > 0)
        {
            from = std::min<int64_t>(m_scroll->OffsetY() / row_height, count - 1);
            to = std::min<int64_t>((int64_t{m_scroll->OffsetY()} + viewport - 1) / row_height,
                                   count - 1);
        }
        const size_t selected_position = m_selected == None ? None : PositionOf(m_selected);
        if (selected_position != None && static_cast<int64_t>(selected_position) < from)
        {
            nodes.push_back({Id(), m_keys.KeyAt(m_selected) << 8});
        }
        for (int64_t position = from; position <= to; ++position)
        {
            nodes.push_back({Id(), m_keys.KeyAt(m_order[static_cast<size_t>(position)]) << 8});
        }
        if (selected_position != None && static_cast<int64_t>(selected_position) > to)
        {
            nodes.push_back({Id(), m_keys.KeyAt(m_selected) << 8});
        }
    }
    else if ((sub & 0xFFU) == 0 && IndexOf(sub >> 8) != None)
    {
        const size_t columns = std::min<size_t>(m_columns.size(), 255);
        for (size_t column = 0; column < columns; ++column)
        {
            nodes.push_back({Id(), sub | static_cast<uint32_t>(column + 1)});
        }
    }
    return SliceNodes(nodes, first, out, capacity, total);
}

bool TableView::Perform(uint32_t sub, Action action, int32_t value, std::string_view text)
{
    const uint32_t key = sub >> 8;
    const uint32_t part = sub & 0xFFU;
    if (sub != 0 && key == 0)
    {
        if (action == Action::Sort && part - 1 < m_columns.size())
        {
            SortByUser(part - 1);
            return true;
        }
        return false;
    }
    const size_t row = key == 0 ? None : IndexOf(key);
    if (row == None || part != 0)
    {
        return Widget::Perform(sub, action, value, text);
    }
    switch (action)
    {
    case Action::Press:
        Choose(row);
        Activate(row);
        return true;
    case Action::Select:
        Choose(row);
        return true;
    case Action::Reveal:
        m_body->Reveal(BodyRow(PositionOf(row), m_body->Bounds().width));
        return true;
    default:
        return false;
    }
}

Size TableView::Measure(int32_t available_width)
{
    EnsureWidths();
    int64_t natural = 0;
    for (const int64_t width : m_natural)
    {
        natural += width;
    }
    return {available_width != Unbounded ? available_width : Saturate(natural),
            Saturate(int64_t{HeaderHeight(TextScale(), Scale())} +
                     int64_t{m_visible_rows} * RowHeight(TextScale(), Scale()))};
}

void TableView::Arrange(const Rectangle& bounds)
{
    Widget::Arrange(bounds);
    const Rectangle own = Bounds();
    const int32_t header = HeaderHeight(TextScale(), Scale());
    m_scroll->Arrange({0, header, own.width, std::max(0, own.height - header)});
}

bool TableView::Focusable() const
{
    return !m_rows.empty();
}

bool TableView::ShowsFocusRing() const
{
    return true;
}

int32_t TableView::FocusRadius() const
{
    return Px(RadiusSmall);
}

bool TableView::StateAffectsPaint() const
{
    return false;
}

void TableView::InvalidatePosition(size_t position)
{
    if (position < m_rows.size())
    {
        m_body->Invalidate(BodyRow(position, m_body->Bounds().width));
    }
}

void TableView::SetHover(size_t position)
{
    if (position != m_hover)
    {
        InvalidatePosition(m_hover);
        m_hover = position;
        InvalidatePosition(m_hover);
    }
}

void TableView::Select(size_t row)
{
    if (m_multiple)
    {
        m_anchor = row;
        ApplyMarks(row == None ? std::vector<bool>(m_rows.size(), false) : Range(row, row), row);
        if (row != None)
        {
            m_body->Reveal(BodyRow(m_position[row], m_body->Bounds().width));
        }
        return;
    }
    EnsureOrder();
    const size_t old = m_selected;
    m_selected = row;
    if (old != row && old != None)
    {
        InvalidatePosition(m_position[old]);
    }
    if (row != None)
    {
        const size_t position = m_position[row];
        if (old != row)
        {
            InvalidatePosition(position);
        }
        m_body->Reveal(BodyRow(position, m_body->Bounds().width));
    }
    if (old != row)
    {
        Notify(SemanticEvent::Selection);
    }
}

void TableView::Choose(size_t row)
{
    if (row >= m_rows.size() || (row == m_selected && SelectedCount() == 1))
    {
        return;
    }
    Select(row);
    if (m_on_changed)
    {
        const std::function<void(size_t)> callback = m_on_changed;
        callback(row);
    }
}

void TableView::Activate(size_t row)
{
    if (row < m_rows.size() && m_on_activated)
    {
        const std::function<void(size_t)> callback = m_on_activated;
        callback(row);
    }
}

void TableView::SortByUser(size_t column)
{
    const bool ascending = m_sort_column == column ? !m_ascending : true;
    SortBy(column, ascending);
    if (m_on_sorted)
    {
        const std::function<void(size_t, bool)> callback = m_on_sorted;
        callback(column, ascending);
    }
}

void TableView::HeaderPress(int32_t x)
{
    const std::vector<int32_t> widths = ColumnWidths();
    int64_t left = 0;
    for (size_t column = 0; column < widths.size(); ++column)
    {
        if (x >= left && x < left + widths[column])
        {
            SortByUser(column);
            return;
        }
        left += widths[column];
    }
}

bool TableView::BodyPointer(const PointerEvent& event)
{
    const int64_t y = event.position.y;
    const size_t position =
        y >= 0 && y / RowHeight(TextScale(), Scale()) < static_cast<int64_t>(m_rows.size())
            ? static_cast<size_t>(y / RowHeight(TextScale(), Scale()))
            : None;
    switch (event.kind)
    {
    case PointerKind::Enter:
    case PointerKind::Move:
        SetHover(position);
        if (m_pending != None)
        {
            const int64_t dx = int64_t{event.position.x} - m_press.x;
            const int64_t dy = int64_t{event.position.y} - m_press.y;
            if (dx * dx + dy * dy > int64_t{Px(4)} * Px(4))
            {
                m_pending = None;
            }
        }
        if (m_banding)
        {
            MoveBand(event.position);
        }
        return false;
    case PointerKind::Leave:
        SetHover(None);
        return false;
    case PointerKind::Release:
        EndBand();
        if (const size_t pending = std::exchange(m_pending, None); pending != None)
        {
            m_collapsed_from = m_marks;
            m_collapsed_row = pending;
            m_anchor = pending;
            ChooseMarks(Range(pending, pending), pending);
        }
        return false;
    case PointerKind::Cancel:
        EndBand();
        m_pending = None;
        return false;
    case PointerKind::Press:
    {
        if (event.button != Button::Left)
        {
            return false;
        }
        ClearHeaderColumn();
        if (m_multiple)
        {
            return PressMultiple(event, position);
        }
        if (position == None)
        {
            return true;
        }
        const size_t row = RowAtPosition(position);
        Choose(row);
        if (event.click_count == 2 && m_selected == row)
        {
            Activate(row);
        }
        return true;
    }
    default:
        return false;
    }
}

bool TableView::PressMultiple(const PointerEvent& event, size_t position)
{
    EndBand();
    m_pending = None;
    m_press = event.position;
    const size_t collapsed = std::exchange(m_collapsed_row, None);
    const bool toggle = (event.modifiers & (Mask(Modifier::Super) | Mask(Modifier::Control))) != 0;
    const bool shift = (event.modifiers & Mask(Modifier::Shift)) != 0;
    if (position == None)
    {
        if (!toggle && !shift)
        {
            m_anchor = None;
            ChooseMarks(std::vector<bool>(m_rows.size(), false), None);
        }
        m_banding = true;
        m_band_modifiers = toggle ? Mask(Modifier::Super) : (shift ? Mask(Modifier::Shift) : 0);
        m_band_base = m_marks;
        m_band = {event.position.x, event.position.y, 0, 0};
        return true;
    }
    const size_t row = RowAtPosition(position);
    if (toggle)
    {
        std::vector<bool> marks = m_marks;
        marks[row] = !marks[row];
        m_anchor = row;
        const size_t lead = marks[row] ? row : m_selected;
        ChooseMarks(std::move(marks), lead);
        return true;
    }
    if (shift)
    {
        if (m_anchor == None)
        {
            m_anchor = m_selected != None ? m_selected : row;
        }
        ChooseMarks(Range(m_anchor, row), row);
        return true;
    }
    if (event.click_count == 2 && collapsed == row && m_collapsed_from.size() == m_rows.size())
    {
        ChooseMarks(std::move(m_collapsed_from), row);
        Activate(row);
        return true;
    }
    if (m_marks[row] && m_mark_count > 1)
    {
        m_pending = row;
        if (event.click_count == 2)
        {
            m_pending = None;
            Activate(row);
        }
        return true;
    }
    Choose(row);
    if (event.click_count == 2 && m_selected == row)
    {
        Activate(row);
    }
    return true;
}

void TableView::MoveBand(Point point)
{
    const int32_t left = std::min(point.x, m_press.x);
    const int32_t top = std::min(point.y, m_press.y);
    const Rectangle band{left, top, std::max(point.x, m_press.x) - left,
                         std::max(point.y, m_press.y) - top};
    m_body->Invalidate(m_band);
    m_band = band;
    m_body->Invalidate(m_band);
    std::vector<bool> marks =
        m_band_modifiers != 0 ? m_band_base : std::vector<bool>(m_rows.size(), false);
    const int64_t height = RowHeight(TextScale(), Scale());
    const int64_t count = static_cast<int64_t>(m_rows.size());
    const int64_t first = std::clamp<int64_t>(int64_t{band.y} / height, 0, count);
    const int64_t last = std::min<int64_t>(count - 1, (int64_t{band.y} + band.height) / height);
    size_t touched = None;
    EnsureOrder();
    for (int64_t position = first; position <= last && band.y + band.height >= 0; ++position)
    {
        const size_t row = m_order[static_cast<size_t>(position)];
        marks[row] = m_band_modifiers == Mask(Modifier::Super) ? !m_band_base[row] : true;
        touched = row;
    }
    const size_t lead = m_selected != None && marks[m_selected] ? m_selected : touched;
    m_anchor = lead;
    ChooseMarks(std::move(marks), lead);
}

void TableView::EndBand()
{
    if (m_banding)
    {
        m_banding = false;
        m_band_base.clear();
        m_body->Invalidate(m_band);
    }
}

bool TableView::OnPointer(const PointerEvent& event)
{
    if (event.position.y >= HeaderHeight(TextScale(), Scale()))
    {
        return false;
    }
    switch (event.kind)
    {
    case PointerKind::Enter:
    case PointerKind::Move:
        SetHover(None);
        return false;
    case PointerKind::Press:
        if (event.button != Button::Left)
        {
            return false;
        }
        ClearHeaderColumn();
        HeaderPress(event.position.x);
        return true;
    default:
        return false;
    }
}

bool TableView::OnKey(const KeyEvent& event)
{
    if (m_multiple && !m_rows.empty())
    {
        const uint8_t held = event.modifiers & (Mask(Modifier::Control) | Mask(Modifier::Alt) |
                                                Mask(Modifier::Super) | Mask(Modifier::Shift));
        if (event.code == KeyA && held == Mask(Modifier::Super))
        {
            if (event.action == KeyAction::Press)
            {
                m_anchor = m_selected != None ? m_selected : RowAtPosition(0);
                ChooseMarks(std::vector<bool>(m_rows.size(), true), m_anchor);
            }
            return true;
        }
        if (event.code == KeyEscape && held == 0 && m_mark_count > 0)
        {
            if (event.action == KeyAction::Press)
            {
                m_anchor = None;
                ChooseMarks(std::vector<bool>(m_rows.size(), false), None);
            }
            return true;
        }
    }
    const uint8_t blockers = Mask(Modifier::Control) | Mask(Modifier::Alt) | Mask(Modifier::Super);
    if (m_rows.empty() || (event.modifiers & blockers) != 0)
    {
        return false;
    }
    const size_t count = m_rows.size();
    const size_t position = m_selected == None ? None : PositionOf(m_selected);
    const size_t page = static_cast<size_t>(std::max<int64_t>(
        1, int64_t{m_scroll->ViewportSize().height} / RowHeight(TextScale(), Scale())));
    size_t target;
    switch (event.code)
    {
    case KeyUp:
        target = position == None ? count - 1 : (position > 0 ? position - 1 : 0);
        break;
    case KeyDown:
        target = position == None ? 0 : std::min(position + 1, count - 1);
        break;
    case KeyPageUp:
        target = position == None ? 0 : (position >= page ? position - page : 0);
        break;
    case KeyPageDown:
        target =
            position == None ? std::min(page, count) - 1 : std::min(position + page, count - 1);
        break;
    case KeyHome:
        target = 0;
        break;
    case KeyEnd:
        target = count - 1;
        break;
    case KeyEnter:
    case KeyKeypadEnter:
    {
        const size_t selected = m_selected;
        if (event.action == KeyAction::Press && selected != None)
        {
            Activate(selected);
        }
        return selected != None;
    }
    case KeyLeft:
    case KeyRight:
        if (event.action != KeyAction::Release)
        {
            MoveHeaderColumn(event.code == KeyRight);
        }
        return true;
    case KeySpace:
        if (event.action == KeyAction::Press)
        {
            SortByUser(CurrentHeaderColumn());
        }
        return true;
    default:
        return false;
    }
    if (event.action == KeyAction::Release)
    {
        return true;
    }
    const size_t row = RowAtPosition(target);
    if (m_multiple && (event.modifiers & Mask(Modifier::Shift)) != 0)
    {
        if (m_anchor == None)
        {
            m_anchor = m_selected != None ? m_selected : row;
        }
        ChooseMarks(Range(m_anchor, row), row);
        return true;
    }
    Choose(row);
    return true;
}

// The column Space sorts by: the current one, else the sorted one, else the first.
size_t TableView::CurrentHeaderColumn()
{
    if (m_header_column >= m_columns.size())
    {
        m_header_column = m_sort_column < m_columns.size() ? m_sort_column : 0;
        Invalidate({0, 0, Bounds().width, HeaderHeight(TextScale(), Scale())});
        NotifyHeader(m_header_column);
    }
    return m_header_column;
}

void TableView::MoveHeaderColumn(bool forward)
{
    if (m_columns.empty())
    {
        return;
    }
    const size_t before = m_header_column;
    if (m_header_column >= m_columns.size())
    {
        m_header_column = forward ? 0 : m_columns.size() - 1;
    }
    else if (forward)
    {
        m_header_column = std::min(m_header_column + 1, m_columns.size() - 1);
    }
    else
    {
        m_header_column = m_header_column > 0 ? m_header_column - 1 : 0;
    }
    if (m_header_column != before)
    {
        Invalidate({0, 0, Bounds().width, HeaderHeight(TextScale(), Scale())});
        NotifyHeader(before);
        NotifyHeader(m_header_column);
    }
}

void TableView::ClearHeaderColumn()
{
    if (m_header_column != None)
    {
        const size_t before = m_header_column;
        m_header_column = None;
        Invalidate({0, 0, Bounds().width, HeaderHeight(TextScale(), Scale())});
        NotifyHeader(before);
    }
}

void TableView::Paint(Graphics::Canvas& canvas, const PaintContext& context)
{
    if (!Faded(*this))
    {
        PaintHeader(canvas, context.theme);
        return;
    }
    const Rectangle bounds = Bounds();
    PaintFaded(canvas, {0, 0, bounds.width, HeaderHeight(TextScale(), Scale())}, DisabledOpacity,
               [&](Graphics::Canvas& scratch) { PaintHeader(scratch, context.theme); });
}

void TableView::PaintHeader(Graphics::Canvas& canvas, const Theme& theme)
{
    const Text::Style font = TextStyle(TypeRole::Body);
    const int32_t width = Bounds().width;
    const int32_t height = HeaderHeight(TextScale(), Scale());
    const int32_t hairline = Px(1);
    canvas.FillRectangle({0, 0, width, height - hairline}, theme.raised);
    canvas.FillRectangle({0, height - hairline, width, hairline}, theme.line);
    const std::vector<int32_t> widths = ColumnWidths();
    int64_t left = 0;
    for (size_t column = 0; column < widths.size(); ++column)
    {
        std::string title = m_columns[column].title;
        if (column == m_sort_column)
        {
            title += m_ascending ? " \xE2\x86\x91" : " \xE2\x86\x93";
        }
        DrawCellText(canvas, font,
                     {Saturate(left + Px(CellPaddingX)), 0,
                      std::max(0, widths[column] - 2 * Px(CellPaddingX)), height - hairline},
                     title, column > 0, theme.muted);
        if (column == m_header_column && Focused())
        {
            canvas.FillRectangle({Saturate(left + Px(CellPaddingX)), height - Px(3),
                                  std::max(0, widths[column] - 2 * Px(CellPaddingX)), Px(2)},
                                 theme.accent);
        }
        left += widths[column];
    }
}

void TableView::PaintRows(Graphics::Canvas& canvas, const Theme& theme, int32_t width)
{
    if (m_rows.empty())
    {
        return;
    }
    EnsureOrder();
    const std::vector<int32_t> widths = WidthsFor(width);
    const Text::Style body = TextStyle(TypeRole::Body);
    const Text::Style mono = TextStyle(TypeRole::Mono);
    const int32_t height = RowHeight(TextScale(), Scale());
    const Rectangle clip = canvas.Clip();
    const int64_t clip_top = int64_t{clip.y} - canvas.OriginY();
    const int64_t clip_bottom = clip_top + clip.height;
    const int64_t count = static_cast<int64_t>(m_rows.size());
    const int64_t first = std::clamp<int64_t>(clip_top / height, 0, count);
    const int64_t last = std::min<int64_t>(count - 1, (clip_bottom - 1) / height);
    for (int64_t position = first; position <= last; ++position)
    {
        ++m_painted;
        const size_t row = m_order[static_cast<size_t>(position)];
        const Rectangle area = BodyRow(static_cast<size_t>(position), width);
        const bool selected = IsSelected(row);
        if (selected)
        {
            canvas.FillRectangle(area, theme.accent);
        }
        else if (static_cast<size_t>(position) == m_hover)
        {
            canvas.FillRectangle(area, theme.raised);
        }
        const Graphics::Color color =
            selected ? theme.on_accent : (m_rows[row].muted ? theme.muted : theme.text);
        int64_t left = 0;
        for (size_t column = 0; column < widths.size(); ++column)
        {
            const Text::Style& font = m_columns[column].kind == ColumnKind::Number ? mono : body;
            int64_t text_left = left + Px(CellPaddingX);
            int32_t text_width = std::max(0, widths[column] - 2 * Px(CellPaddingX));
            if (const std::optional<GlyphId> glyph = m_rows[row].glyph; column == 0 && glyph)
            {
                const int32_t side = IconSide();
                DrawGlyph(canvas, *glyph,
                          {Saturate(text_left), area.y + (area.height - side) / 2, side, side},
                          selected ? theme.on_accent
                                   : (m_rows[row].muted ? theme.muted : theme.accent));
                text_left += side + Px(CellPaddingX);
                text_width = std::max(0, text_width - side - Px(CellPaddingX));
            }
            DrawCellText(canvas, font, {Saturate(text_left), area.y, text_width, area.height},
                         Cell(row, column), column > 0, color);
            left += widths[column];
        }
        if (row == m_drop_row)
        {
            canvas.StrokeRoundedRectangle(area, Px(RadiusSmall), Px(2), theme.accent);
        }
    }
    if (m_banding && m_band.width > 0 && m_band.height > 0)
    {
        canvas.FillRectangle(m_band, Graphics::WithAlpha(theme.accent, BandAlpha));
        canvas.StrokeRoundedRectangle(m_band, 0, Px(1), theme.accent);
    }
}

} // namespace FeatherOS::UI
