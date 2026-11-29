#include "list_view.h"

#include "../art.h"
#include "../fade.h"
#include "../../text/utf8.h"
#include "../fonts.h"
#include "../window.h"

#include <algorithm>
#include <stdint.h>

namespace FeatherOS::UI
{

namespace
{

constexpr uint16_t KeyHome = 102;
constexpr uint16_t KeyUp = 103;
constexpr uint16_t KeyEnd = 107;
constexpr uint16_t KeyDown = 108;
constexpr uint16_t KeyKeypadEnter = 96;

// Lower case for ASCII, Latin-1, Latin Extended-A, Greek and Cyrillic; anything else is itself.
char32_t Fold(char32_t c)
{
    if (c >= 'A' && c <= 'Z')
    {
        return c + 0x20;
    }
    if (c < 0xC0)
    {
        return c;
    }
    if (c <= 0xDE)
    {
        return c == 0xD7 ? c : c + 0x20;
    }
    if (c >= 0x100 && c <= 0x17F)
    {
        if (c == 0x130 || c == 0x131 || c == 0x138 || c == 0x149 || c == 0x17F)
        {
            return c;
        }
        if (c == 0x178)
        {
            return 0xFF;
        }
        const bool odd_upper = (c >= 0x139 && c <= 0x148) || (c >= 0x179 && c <= 0x17E);
        if (odd_upper)
        {
            return (c & 1U) != 0 ? c + 1 : c;
        }
        return (c & 1U) == 0 ? c + 1 : c;
    }
    if (c >= 0x391 && c <= 0x3A9 && c != 0x3A2)
    {
        return c + 0x20;
    }
    if (c >= 0x410 && c <= 0x42F)
    {
        return c + 0x20;
    }
    if (c >= 0x400 && c <= 0x40F)
    {
        return c + 0x50;
    }
    return c;
}

bool StartsWith(const std::string& text, const std::vector<char32_t>& needle)
{
    size_t position = 0;
    for (const char32_t wanted : needle)
    {
        if (position >= text.size())
        {
            return false;
        }
        size_t used = 0;
        const char32_t found =
            Text::DecodeNext(text.data() + position, text.size() - position, &used);
        position += used;
        if (Fold(found) != wanted)
        {
            return false;
        }
    }
    return true;
}

int32_t BorderFor(const Theme& theme)
{
    return theme.family == Family::HighContrast ? ContrastBorderWidth : 1;
}

} // namespace

ListView::ListView(Window& window)
    : m_window(window), m_selected(None), m_text_width(0), m_width_known(true), m_search_timer(0)
{
    SetRole(Role::List);
}

size_t ListView::AddItem(std::string_view text, std::optional<GlyphId> glyph)
{
    if (m_items.size() >= MaximumItems)
    {
        return None;
    }
    m_items.push_back({std::string(text), glyph});
    m_width_known = false;
    if (m_items.size() == 1)
    {
        FocusableChanged();
    }
    Invalidate();
    InvalidateLayout();
    return m_items.size() - 1;
}

void ListView::RemoveItem(size_t index)
{
    if (index >= m_items.size())
    {
        return;
    }
    m_items.erase(m_items.begin() + static_cast<std::ptrdiff_t>(index));
    m_width_known = false;
    if (m_items.empty())
    {
        m_selected = None;
    }
    else if (m_selected != None && m_selected > index)
    {
        --m_selected;
    }
    else if (m_selected != None && m_selected == index)
    {
        m_selected = std::min(index, m_items.size() - 1);
    }
    EndSearch();
    if (m_items.empty())
    {
        FocusableChanged();
    }
    Invalidate();
    InvalidateLayout();
}

void ListView::Clear()
{
    if (m_items.empty())
    {
        return;
    }
    m_items.clear();
    m_selected = None;
    m_width_known = false;
    EndSearch();
    FocusableChanged();
    Invalidate();
    InvalidateLayout();
}

size_t ListView::ItemCount() const
{
    return m_items.size();
}

const std::string& ListView::ItemText(size_t index) const
{
    static const std::string empty;
    return index < m_items.size() ? m_items[index].text : empty;
}

size_t ListView::Selected() const
{
    return m_selected;
}

void ListView::SetSelected(size_t index)
{
    Select(index < m_items.size() ? index : None);
}

void ListView::SetOnChanged(std::function<void(size_t)> callback)
{
    m_on_changed = std::move(callback);
}

void ListView::SetOnActivated(std::function<void(size_t)> callback)
{
    m_on_activated = std::move(callback);
}

Rectangle ListView::RowRectangle(size_t index) const
{
    return {Inset, Saturate(int64_t{Inset} + static_cast<int64_t>(index) * RowHeight),
            std::max(0, Bounds().width - 2 * Inset), RowHeight};
}

size_t ListView::RowAt(int32_t y) const
{
    if (y < Inset)
    {
        return None;
    }
    const size_t row = static_cast<size_t>((int64_t{y} - Inset) / RowHeight);
    return row < m_items.size() ? row : None;
}

Size ListView::Measure(int32_t available_width)
{
    if (!m_width_known)
    {
        const Graphics::Font& font = FontOf(TypeRole::Body);
        m_text_width = 0;
        for (const Item& item : m_items)
        {
            m_text_width =
                std::max<int64_t>(m_text_width, int64_t{font.MeasureText(item.text.c_str())} +
                                                    (item.glyph ? GlyphSize + GlyphGap : 0));
        }
        m_width_known = true;
    }
    const int32_t natural = Saturate(2 * (Inset + RowPaddingX) + m_text_width);
    return {available_width == Unbounded ? natural : available_width,
            Saturate(2 * int64_t{Inset} + static_cast<int64_t>(m_items.size()) * RowHeight)};
}

bool ListView::Focusable() const
{
    return !m_items.empty();
}

bool ListView::ShowsFocusRing() const
{
    return true;
}

int32_t ListView::FocusRadius() const
{
    return RadiusSmall;
}

void ListView::Select(size_t index)
{
    if (index == m_selected)
    {
        if (index != None)
        {
            Reveal(RowRectangle(index));
        }
        return;
    }
    const size_t old = m_selected;
    m_selected = index;
    if (old != None)
    {
        Invalidate(RowRectangle(old));
    }
    if (index != None)
    {
        Invalidate(RowRectangle(index));
        Reveal(RowRectangle(index));
    }
}

void ListView::Choose(size_t index)
{
    if (index >= m_items.size() || index == m_selected)
    {
        return;
    }
    Select(index);
    if (m_on_changed)
    {
        const std::function<void(size_t)> callback = m_on_changed;
        callback(index);
    }
}

void ListView::Activate(size_t index)
{
    if (index < m_items.size() && m_on_activated)
    {
        const std::function<void(size_t)> callback = m_on_activated;
        callback(index);
    }
}

bool ListView::OnPointer(const PointerEvent& event)
{
    if (event.kind != PointerKind::Press || event.button != Button::Left)
    {
        return false;
    }
    EndSearch();
    const Rectangle first = RowRectangle(0);
    const size_t row = event.position.x >= first.x && event.position.x < first.x + first.width
                           ? RowAt(event.position.y)
                           : None;
    if (row == None)
    {
        return true;
    }
    Choose(row);
    if (event.click_count == 2 && m_selected == row)
    {
        Activate(row);
    }
    return true;
}

bool ListView::OnKey(const KeyEvent& event)
{
    const uint8_t blockers = Mask(Modifier::Control) | Mask(Modifier::Alt) | Mask(Modifier::Super);
    if (m_items.empty() || (event.modifiers & blockers) != 0)
    {
        return false;
    }
    const size_t count = m_items.size();
    size_t target;
    switch (event.code)
    {
    case KeyUp:
        target = m_selected == None ? count - 1 : (m_selected > 0 ? m_selected - 1 : 0);
        break;
    case KeyDown:
        target = m_selected == None ? 0 : std::min(m_selected + 1, count - 1);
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
            EndSearch();
            Activate(selected);
        }
        return selected != None;
    }
    default:
        return false;
    }
    if (event.action != KeyAction::Release)
    {
        EndSearch();
        Choose(target);
    }
    return true;
}

void ListView::OnFocus(bool focused)
{
    if (!focused)
    {
        EndSearch();
    }
}

bool ListView::OnText(char32_t code_point)
{
    if (m_items.empty() || code_point < 0x20 || code_point == 0x7F ||
        (code_point == U' ' && m_search.empty()))
    {
        return false;
    }
    Search(code_point);
    return true;
}

void ListView::Search(char32_t letter)
{
    if (m_search.size() >= 64)
    {
        m_search.erase(m_search.begin());
    }
    m_search.push_back(Fold(letter));
    RestartSearchTimer();
    const bool repeated = std::all_of(m_search.begin(), m_search.end(),
                                      [this](char32_t value) { return value == m_search.back(); });
    // The same letter again goes on to the next row with it; more letters are a prefix that the
    // current row may already satisfy.
    const size_t found =
        repeated ? FindPrefix({m_search.back()}, m_selected == None ? 0 : m_selected + 1)
                 : FindPrefix(m_search, m_selected == None ? 0 : m_selected);
    Choose(found);
}

size_t ListView::FindPrefix(const std::vector<char32_t>& needle, size_t from) const
{
    const size_t count = m_items.size();
    for (size_t step = 0; step < count; ++step)
    {
        const size_t index = (from + step) % count;
        if (StartsWith(m_items[index].text, needle))
        {
            return index;
        }
    }
    return None;
}

void ListView::RestartSearchTimer()
{
    if (m_search_timer != 0)
    {
        m_window.CancelTimer(m_search_timer);
    }
    m_search_timer = m_window.AddTimer(SearchTimeoutMs, [this] { EndSearch(); }, this);
}

void ListView::EndSearch()
{
    m_search.clear();
    if (m_search_timer != 0)
    {
        m_window.CancelTimer(m_search_timer);
        m_search_timer = 0;
    }
}

void ListView::Paint(Graphics::Canvas& canvas, const PaintContext& context)
{
    if (!Faded(*this))
    {
        PaintList(canvas, context.theme);
        return;
    }
    const Rectangle bounds = Bounds();
    PaintFaded(canvas, {0, 0, bounds.width, bounds.height}, DisabledOpacity,
               [&](Graphics::Canvas& scratch) { PaintList(scratch, context.theme); });
}

void ListView::PaintList(Graphics::Canvas& canvas, const Theme& theme)
{
    const Rectangle bounds = Bounds();
    const Graphics::Font& font = FontOf(TypeRole::Body);
    const Rectangle box{0, 0, bounds.width, bounds.height};
    canvas.FillRoundedRectangle(box, RadiusSmall, theme.sunken);
    const Rectangle clip = canvas.Clip();
    // The clip is in the surface's coordinates.
    const int64_t clip_top = int64_t{clip.y} - canvas.OriginY();
    const int64_t clip_bottom = clip_top + clip.height;
    if (!m_items.empty() && clip_bottom > Inset)
    {
        const int64_t first = std::max<int64_t>(0, (clip_top - Inset) / RowHeight);
        const int64_t last = std::min<int64_t>(static_cast<int64_t>(m_items.size()) - 1,
                                               (clip_bottom - 1 - Inset) / RowHeight);
        const int32_t line = font.LineHeight();
        for (int64_t index = first; index <= last; ++index)
        {
            const Item& item = m_items[static_cast<size_t>(index)];
            const bool selected = static_cast<size_t>(index) == m_selected;
            const Rectangle row = RowRectangle(static_cast<size_t>(index));
            if (selected)
            {
                canvas.FillRoundedRectangle(row, RadiusSmall, theme.accent);
            }
            const Graphics::Color color = selected ? theme.on_accent : theme.text;
            int32_t left = row.x + RowPaddingX;
            if (item.glyph)
            {
                DrawGlyph(canvas, *item.glyph,
                          {left, row.y + (RowHeight - GlyphSize) / 2, GlyphSize, GlyphSize}, color);
                left += GlyphSize + GlyphGap;
            }
            canvas.DrawTextEllipsis(font,
                                    {left, row.y + (RowHeight - line) / 2,
                                     std::max(0, row.x + row.width - RowPaddingX - left), line},
                                    item.text.c_str(), color);
        }
    }
    canvas.StrokeRoundedRectangle(box, RadiusSmall, BorderFor(theme), theme.line);
}

} // namespace FeatherOS::UI
