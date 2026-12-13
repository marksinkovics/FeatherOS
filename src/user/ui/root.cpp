#include "root.h"

#include <algorithm>

namespace FeatherOS::UI
{

namespace
{

constexpr int64_t TranslateStep = int64_t{1} << 30;

Size ClampSize(Size size)
{
    return {std::clamp(size.width, 0, Graphics::MaximumDimension),
            std::clamp(size.height, 0, Graphics::MaximumDimension)};
}

// A canvas keeps its origin in 64 bits but takes 32-bit steps.
void TranslateBy(Graphics::Canvas& canvas, int64_t dx, int64_t dy)
{
    while (dx != 0 || dy != 0)
    {
        const int64_t step_x = std::clamp(dx, -TranslateStep, TranslateStep);
        const int64_t step_y = std::clamp(dy, -TranslateStep, TranslateStep);
        canvas.Translate(static_cast<int32_t>(step_x), static_cast<int32_t>(step_y));
        dx -= step_x;
        dy -= step_y;
    }
}

// A fresh canvas per widget (design D8): Save would stop at Canvas::MaximumDepth and drop the
// clip of a deeper widget.
void PaintOwn(Widget& widget, Graphics::Surface& surface, int64_t left, int64_t top, int64_t right,
              int64_t bottom, int64_t origin_x, int64_t origin_y, const PaintContext& context)
{
    Graphics::Canvas canvas(surface);
    canvas.ClipTo({static_cast<int32_t>(left), static_cast<int32_t>(top),
                   static_cast<int32_t>(right - left), static_cast<int32_t>(bottom - top)});
    TranslateBy(canvas, origin_x, origin_y);
    widget.Paint(canvas, context);
}

// The point is in the coordinates the bounds are in (the parent's, for HitBounds).
bool HoldsPoint(const Rectangle& bounds, int64_t x, int64_t y)
{
    return x >= bounds.x && y >= bounds.y && x < int64_t{bounds.x} + bounds.width &&
           y < int64_t{bounds.y} + bounds.height;
}

} // namespace

Root::Root(Size size)
    : m_size(ClampSize(size)), m_theme(BaseTheme(ThemeId::Dusk)), m_layout_pending(true), m_busy(0),
      m_structure(0), m_observer(nullptr), m_settle_pending(false), m_abort(false),
      m_reduce_motion(false), m_transparent(false), m_capture(nullptr), m_inside(false),
      m_position{0, 0}, m_buttons(0), m_modifiers(0), m_ring(nullptr), m_ring_shown(false),
      m_ring_rectangle{0, 0, 0, 0}
{
    m_damage.Add({0, 0, m_size.width, m_size.height});
}

Root::~Root() = default;

Root::Pass::Pass(Root& root) : m_root(root)
{
    m_root.BeginPass();
}

Root::Pass::~Pass()
{
    m_root.EndPass();
}

void Root::SetObserver(Observer* observer)
{
    m_observer = observer;
}

Widget& Root::SetContent(std::unique_ptr<Widget> content)
{
    Widget& added = *content;
    if (m_content != nullptr)
    {
        NoteRemoval(*m_content);
    }
    std::unique_ptr<Widget> old = std::move(m_content);
    if (old != nullptr)
    {
        old->m_root = nullptr;
    }
    m_content = std::move(content);
    m_content->m_root = this;
    ++m_structure;
    if (old != nullptr && Busy())
    {
        Bury(std::move(old));
    }
    InvalidateAll();
    RequestLayout();
    RequestSettle();
    return added;
}

Widget& Root::AddLayer(std::unique_ptr<Widget> layer, const LayerOptions& options)
{
    Widget& added = *layer;
    added.m_root = this;
    m_layers.push_back({std::move(layer), options});
    ++m_structure;
    InvalidateAll();
    RequestLayout();
    m_settle_pending = true;
    return added;
}

std::unique_ptr<Widget> Root::RemoveLayer(Widget& layer)
{
    const auto found = std::find_if(m_layers.begin(), m_layers.end(), [&layer](const Layer& entry)
                                    { return entry.widget.get() == &layer; });
    if (found == m_layers.end())
    {
        return nullptr;
    }
    NoteRemoval(layer);
    std::unique_ptr<Widget> removed = std::move(found->widget);
    m_layers.erase(found);
    removed->m_root = nullptr;
    ++m_structure;
    InvalidateAll();
    RequestLayout();
    if (Busy())
    {
        Bury(std::move(removed));
        return nullptr;
    }
    RequestSettle();
    return removed;
}

size_t Root::LayerCount() const
{
    return m_layers.size();
}

Widget* Root::LayerAt(size_t index) const
{
    return index < m_layers.size() ? m_layers[index].widget.get() : nullptr;
}

const LayerOptions& Root::LayerOptionsAt(size_t index) const
{
    return m_layers[index].options;
}

Widget* Root::LayerOf(const Widget& widget) const
{
    const Widget* top = &widget;
    while (top->m_parent != nullptr)
    {
        top = top->m_parent;
    }
    for (const Layer& layer : m_layers)
    {
        if (layer.widget.get() == top)
        {
            return layer.widget.get();
        }
    }
    return nullptr;
}

Widget* Root::Content() const
{
    return m_content.get();
}

Size Root::GetSize() const
{
    return m_size;
}

void Root::Resize(Size size)
{
    m_size = ClampSize(size);
    InvalidateAll();
    RequestLayout();
}

const Theme& Root::GetTheme() const
{
    return m_theme;
}

void Root::SetTheme(const Theme& theme)
{
    m_theme = theme;
    InvalidateAll();
}

void Root::InvalidateAll()
{
    AddDamage(0, 0, m_size.width, m_size.height);
}

bool Root::NeedsLayout() const
{
    return m_layout_pending;
}

bool Root::HasDamage() const
{
    return !m_damage.Empty();
}

const Graphics::Region& Root::Damage() const
{
    return m_damage;
}

void Root::SetPendingListener(std::function<void()> listener)
{
    m_listener = std::move(listener);
}

void Root::AddDamage(int64_t left, int64_t top, int64_t right, int64_t bottom)
{
    left = std::max<int64_t>(left, 0);
    top = std::max<int64_t>(top, 0);
    right = std::min<int64_t>(right, m_size.width);
    bottom = std::min<int64_t>(bottom, m_size.height);
    if (left >= right || top >= bottom)
    {
        return;
    }
    m_damage.Add({static_cast<int32_t>(left), static_cast<int32_t>(top),
                  static_cast<int32_t>(right - left), static_cast<int32_t>(bottom - top)});
    if (m_damage.RectangleCount() > MaximumDamageRectangles)
    {
        m_damage = Graphics::Region(m_damage.Bounds());
    }
    Notify();
}

void Root::RequestLayout()
{
    m_layout_pending = true;
    Notify();
}

void Root::Notify()
{
    if (m_listener)
    {
        m_listener();
    }
}

void Root::NoteStructureChange()
{
    ++m_structure;
    m_settle_pending = true;
}

// Called before `subtree` leaves the tree, while its ancestry is still readable.
void Root::NoteRemoval(Widget& subtree)
{
    if (m_drop != nullptr && m_drop->Within(subtree))
    {
        m_drop = nullptr;
    }
    std::erase_if(m_hover,
                  [&subtree](Widget* widget)
                  {
                      if (!widget->Within(subtree))
                      {
                          return false;
                      }
                      widget->m_hovered = false;
                      return true;
                  });
    if (m_capture != nullptr && m_capture->Within(subtree))
    {
        m_capture->m_pressed = false;
        m_capture = nullptr;
    }
    if (m_observer != nullptr)
    {
        m_observer->OnRemoved(subtree);
    }
    m_settle_pending = true;
}

void Root::RequestSettle()
{
    m_settle_pending = true;
    if (!Busy())
    {
        BeginPass();
        EndPass();
    }
}

bool Root::Busy() const
{
    return m_busy > 0;
}

void Root::Bury(std::unique_ptr<Widget> widget)
{
    m_buried.push_back(std::move(widget));
}

void Root::BeginPass()
{
    ++m_busy;
}

void Root::EndPass()
{
    if (m_busy == 1)
    {
        for (int round = 0; round < MaximumSettleRounds && m_settle_pending; ++round)
        {
            m_settle_pending = false;
            SettleCapture();
            RefreshHover();
            if (m_observer != nullptr)
            {
                m_observer->OnSettle();
            }
        }
        m_settle_pending = false;
        m_abort = false;
    }
    if (--m_busy == 0)
    {
        std::vector<std::unique_ptr<Widget>> buried = std::move(m_buried);
        m_buried.clear();
    }
}

bool Root::Attached(const Widget& widget) const
{
    const Widget* top = &widget;
    while (top->m_parent != nullptr)
    {
        top = top->m_parent;
    }
    if (top == m_content.get())
    {
        return true;
    }
    return std::any_of(m_layers.begin(), m_layers.end(),
                       [top](const Layer& layer) { return layer.widget.get() == top; });
}

void Root::SetTransparent(bool transparent)
{
    if (m_transparent != transparent)
    {
        m_transparent = transparent;
        InvalidateAll();
    }
}

bool Root::ReduceMotion() const
{
    return m_reduce_motion;
}

void Root::SetReduceMotion(bool reduce)
{
    m_reduce_motion = reduce;
}

int32_t Root::TextScale() const
{
    return m_text_scale;
}

void Root::SetTextScale(int32_t scale)
{
    scale = scale > 0 ? scale : 1000;
    if (scale != m_text_scale)
    {
        m_text_scale = scale;
        InvalidateAll();
        RequestLayout();
    }
}

int32_t Root::Scale() const
{
    return m_scale;
}

void Root::SetScale(int32_t scale)
{
    scale = scale > 0 ? scale : 1000;
    if (scale != m_scale)
    {
        m_scale = scale;
        InvalidateAll();
        RequestLayout();
    }
}

int32_t Root::Px(int32_t design) const
{
    return ScalePx(design, m_scale);
}

void Root::Abort()
{
    m_abort = true;
}

void Root::Layout()
{
    if (!m_layout_pending)
    {
        return;
    }
    m_layout_pending = false;
    ++m_busy;
    if (m_content != nullptr)
    {
        m_content->Arrange({0, 0, m_size.width, m_size.height});
    }
    // Arranging a layer may remove another, so index and re-check.
    for (size_t index = 0; index < m_layers.size(); ++index)
    {
        m_layers[index].widget->Arrange({0, 0, m_size.width, m_size.height});
    }
    m_settle_pending = true;
    EndPass();
}

Graphics::Region Root::Paint(Graphics::Surface& surface, uint64_t now_ms)
{
    Layout();
    SyncFocusRing();
    Graphics::Region painting = std::move(m_damage);
    m_damage.Clear();
    painting.Intersect(
        {0, 0, std::min(m_size.width, surface.Width()), std::min(m_size.height, surface.Height())});
    const PaintContext context{m_theme, now_ms};
    ++m_busy;
    for (size_t index = 0; index < painting.RectangleCount(); ++index)
    {
        const Graphics::Rectangle area = painting.RectangleAt(index);
        if (m_transparent)
        {
            surface.FillRectangle(area.x, area.y, area.width, area.height, 0);
        }
        else
        {
            Graphics::Canvas canvas(surface);
            canvas.ClipTo(area);
            canvas.FillRectangle(area, m_theme.surface);
        }
        const Widget* ring_tree = nullptr;
        if (m_ring != nullptr)
        {
            ring_tree = m_ring;
            while (ring_tree->m_parent != nullptr)
            {
                ring_tree = ring_tree->m_parent;
            }
        }
        if (m_content != nullptr)
        {
            PaintLayer(*m_content, area, surface, context, ring_tree == m_content.get());
        }
        for (size_t layer = 0; layer < m_layers.size(); ++layer)
        {
            Widget* top = m_layers[layer].widget.get();
            PaintLayer(*top, area, surface, context, ring_tree == top);
        }
    }
    EndPass();
    return painting;
}

void Root::PaintLayer(Widget& top, const Graphics::Rectangle& area, Graphics::Surface& surface,
                      const PaintContext& context, bool with_ring)
{
    uint8_t opacity = 255;
    Point offset{0, 0};
    const bool moving = top.LayerTransition(context.now_ms, &opacity, &offset) &&
                        (opacity != 255 || offset.x != 0 || offset.y != 0);
    if (!moving)
    {
        PaintTree(top, area, surface, context);
        if (with_ring)
        {
            Graphics::Canvas canvas(surface);
            PaintRing(canvas, area, context);
        }
        return;
    }
    // The part of the layer that lands in `area`, painted over nothing and then laid on the
    // surface faded and moved, so the layer's pixels do not depend on how the damage is cut.
    const int64_t left = std::max<int64_t>(0, int64_t{area.x} - offset.x);
    const int64_t upper = std::max<int64_t>(0, int64_t{area.y} - offset.y);
    const int64_t right = std::min<int64_t>(m_size.width, int64_t{area.x} + area.width - offset.x);
    const int64_t lower =
        std::min<int64_t>(m_size.height, int64_t{area.y} + area.height - offset.y);
    if (opacity == 0 || left >= right || upper >= lower)
    {
        return;
    }
    const Graphics::Rectangle source{static_cast<int32_t>(left), static_cast<int32_t>(upper),
                                     static_cast<int32_t>(right - left),
                                     static_cast<int32_t>(lower - upper)};
    Graphics::Surface scratch(source.width, source.height,
                              Graphics::PixelFormat::PremultipliedArgb);
    if (!scratch.Valid())
    {
        return;
    }
    scratch.Fill(0);
    PaintWidget(top, {0, 0, source.width, source.height}, -left, -upper, scratch, context);
    if (with_ring)
    {
        Graphics::Canvas canvas(scratch);
        canvas.Translate(-source.x, -source.y);
        PaintRing(canvas, source, context);
    }
    Graphics::Canvas canvas(surface);
    canvas.ClipTo(area);
    canvas.DrawSurfaceFaded(scratch, source.x + offset.x, source.y + offset.y, opacity);
}

void Root::PaintTree(Widget& top, const Graphics::Rectangle& area, Graphics::Surface& surface,
                     const PaintContext& context)
{
    const Clip clip{area.x, area.y, static_cast<int64_t>(area.x) + area.width,
                    static_cast<int64_t>(area.y) + area.height};
    PaintWidget(top, clip, 0, 0, surface, context);
}

bool Root::RingRectangle(Graphics::Rectangle* ring, Graphics::Rectangle* clipped) const
{
    if (m_ring == nullptr || !m_ring->ShowsFocusRing() || !m_ring->Active())
    {
        return false;
    }
    std::vector<const Widget*> path;
    for (const Widget* widget = m_ring; widget != nullptr; widget = widget->m_parent)
    {
        path.push_back(widget);
    }
    Clip clip{0, 0, m_size.width, m_size.height};
    int64_t left = 0;
    int64_t top = 0;
    for (size_t index = path.size(); index-- > 0;)
    {
        const Widget* widget = path[index];
        left += widget->m_bounds.x;
        top += widget->m_bounds.y;
        if (index == 0)
        {
            break;
        }
        clip.left = std::max(clip.left, left);
        clip.top = std::max(clip.top, top);
        clip.right = std::min(clip.right, left + widget->m_bounds.width);
        clip.bottom = std::min(clip.bottom, top + widget->m_bounds.height);
    }
    const int64_t limit = int64_t{1} << 30;
    if (left < -limit || top < -limit || left > limit || top > limit ||
        m_ring->m_bounds.width > limit || m_ring->m_bounds.height > limit)
    {
        return false;
    }
    const int32_t growth = Px(RingGrowth);
    *ring = {static_cast<int32_t>(left - growth), static_cast<int32_t>(top - growth),
             m_ring->m_bounds.width + 2 * growth, m_ring->m_bounds.height + 2 * growth};
    const int64_t clip_left = std::max<int64_t>(clip.left, ring->x);
    const int64_t clip_top = std::max<int64_t>(clip.top, ring->y);
    const int64_t clip_right = std::min<int64_t>(clip.right, int64_t{ring->x} + ring->width);
    const int64_t clip_bottom = std::min<int64_t>(clip.bottom, int64_t{ring->y} + ring->height);
    if (clip_left >= clip_right || clip_top >= clip_bottom)
    {
        return false;
    }
    *clipped = {static_cast<int32_t>(clip_left), static_cast<int32_t>(clip_top),
                static_cast<int32_t>(clip_right - clip_left),
                static_cast<int32_t>(clip_bottom - clip_top)};
    return true;
}

void Root::PaintRing(Graphics::Canvas& canvas, const Graphics::Rectangle& area,
                     const PaintContext& context)
{
    Graphics::Rectangle ring;
    Graphics::Rectangle clipped;
    if (!RingRectangle(&ring, &clipped))
    {
        return;
    }
    canvas.ClipTo(area);
    canvas.ClipTo(clipped);
    canvas.StrokeRoundedRectangle(ring, m_ring->FocusRadius() + Px(RingGrowth), Px(RingWidth),
                                  context.theme.focus);
}

void Root::SetFocusRing(Widget* widget)
{
    m_ring = widget;
    SyncFocusRing();
}

void Root::SyncFocusRing()
{
    Graphics::Rectangle ring{0, 0, 0, 0};
    Graphics::Rectangle clipped{0, 0, 0, 0};
    const bool shown = RingRectangle(&ring, &clipped);
    if (shown == m_ring_shown &&
        (!shown ||
         (clipped.x == m_ring_rectangle.x && clipped.y == m_ring_rectangle.y &&
          clipped.width == m_ring_rectangle.width && clipped.height == m_ring_rectangle.height)))
    {
        return;
    }
    if (m_ring_shown)
    {
        AddDamage(m_ring_rectangle.x, m_ring_rectangle.y,
                  int64_t{m_ring_rectangle.x} + m_ring_rectangle.width,
                  int64_t{m_ring_rectangle.y} + m_ring_rectangle.height);
    }
    if (shown)
    {
        AddDamage(clipped.x, clipped.y, int64_t{clipped.x} + clipped.width,
                  int64_t{clipped.y} + clipped.height);
    }
    m_ring_shown = shown;
    m_ring_rectangle = clipped;
}

void Root::PaintWidget(Widget& widget, const Clip& parent_clip, int64_t origin_x, int64_t origin_y,
                       Graphics::Surface& surface, const PaintContext& context)
{
    if (!widget.m_visible)
    {
        return;
    }
    const int64_t left = origin_x + widget.m_bounds.x;
    const int64_t top = origin_y + widget.m_bounds.y;
    const Clip clip{std::max(parent_clip.left, left), std::max(parent_clip.top, top),
                    std::min(parent_clip.right, left + widget.m_bounds.width),
                    std::min(parent_clip.bottom, top + widget.m_bounds.height)};
    if (clip.left >= clip.right || clip.top >= clip.bottom)
    {
        return;
    }
    const uint64_t structure = m_structure;
    PaintOwn(widget, surface, clip.left, clip.top, clip.right, clip.bottom, left, top, context);
    if (structure != m_structure && !Attached(widget))
    {
        return;
    }
    for (size_t index = 0; index < widget.m_children.size(); ++index)
    {
        PaintWidget(*widget.m_children[index], clip, left, top, surface, context);
        if (structure != m_structure && !Attached(widget))
        {
            return;
        }
    }
}

Widget* Root::DeepestAt(Widget& top, int64_t x, int64_t y) const
{
    if (!top.m_visible || !top.m_enabled || !HoldsPoint(top.HitBounds(), x, y))
    {
        return nullptr;
    }
    Widget* current = &top;
    for (;;)
    {
        x -= current->m_bounds.x;
        y -= current->m_bounds.y;
        Widget* next = nullptr;
        for (size_t index = current->m_children.size(); index-- > 0;)
        {
            Widget& child = *current->m_children[index];
            if (child.m_visible && child.m_enabled && HoldsPoint(child.HitBounds(), x, y))
            {
                next = &child;
                break;
            }
        }
        if (next == nullptr)
        {
            return current;
        }
        current = next;
    }
}

std::vector<Widget*> Root::ChainOf(Widget& widget)
{
    std::vector<Widget*> chain;
    for (Widget* current = &widget; current != nullptr; current = current->m_parent)
    {
        chain.push_back(current);
    }
    return chain;
}

std::vector<Widget*> Root::HitChain(int64_t x, int64_t y) const
{
    for (size_t index = m_layers.size(); index-- > 0;)
    {
        Widget* top = m_layers[index].widget.get();
        if (!top->m_visible)
        {
            continue;
        }
        Widget* hit = DeepestAt(*top, x, y);
        if (hit != nullptr && (hit != top || m_layers[index].options.modal))
        {
            return ChainOf(*hit);
        }
        if (hit == nullptr && m_layers[index].options.modal)
        {
            return {};
        }
    }
    if (m_content != nullptr)
    {
        if (Widget* hit = DeepestAt(*m_content, x, y))
        {
            return ChainOf(*hit);
        }
    }
    return {};
}

Widget* Root::HitTest(Point position) const
{
    const std::vector<Widget*> chain = HitChain(position.x, position.y);
    return chain.empty() ? nullptr : chain.front();
}

Point Root::ToLocal(const Widget& widget, Point position)
{
    int64_t x = position.x;
    int64_t y = position.y;
    for (const Widget* current = &widget; current != nullptr; current = current->m_parent)
    {
        x -= current->m_bounds.x;
        y -= current->m_bounds.y;
    }
    return {Saturate(x), Saturate(y)};
}

void Root::StateChanged(Widget& widget)
{
    if (widget.StateAffectsPaint())
    {
        widget.Invalidate();
    }
}

bool Root::Deliver(Widget& widget, const PointerEvent& event)
{
    if (m_abort || !Attached(widget))
    {
        return false;
    }
    PointerEvent local = event;
    local.position = ToLocal(widget, event.position);
    return widget.OnPointer(local);
}

bool Root::Bubble(const std::vector<Widget*>& chain, const PointerEvent& event)
{
    for (Widget* widget : chain)
    {
        if (Deliver(*widget, event))
        {
            return true;
        }
    }
    return false;
}

void Root::SetHover(const std::vector<Widget*>& chain, const PointerEvent& event)
{
    const std::vector<Widget*> previous = m_hover;
    m_hover = chain;
    PointerEvent notice = event;
    notice.button = Button::Left;
    notice.click_count = 0;
    notice.scroll_x = notice.scroll_y = 0;
    notice.kind = PointerKind::Leave;
    for (Widget* widget : previous)
    {
        if (std::find(chain.begin(), chain.end(), widget) != chain.end())
        {
            continue;
        }
        widget->m_hovered = false;
        StateChanged(*widget);
        Deliver(*widget, notice);
    }
    notice.kind = PointerKind::Enter;
    for (size_t index = chain.size(); index-- > 0;)
    {
        Widget* widget = chain[index];
        if (std::find(previous.begin(), previous.end(), widget) != previous.end())
        {
            continue;
        }
        // An earlier handler may have removed it, which also dropped it from the chain.
        if (std::find(m_hover.begin(), m_hover.end(), widget) == m_hover.end())
        {
            continue;
        }
        widget->m_hovered = true;
        StateChanged(*widget);
        Deliver(*widget, notice);
    }
}

void Root::RefreshHover()
{
    if (!m_inside || m_capture != nullptr)
    {
        return;
    }
    PointerEvent event;
    event.position = m_position;
    event.buttons = m_buttons;
    event.modifiers = m_modifiers;
    SetHover(HitChain(m_position.x, m_position.y), event);
}

void Root::BeginCapture(Widget& widget)
{
    m_capture = &widget;
    widget.m_pressed = true;
    StateChanged(widget);
    widget.Notify(SemanticEvent::State);
}

void Root::EndCapture()
{
    Widget* captured = m_capture;
    m_capture = nullptr;
    if (captured != nullptr)
    {
        captured->m_pressed = false;
        StateChanged(*captured);
        captured->Notify(SemanticEvent::State);
    }
    m_settle_pending = true;
}

void Root::SettleCapture()
{
    if (m_capture != nullptr && !m_capture->Active())
    {
        CancelCapture();
    }
}

void Root::StartDrag(Point position)
{
    if (!m_drag_armed || m_capture == nullptr ||
        (m_buttons & static_cast<uint8_t>(Button::Left)) == 0)
    {
        return;
    }
    const int64_t dx = int64_t{position.x} - m_drag_from.x;
    const int64_t dy = int64_t{position.y} - m_drag_from.y;
    const int64_t slop = Px(4);
    if (dx * dx + dy * dy <= slop * slop)
    {
        return;
    }
    m_drag_armed = false;
    for (Widget* widget : ChainOf(*m_capture))
    {
        if (const std::optional<DragData> data = widget->DragContent(ToLocal(*widget, m_drag_from)))
        {
            if (m_observer != nullptr)
            {
                m_observer->OnDragStart(*data);
            }
            return;
        }
    }
}

uint32_t Root::DragOver(const DragInfo& info, Point position)
{
    Pass pass(*this);
    Widget* target = nullptr;
    uint32_t action = 0;
    for (Widget* widget : HitChain(position.x, position.y))
    {
        if (!Attached(*widget) || !widget->Enabled())
        {
            continue;
        }
        action = widget->OnDragOver(info, ToLocal(*widget, position)) & info.actions;
        if (action != 0)
        {
            target = widget;
            break;
        }
    }
    if (target != m_drop)
    {
        Widget* left = m_drop;
        m_drop = target;
        if (left != nullptr)
        {
            left->OnDragLeave();
        }
    }
    return action;
}

void Root::DragLeave()
{
    Pass pass(*this);
    Widget* left = m_drop;
    m_drop = nullptr;
    if (left != nullptr)
    {
        left->OnDragLeave();
    }
}

bool Root::Drop(const DropData& data, const DragInfo& info, Point position, uint32_t action)
{
    Pass pass(*this);
    const bool taken = DragOver(info, position) == action && m_drop != nullptr &&
                       m_drop->OnDrop(data, ToLocal(*m_drop, position), action);
    DragLeave();
    return taken;
}

void Root::CancelCapture()
{
    if (m_capture == nullptr)
    {
        return;
    }
    Pass pass(*this);
    Widget* captured = m_capture;
    EndCapture();
    PointerEvent event;
    event.kind = PointerKind::Cancel;
    event.position = m_position;
    event.buttons = m_buttons;
    event.modifiers = m_modifiers;
    Deliver(*captured, event);
}

Widget* Root::Captured() const
{
    return m_capture;
}

const std::vector<Widget*>& Root::HoverChain() const
{
    return m_hover;
}

bool Root::PointerInside() const
{
    return m_inside;
}

void Root::SetSemanticListener(SemanticListener listener)
{
    m_semantic_listening = static_cast<bool>(listener);
    m_semantic_listener = std::move(listener);
}

bool Root::SemanticListening() const
{
    return m_semantic_listening;
}

void Root::SendSemantic(const Widget& widget, SemanticEvent event, uint32_t sub)
{
    CountSemanticEvent();
    if (m_semantic_listener)
    {
        const SemanticListener listener = m_semantic_listener;
        listener(widget, event, sub);
    }
}

bool Root::DispatchPointer(const PointerEvent& event)
{
    Pass pass(*this);
    if (event.kind != PointerKind::Cancel)
    {
        // A leave carries no position of interest: the last one stays for the Cancel and Leave
        // notices.
        if (event.kind != PointerKind::Leave)
        {
            m_position = event.position;
        }
        m_buttons = event.buttons;
        m_modifiers = event.modifiers;
    }
    switch (event.kind)
    {
    case PointerKind::Enter:
        m_inside = true;
        RefreshHover();
        return false;
    case PointerKind::Leave:
        if (m_capture != nullptr && event.buttons != 0)
        {
            return false;
        }
        CancelCapture();
        m_inside = false;
        SetHover({}, event);
        return false;
    case PointerKind::Cancel:
        CancelCapture();
        return false;
    case PointerKind::Move:
    case PointerKind::Scroll:
    {
        m_inside = true;
        if (m_capture != nullptr)
        {
            SetHover(ChainOf(*m_capture), event);
            if (event.kind == PointerKind::Move)
            {
                StartDrag(event.position);
            }
            Widget* captured = m_capture;
            return captured != nullptr && Deliver(*captured, event);
        }
        const std::vector<Widget*> chain = HitChain(event.position.x, event.position.y);
        SetHover(chain, event);
        return Bubble(chain, event);
    }
    case PointerKind::Press:
    {
        m_inside = true;
        if (m_capture != nullptr)
        {
            m_drag_armed = false;
            return Deliver(*m_capture, event);
        }
        const std::vector<Widget*> chain = HitChain(event.position.x, event.position.y);
        SetHover(chain, event);
        if (chain.empty())
        {
            return false;
        }
        if (m_observer != nullptr)
        {
            m_observer->OnPress(chain);
        }
        for (Widget* widget : chain)
        {
            if (Deliver(*widget, event))
            {
                if (m_capture == nullptr && Attached(*widget))
                {
                    BeginCapture(*widget);
                    m_drag_armed = event.button == Button::Left;
                    m_drag_from = event.position;
                }
                return true;
            }
        }
        if (event.button == Button::Right && !m_abort && Attached(*chain.front()))
        {
            chain.front()->OnContextMenu(ToLocal(*chain.front(), event.position), false);
        }
        return false;
    }
    case PointerKind::Release:
    {
        Widget* captured = m_capture;
        if (captured == nullptr)
        {
            return false;
        }
        const bool handled = Deliver(*captured, event);
        if (event.buttons == 0 && m_capture == captured)
        {
            EndCapture();
        }
        return handled;
    }
    }
    return false;
}

} // namespace FeatherOS::UI
