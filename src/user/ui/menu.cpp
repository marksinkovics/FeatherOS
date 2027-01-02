#include "menu.h"

#include "art.h"
#include "fade.h"
#include "fonts.h"
#include "semantic.h"

#include <algorithm>

namespace FeatherOS::UI
{

namespace
{

constexpr uint16_t KeyHome = 102;
constexpr uint16_t KeyUp = 103;
constexpr uint16_t KeyEnd = 107;
constexpr uint16_t KeyDown = 108;
constexpr uint16_t KeyKeypadEnter = 96;

} // namespace

MenuItem& MenuModel::AddItem(std::string_view text, std::function<void()> action)
{
    MenuItem item;
    item.text = text;
    item.action = std::move(action);
    m_items.push_back(std::move(item));
    return m_items.back();
}

MenuItem& MenuModel::AddCheckItem(std::string_view text, bool checked, std::function<void()> action)
{
    MenuItem& item = AddItem(text, std::move(action));
    item.check = true;
    item.checked = checked;
    return item;
}

MenuModel& MenuModel::AddSubmenu(std::string_view text)
{
    MenuItem& item = AddItem(text);
    item.submenu = std::make_shared<MenuModel>();
    return *item.submenu;
}

void MenuModel::AddSeparator()
{
    MenuItem item;
    item.kind = MenuItem::Kind::Separator;
    m_items.push_back(std::move(item));
}

void MenuModel::AddHeader(std::string_view text)
{
    MenuItem item;
    item.kind = MenuItem::Kind::Header;
    item.text = text;
    m_items.push_back(std::move(item));
}

void MenuModel::Clear()
{
    m_items.clear();
}

size_t MenuModel::Count() const
{
    return m_items.size();
}

const MenuItem& MenuModel::At(size_t index) const
{
    return m_items.at(index);
}

MenuItem& MenuModel::At(size_t index)
{
    return m_items.at(index);
}

bool MenuModel::HasChecks() const
{
    return std::any_of(m_items.begin(), m_items.end(),
                       [](const MenuItem& item) { return item.check; });
}

void MenuModel::SetOnEdge(std::function<void(bool)> callback)
{
    m_on_edge = std::move(callback);
}

const std::function<void(bool)>& MenuModel::OnEdge() const
{
    return m_on_edge;
}

void MenuModel::SetMinimumWidth(int32_t pixels)
{
    m_minimum_width = std::max(pixels, 0);
}

int32_t MenuModel::MinimumWidth() const
{
    return m_minimum_width;
}

Menu::Menu(MenuModel model)
    : m_model(std::move(model)), m_maximum_height(0), m_width(MinimumWidth),
      m_content_height(2 * Inset), m_scroll(0), m_active(None), m_active_by_pointer(false),
      m_press(None)
{
    SetRole(Role::Menu);
    Layout();
}

const MenuModel& Menu::Model() const
{
    return m_model;
}

void Menu::SetMaximumHeight(int32_t height)
{
    m_maximum_height = std::max(height, 0);
    InvalidateLayout();
}

void Menu::SetOnChosen(std::function<void(size_t)> callback)
{
    m_on_chosen = std::move(callback);
}

void Menu::SetOnSubmenu(std::function<void(size_t)> callback)
{
    m_on_submenu = std::move(callback);
}

void Menu::SetOnPointerRow(std::function<void()> callback)
{
    m_on_pointer_row = std::move(callback);
}

bool Menu::HasSubmenu(size_t index) const
{
    return Selectable(index) && m_model.At(index).submenu != nullptr &&
           m_model.At(index).submenu->Count() > 0;
}

void Menu::Layout()
{
    const Graphics::Font& font = FontOf(TypeRole::Body, TextScale());
    const Graphics::Font& mono = FontOf(TypeRole::Mono, TextScale());
    const int32_t line = font.LineHeight();
    const bool checks = m_model.HasChecks();
    int64_t widest = 0;
    int64_t top = 0;
    m_rows.clear();
    for (size_t index = 0; index < m_model.Count(); ++index)
    {
        const MenuItem& item = m_model.At(index);
        int32_t height = Px(RowHeight);
        int64_t width = 0;
        switch (item.kind)
        {
        case MenuItem::Kind::Separator:
            height = Px(SeparatorHeight);
            break;
        case MenuItem::Kind::Header:
            height = Px(HeaderTop) + line + Px(HeaderBottom);
            width = 2 * Px(RowPaddingX) + font.MeasureText(item.text.c_str());
            break;
        case MenuItem::Kind::Item:
            width = 2 * Px(RowPaddingX) + font.MeasureText(item.text.c_str());
            if (checks)
            {
                width += Px(CheckSize) + Px(RowGap);
            }
            if (item.glyph)
            {
                width += Px(GlyphSize) + Px(RowGap);
            }
            if (!item.shortcut.empty())
            {
                width += Px(ShortcutGap) + mono.MeasureText(item.shortcut.c_str());
            }
            if (item.submenu)
            {
                width += Px(ShortcutGap) + Px(ChevronSize);
            }
            break;
        }
        m_rows.push_back({static_cast<int32_t>(top), height});
        top += height;
        widest = std::max(widest, width);
    }
    const int32_t minimum = m_model.MinimumWidth() > 0 ? m_model.MinimumWidth() : Px(MinimumWidth);
    m_width = Saturate(std::max<int64_t>(minimum, 2 * int64_t{Px(Inset)} + widest));
    m_content_height = Saturate(top + 2 * int64_t{Px(Inset)});
    m_scroll = std::clamp(m_scroll, 0, MaximumScroll());
}

void Menu::SetOnPressed(std::function<void()> callback)
{
    m_on_pressed = std::move(callback);
}

Size Menu::Measure(int32_t)
{
    Layout();
    const int32_t height =
        m_maximum_height > 0 ? std::min(m_content_height, std::max(m_maximum_height, 2 * Px(Inset)))
                             : m_content_height;
    return {m_width, height};
}

int32_t Menu::MaximumScroll() const
{
    return std::max(0, m_content_height - Bounds().height);
}

int32_t Menu::Scroll() const
{
    return m_scroll;
}

void Menu::SetScroll(int64_t scroll)
{
    const int32_t clamped = static_cast<int32_t>(std::clamp<int64_t>(scroll, 0, MaximumScroll()));
    if (clamped != m_scroll)
    {
        m_scroll = clamped;
        Invalidate();
    }
}

Rectangle Menu::RowRectangle(size_t index) const
{
    if (index >= m_rows.size())
    {
        return {0, 0, 0, 0};
    }
    const Row& row = m_rows[index];
    return {Px(Inset), Px(Inset) + row.top - m_scroll, std::max(0, Bounds().width - 2 * Px(Inset)),
            row.height};
}

size_t Menu::RowAt(Point position) const
{
    const Rectangle bounds = Bounds();
    if (position.x < Px(Inset) || position.x >= bounds.width - Px(Inset) ||
        position.y < Px(Inset) || position.y >= bounds.height - Px(Inset))
    {
        return None;
    }
    const int64_t y = int64_t{position.y} - Px(Inset) + m_scroll;
    for (size_t index = 0; index < m_rows.size(); ++index)
    {
        if (y >= m_rows[index].top && y < int64_t{m_rows[index].top} + m_rows[index].height)
        {
            return index;
        }
    }
    return None;
}

bool Menu::Selectable(size_t index) const
{
    return index < m_model.Count() && m_model.At(index).kind == MenuItem::Kind::Item &&
           m_model.At(index).enabled;
}

size_t Menu::ActiveRow() const
{
    return m_active;
}

void Menu::Reveal(size_t index)
{
    if (index >= m_rows.size())
    {
        return;
    }
    const int32_t viewport = Bounds().height - 2 * Px(Inset);
    const Row& row = m_rows[index];
    if (row.top < m_scroll)
    {
        SetScroll(row.top);
    }
    else if (int64_t{row.top} + row.height > int64_t{m_scroll} + viewport)
    {
        SetScroll(int64_t{row.top} + row.height - viewport);
    }
}

void Menu::SetActive(size_t index)
{
    const size_t next = Selectable(index) ? index : None;
    m_active_by_pointer = false;
    if (next == m_active)
    {
        if (next != None)
        {
            Reveal(next);
        }
        return;
    }
    const size_t previous = m_active;
    m_active = next;
    if (previous != None)
    {
        Invalidate(RowRectangle(previous));
    }
    if (next != None)
    {
        // A scroll damages the whole menu; the row's own rectangle is then stale.
        const int32_t scrolled = m_scroll;
        Reveal(next);
        if (scrolled == m_scroll)
        {
            Invalidate(RowRectangle(next));
        }
    }
}

void Menu::MoveNext()
{
    const size_t count = m_model.Count();
    for (size_t step = 1; step <= count; ++step)
    {
        const size_t index = m_active == None ? step - 1 : (m_active + step) % count;
        if (Selectable(index))
        {
            SetActive(index);
            return;
        }
    }
}

void Menu::MovePrevious()
{
    const size_t count = m_model.Count();
    for (size_t step = 1; step <= count; ++step)
    {
        const size_t index = m_active == None ? count - step : (m_active + count - step) % count;
        if (Selectable(index))
        {
            SetActive(index);
            return;
        }
    }
}

void Menu::MoveFirst()
{
    for (size_t index = 0; index < m_model.Count(); ++index)
    {
        if (Selectable(index))
        {
            SetActive(index);
            return;
        }
    }
}

void Menu::MoveLast()
{
    for (size_t index = m_model.Count(); index-- > 0;)
    {
        if (Selectable(index))
        {
            SetActive(index);
            return;
        }
    }
}

void Menu::Choose(size_t index)
{
    if (!Selectable(index))
    {
        return;
    }
    const std::function<void(size_t)>& target =
        m_model.At(index).submenu ? m_on_submenu : m_on_chosen;
    if (target)
    {
        const std::function<void(size_t)> callback = target;
        callback(index);
    }
}

bool Menu::ChooseActive()
{
    if (m_active == None)
    {
        return false;
    }
    Choose(m_active);
    return true;
}

bool Menu::OnKey(const KeyEvent& event)
{
    const uint8_t blockers = Mask(Modifier::Control) | Mask(Modifier::Alt) | Mask(Modifier::Super);
    if ((event.modifiers & blockers) != 0 || event.action == KeyAction::Release)
    {
        return false;
    }
    switch (event.code)
    {
    case KeyDown:
        MoveNext();
        return true;
    case KeyUp:
        MovePrevious();
        return true;
    case KeyHome:
        MoveFirst();
        return true;
    case KeyEnd:
        MoveLast();
        return true;
    case KeyEnter:
    case KeyKeypadEnter:
    case KeySpace:
        // A held key chooses nothing more.
        if (event.action == KeyAction::Press)
        {
            ChooseActive();
        }
        return true;
    default:
        return false;
    }
}

bool Menu::StateAffectsPaint() const
{
    return false;
}

bool Menu::OnPointer(const PointerEvent& event)
{
    switch (event.kind)
    {
    case PointerKind::Enter:
    case PointerKind::Move:
    {
        const size_t row = RowAt(event.position);
        const size_t next = Selectable(row) ? row : None;
        const bool changed = next != m_active;
        if (changed)
        {
            SetActive(next);
        }
        m_active_by_pointer = true;
        if (changed && m_on_pointer_row)
        {
            m_on_pointer_row();
        }
        return true;
    }
    case PointerKind::Leave:
        if (m_active_by_pointer && m_press == None)
        {
            SetActive(None);
        }
        return true;
    case PointerKind::Press:
    {
        m_press = None;
        if (event.button == Button::Left)
        {
            const size_t row = RowAt(event.position);
            if (Selectable(row))
            {
                m_press = row;
                SetActive(row);
                m_active_by_pointer = true;
            }
        }
        return true;
    }
    case PointerKind::Release:
    {
        const size_t pressed = m_press;
        m_press = None;
        if (event.button == Button::Left && pressed != None && RowAt(event.position) == pressed)
        {
            Choose(pressed);
        }
        return true;
    }
    case PointerKind::Scroll:
        SetScroll(int64_t{m_scroll} + int64_t{event.scroll_y} * Px(WheelStep));
        if (m_on_pointer_row)
        {
            m_on_pointer_row();
        }
        return true;
    case PointerKind::Cancel:
        m_press = None;
        return true;
    }
    return false;
}

void Menu::PaintRow(Graphics::Canvas& canvas, const Theme& theme, size_t index, bool active)
{
    const MenuItem& item = m_model.At(index);
    const Rectangle row = RowRectangle(index);
    const Graphics::Font& font = FontOf(TypeRole::Body, TextScale());
    const int32_t line = font.LineHeight();
    if (item.kind == MenuItem::Kind::Separator)
    {
        canvas.FillRectangle(
            {row.x + Px(6), row.y + Px(4), std::max(0, row.width - 2 * Px(6)), Px(1)}, theme.line);
        return;
    }
    if (item.kind == MenuItem::Kind::Header)
    {
        canvas.DrawTextEllipsis(font,
                                {row.x + Px(RowPaddingX), row.y + Px(HeaderTop),
                                 std::max(0, row.width - 2 * Px(RowPaddingX)), line},
                                item.text.c_str(), theme.muted);
        return;
    }
    const bool disabled = !item.enabled;
    const auto paint = [&](Graphics::Canvas& target)
    {
        if (active)
        {
            target.FillRoundedRectangle(row, Px(RadiusSmall), theme.accent);
        }
        const Graphics::Color color =
            active ? theme.on_accent : (disabled ? theme.muted : theme.text);
        int32_t left = row.x + Px(RowPaddingX);
        if (m_model.HasChecks())
        {
            if (item.checked)
            {
                DrawGlyph(target, GlyphId::Check,
                          {left, row.y + (Px(RowHeight) - Px(CheckSize)) / 2, Px(CheckSize),
                           Px(CheckSize)},
                          color);
            }
            left += Px(CheckSize) + Px(RowGap);
        }
        if (item.glyph)
        {
            DrawGlyph(
                target, *item.glyph,
                {left, row.y + (Px(RowHeight) - Px(GlyphSize)) / 2, Px(GlyphSize), Px(GlyphSize)},
                color);
            left += Px(GlyphSize) + Px(RowGap);
        }
        int32_t right = row.x + row.width - Px(RowPaddingX);
        if (item.submenu)
        {
            const int32_t half = Px(ChevronSize) / 2;
            const int32_t tip = right - Px(2);
            const int32_t middle = row.y + row.height / 2;
            for (int32_t step = -half; step <= half; ++step)
            {
                const int32_t x = tip - (step < 0 ? -step : step);
                target.FillRectangle({x - Px(1), middle + step, Px(2), 1},
                                     active ? theme.on_accent : theme.muted);
            }
            right -= Px(ChevronSize) + Px(ShortcutGap);
        }
        if (!item.shortcut.empty())
        {
            const Graphics::Font& mono = FontOf(TypeRole::Mono, TextScale());
            const int32_t width = mono.MeasureText(item.shortcut.c_str());
            target.DrawText(mono, right - width, row.y + (Px(RowHeight) - mono.LineHeight()) / 2,
                            item.shortcut.c_str(), active ? theme.on_accent : theme.muted);
            right -= width + Px(ShortcutGap);
        }
        target.DrawTextEllipsis(
            font, {left, row.y + (Px(RowHeight) - line) / 2, std::max(0, right - left), line},
            item.text.c_str(), color);
    };
    if (disabled)
    {
        PaintFaded(canvas, row, DisabledRowOpacity, paint);
    }
    else
    {
        paint(canvas);
    }
}

void Menu::Paint(Graphics::Canvas& canvas, const PaintContext& context)
{
    const Theme& theme = context.theme;
    const Rectangle bounds = Bounds();
    const Rectangle box{0, 0, bounds.width, bounds.height};
    canvas.FillRoundedRectangle(box, Px(RadiusMedium), theme.raised);
    canvas.StrokeRoundedRectangle(box, Px(RadiusMedium), Widget::BorderWidth(theme), theme.line);
    // The rows scroll between the padding's edges, away from the rounded corners.
    canvas.ClipTo({0, Px(Inset), bounds.width, std::max(0, bounds.height - 2 * Px(Inset))});
    const Rectangle clip = canvas.Clip();
    const int64_t clip_top = int64_t{clip.y} - canvas.OriginY();
    const int64_t clip_bottom = clip_top + clip.height;
    for (size_t index = 0; index < m_rows.size(); ++index)
    {
        const Rectangle row = RowRectangle(index);
        if (int64_t{row.y} + row.height <= clip_top || row.y >= clip_bottom)
        {
            continue;
        }
        PaintRow(canvas, theme, index, index == m_active);
    }
}

bool Menu::Describe(uint32_t sub, SemanticNode* node) const
{
    if (sub == 0)
    {
        if (!Widget::Describe(0, node))
        {
            return false;
        }
        node->set_size = static_cast<uint32_t>(m_model.Count());
        return true;
    }
    if (sub > m_model.Count())
    {
        return false;
    }
    const size_t index = sub - 1;
    const MenuItem& item = m_model.At(index);
    Role role = Role::MenuItem;
    switch (item.kind)
    {
    case MenuItem::Kind::Separator:
        role = Role::Separator;
        break;
    case MenuItem::Kind::Header:
        role = Role::Heading;
        break;
    case MenuItem::Kind::Item:
        break;
    }
    DescribeItem(node, sub, {Id(), 0}, role, item.text, RowRectangle(index),
                 Selectable(index) ? Mask(Action::Press) : 0);
    node->shortcut = item.shortcut;
    node->set_size = static_cast<uint32_t>(m_model.Count());
    node->set_index = sub;
    if (!item.enabled)
    {
        node->states &= ~Mask(State::Enabled);
    }
    if (item.submenu)
    {
        node->states |= Mask(State::HasPopup);
    }
    if (item.kind == MenuItem::Kind::Item)
    {
        node->states |= (index == m_active ? Mask(State::Selected) : 0) |
                        (item.check && item.checked ? Mask(State::Checked) : 0);
    }
    return true;
}

size_t Menu::SemanticChildren(uint32_t sub, size_t first, NodeId* out, size_t capacity,
                              size_t* total) const
{
    std::vector<NodeId> nodes;
    if (sub == 0)
    {
        for (size_t index = 1; index <= m_model.Count(); ++index)
        {
            nodes.push_back({Id(), static_cast<uint32_t>(index)});
        }
    }
    return SliceNodes(nodes, first, out, capacity, total);
}

bool Menu::Perform(uint32_t sub, Action action, int32_t value, std::string_view text)
{
    if (sub != 0 && sub <= m_model.Count() && action == Action::Press && Active() &&
        Selectable(sub - 1))
    {
        Choose(sub - 1);
        if (m_on_pressed)
        {
            m_on_pressed();
        }
        return true;
    }
    if (sub == 0 || sub > m_model.Count() || action != Action::Reveal)
    {
        return Widget::Perform(sub, action, value, text);
    }
    Reveal(sub - 1);
    return true;
}

} // namespace FeatherOS::UI
