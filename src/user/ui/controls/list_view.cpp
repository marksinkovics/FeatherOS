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

} // namespace

ListView::ListView(Window& window)
    : m_window(window), m_selected(None), m_hover(None), m_text_width(0), m_width_known(true),
      m_search_timer(0)
{
    SetRole(Role::List);
}

size_t ListView::AddItem(std::string_view text, std::optional<GlyphId> glyph)
{
    if (m_items.size() >= MaximumItems)
    {
        return None;
    }
    m_items.push_back({std::string(text), glyph, std::nullopt, {}, std::nullopt});
    m_keys.Add();
    m_width_known = false;
    if (m_items.size() == 1)
    {
        FocusableChanged();
    }
    Invalidate();
    InvalidateLayout();
    Notify(SemanticEvent::Children);
    return m_items.size() - 1;
}

void ListView::RemoveItem(size_t index)
{
    if (index >= m_items.size())
    {
        return;
    }
    m_items.erase(m_items.begin() + static_cast<std::ptrdiff_t>(index));
    m_keys.Remove(index);
    m_hover = None;
    m_drop_target = None;
    m_armed = None;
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
    Notify(SemanticEvent::Children);
}

void ListView::Clear()
{
    if (m_items.empty())
    {
        return;
    }
    m_items.clear();
    m_keys.Clear();
    m_selected = None;
    m_hover = None;
    m_drop_target = None;
    m_armed = None;
    m_width_known = false;
    EndSearch();
    FocusableChanged();
    Invalidate();
    InvalidateLayout();
    Notify(SemanticEvent::Children);
}

void ListView::SetTrailing(size_t index, GlyphId glyph, std::string_view label)
{
    if (index >= m_items.size())
    {
        return;
    }
    m_items[index].trailing = glyph;
    m_items[index].trailing_label = label;
    m_width_known = false;
    Invalidate(RowRectangle(index));
    InvalidateLayout();
    Notify(SemanticEvent::Children);
}

void ListView::SetItemTone(size_t index, std::optional<Tone> tone)
{
    if (index < m_items.size() && m_items[index].tone != tone)
    {
        m_items[index].tone = tone;
        Invalidate();
    }
}

void ListView::SetOnTrailing(std::function<void(size_t)> callback)
{
    m_on_trailing = std::move(callback);
}

Rectangle ListView::TrailingRectangle(size_t index) const
{
    if (index >= m_items.size() || !m_items[index].trailing)
    {
        return {0, 0, 0, 0};
    }
    const Rectangle row = RowRectangle(index);
    const int32_t width = std::min(row.width, Px(GlyphSize) + 2 * Px(RowPaddingX));
    return {row.x + row.width - width, row.y, width, row.height};
}

size_t ListView::TrailingUnder(Point position) const
{
    const size_t row = RowUnder(position);
    if (row == None)
    {
        return None;
    }
    const Rectangle button = TrailingRectangle(row);
    return position.x >= button.x && position.x < button.x + button.width ? row : None;
}

void ListView::PressTrailing(size_t index)
{
    if (index < m_items.size() && m_items[index].trailing && m_on_trailing)
    {
        const std::function<void(size_t)> callback = m_on_trailing;
        callback(index);
    }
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

uint32_t ListView::KeyAt(size_t index) const
{
    return m_keys.KeyAt(index);
}

size_t ListView::IndexOf(uint32_t key) const
{
    const size_t index = m_keys.IndexOf(key);
    return index == SIZE_MAX ? None : index;
}

bool ListView::Describe(uint32_t sub, SemanticNode* node) const
{
    if (sub == 0)
    {
        if (!Widget::Describe(0, node))
        {
            return false;
        }
        node->set_size = static_cast<uint32_t>(m_items.size());
        if (m_selected != None)
        {
            node->value = m_items[m_selected].text;
        }
        return true;
    }
    const size_t index = IndexOf(sub & ~TrailingBit);
    if (index == None)
    {
        return false;
    }
    if ((sub & TrailingBit) != 0)
    {
        if (!m_items[index].trailing)
        {
            return false;
        }
        DescribeItem(node, sub, {Id(), sub & ~TrailingBit}, Role::Button,
                     m_items[index].trailing_label, TrailingRectangle(index), Mask(Action::Press));
        return true;
    }
    DescribeItem(node, sub, {Id(), 0}, Role::ListItem, m_items[index].text, RowRectangle(index),
                 Mask(Action::Press) | Mask(Action::Select));
    node->states |= index == m_selected ? Mask(State::Selected) : 0;
    node->set_size = static_cast<uint32_t>(m_items.size());
    node->set_index = static_cast<uint32_t>(index + 1);
    return true;
}

size_t ListView::SemanticChildren(uint32_t sub, size_t first, NodeId* out, size_t capacity,
                                  size_t* total) const
{
    std::vector<NodeId> nodes;
    if (sub != 0 && (sub & TrailingBit) == 0)
    {
        const size_t index = IndexOf(sub);
        if (index != None && m_items[index].trailing)
        {
            nodes.push_back({Id(), sub | TrailingBit});
        }
    }
    if (sub == 0 && !m_items.empty())
    {
        size_t from = 1;
        size_t to = 0;
        Rectangle visible;
        if (VisiblePart(*this, {0, 0, Bounds().width, Bounds().height}, &visible))
        {
            const int64_t top =
                std::max<int64_t>(0, (int64_t{visible.y} - Px(Inset)) / Px(RowHeight));
            const int64_t bottom =
                (int64_t{visible.y} + visible.height - 1 - Px(Inset)) / Px(RowHeight);
            from = static_cast<size_t>(top);
            to = static_cast<size_t>(std::min(bottom, static_cast<int64_t>(m_items.size()) - 1));
        }
        for (size_t index = from; index <= to && to < m_items.size(); ++index)
        {
            nodes.push_back({Id(), m_keys.KeyAt(index)});
        }
        if (m_selected != None && (m_selected < from || m_selected > to))
        {
            const NodeId selected{Id(), m_keys.KeyAt(m_selected)};
            nodes.insert(m_selected < from ? nodes.begin() : nodes.end(), selected);
        }
    }
    return SliceNodes(nodes, first, out, capacity, total);
}

bool ListView::Perform(uint32_t sub, Action action, int32_t value, std::string_view text)
{
    const size_t index = sub == 0 ? None : IndexOf(sub & ~TrailingBit);
    if (index != None && (sub & TrailingBit) != 0)
    {
        if (action != Action::Press || !m_items[index].trailing)
        {
            return false;
        }
        EndSearch();
        PressTrailing(index);
        return true;
    }
    if (index == None)
    {
        return Widget::Perform(sub, action, value, text);
    }
    switch (action)
    {
    case Action::Press:
        EndSearch();
        Choose(index);
        Activate(index);
        return true;
    case Action::Select:
        EndSearch();
        Choose(index);
        return true;
    case Action::Reveal:
        Reveal(RowRectangle(index));
        return true;
    default:
        return false;
    }
}

Rectangle ListView::RowRectangle(size_t index) const
{
    return {Px(Inset), Saturate(int64_t{Px(Inset)} + static_cast<int64_t>(index) * Px(RowHeight)),
            std::max(0, Bounds().width - 2 * Px(Inset)), Px(RowHeight)};
}

size_t ListView::RowAt(int32_t y) const
{
    if (y < Px(Inset))
    {
        return None;
    }
    const size_t row = static_cast<size_t>((int64_t{y} - Px(Inset)) / Px(RowHeight));
    return row < m_items.size() ? row : None;
}

Size ListView::Measure(int32_t available_width)
{
    if (!m_width_known)
    {
        const Text::Style style = TextStyle(TypeRole::Body);
        m_text_width = 0;
        for (const Item& item : m_items)
        {
            m_text_width = std::max<int64_t>(
                m_text_width, int64_t{m_cache.Width(item.text, style)} +
                                  (item.glyph ? Px(GlyphSize) + Px(GlyphGap) : 0) +
                                  (item.trailing ? Px(GlyphSize) + Px(GlyphGap) : 0));
        }
        m_width_known = true;
    }
    const int32_t natural = Saturate(int64_t{2} * (Px(Inset) + Px(RowPaddingX)) + m_text_width);
    return {
        available_width == Unbounded ? natural : available_width,
        Saturate(2 * int64_t{Px(Inset)} + static_cast<int64_t>(m_items.size()) * Px(RowHeight))};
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
    return Px(RadiusSmall);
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
    Notify(SemanticEvent::Selection);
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

size_t ListView::RowUnder(Point position) const
{
    const Rectangle first = RowRectangle(0);
    return position.x >= first.x && position.x < first.x + first.width ? RowAt(position.y) : None;
}

void ListView::SetDropTarget(size_t index)
{
    if (index == m_drop_target)
    {
        return;
    }
    if (m_drop_target < m_items.size())
    {
        Invalidate(RowRectangle(m_drop_target));
    }
    m_drop_target = index;
    if (m_drop_target < m_items.size())
    {
        Invalidate(RowRectangle(m_drop_target));
    }
}

size_t ListView::DropTarget() const
{
    return m_drop_target;
}

void ListView::SetHover(size_t row)
{
    if (row == m_hover)
    {
        return;
    }
    if (m_hover != None)
    {
        Invalidate(RowRectangle(m_hover));
    }
    m_hover = row;
    if (m_hover != None)
    {
        Invalidate(RowRectangle(m_hover));
    }
}

bool ListView::OnPointer(const PointerEvent& event)
{
    if (event.kind == PointerKind::Enter || event.kind == PointerKind::Move)
    {
        SetHover(RowUnder(event.position));
        return false;
    }
    if (event.kind == PointerKind::Leave)
    {
        SetHover(None);
        return false;
    }
    if (event.kind == PointerKind::Release && event.button == Button::Left && m_armed != None)
    {
        const size_t armed = m_armed;
        m_armed = None;
        if (TrailingUnder(event.position) == armed)
        {
            PressTrailing(armed);
        }
        return true;
    }
    if (event.kind != PointerKind::Press || event.button != Button::Left)
    {
        return false;
    }
    EndSearch();
    const size_t row = RowUnder(event.position);
    m_armed = TrailingUnder(event.position);
    if (row == None || m_armed != None)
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
    const Text::Style style = TextStyle(TypeRole::Body);
    const Rectangle box{0, 0, bounds.width, bounds.height};
    canvas.FillRoundedRectangle(box, Px(RadiusSmall), theme.sunken);
    const Rectangle clip = canvas.Clip();
    // The clip is in the surface's coordinates.
    const int64_t clip_top = int64_t{clip.y} - canvas.OriginY();
    const int64_t clip_bottom = clip_top + clip.height;
    if (!m_items.empty() && clip_bottom > Px(Inset))
    {
        const int64_t first = std::max<int64_t>(0, (clip_top - Px(Inset)) / Px(RowHeight));
        const int64_t last = std::min<int64_t>(static_cast<int64_t>(m_items.size()) - 1,
                                               (clip_bottom - 1 - Px(Inset)) / Px(RowHeight));
        const int32_t line = FontSetOf(style).LineHeight();
        for (int64_t index = first; index <= last; ++index)
        {
            const Item& item = m_items[static_cast<size_t>(index)];
            const bool selected =
                static_cast<size_t>(index) == m_selected || static_cast<size_t>(index) == m_hover;
            const Rectangle row = RowRectangle(static_cast<size_t>(index));
            if (selected)
            {
                canvas.FillRoundedRectangle(row, Px(RadiusSmall), theme.accent);
            }
            const Graphics::Color color = selected    ? theme.on_accent
                                          : item.tone ? ToneColor(theme, *item.tone)
                                                      : theme.text;
            int32_t left = row.x + Px(RowPaddingX);
            if (item.glyph)
            {
                DrawGlyph(canvas, *item.glyph,
                          {left, row.y + (Px(RowHeight) - Px(GlyphSize)) / 2, Px(GlyphSize),
                           Px(GlyphSize)},
                          color);
                left += Px(GlyphSize) + Px(GlyphGap);
            }
            int32_t right = row.x + row.width - Px(RowPaddingX);
            if (item.trailing)
            {
                right -= Px(GlyphSize);
                DrawGlyph(canvas, *item.trailing,
                          {right, row.y + (Px(RowHeight) - Px(GlyphSize)) / 2, Px(GlyphSize),
                           Px(GlyphSize)},
                          color);
                right -= Px(GlyphGap);
            }
            const int32_t width = std::max(0, right - left);
            canvas.DrawLayout(m_cache.Line(item.text, style, width),
                              {left, row.y + (Px(RowHeight) - line) / 2, width, line}, color);
            if (static_cast<size_t>(index) == m_drop_target)
            {
                canvas.StrokeRoundedRectangle(row, Px(RadiusSmall), Px(2), theme.accent);
            }
        }
    }
    canvas.StrokeRoundedRectangle(box, Px(RadiusSmall), BorderWidth(theme), theme.line);
}

} // namespace FeatherOS::UI
