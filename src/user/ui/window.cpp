#include "window.h"

#include "clipboard.h"
#include "keymap.h"
#include "popup_surface.h"
#include "tooltip.h"

#include <algorithm>
#include <cstdlib>
#include <functional>
#include <utility>

namespace FeatherOS::UI
{

namespace
{

constexpr int MaximumFocusDepth = 8;
// A menu leaves this much of the output's height unused (design 1.6): the bar and the margins.
constexpr int32_t MenuOutputReserve = 34;
constexpr uint16_t KeyLeft = 105;
constexpr uint16_t KeyRight = 106;
constexpr uint16_t KeyF10 = 68;
// KEY_COMPOSE, the key between the right Super and Control that opens a menu.
constexpr uint16_t KeyMenu = 127;

class ClockScope
{
public:
    ClockScope(bool& active, uint64_t& value, uint64_t now)
        : m_active(active), m_value(value), m_saved_active(active), m_saved_value(value)
    {
        m_active = true;
        m_value = now;
    }

    ~ClockScope()
    {
        m_active = m_saved_active;
        m_value = m_saved_value;
    }

    ClockScope(const ClockScope&) = delete;
    ClockScope& operator=(const ClockScope&) = delete;

private:
    bool& m_active;
    uint64_t& m_value;
    bool m_saved_active;
    uint64_t m_saved_value;
};

uint8_t WithoutCapsLock(uint8_t modifiers)
{
    return modifiers & static_cast<uint8_t>(~Mask(Modifier::CapsLock));
}

// The widgets of a subtree by address, so owners that may already be gone are never read.
std::vector<const Widget*> Members(const Widget& subtree)
{
    std::vector<const Widget*> members{&subtree};
    for (size_t index = 0; index < members.size(); ++index)
    {
        const Widget* widget = members[index];
        for (size_t child = 0; child < widget->ChildCount(); ++child)
        {
            members.push_back(widget->ChildAt(child));
        }
    }
    return members;
}

bool Contains(const std::vector<const Widget*>& members, const void* widget)
{
    return std::find(members.begin(), members.end(), static_cast<const Widget*>(widget)) !=
           members.end();
}

} // namespace

Window::Window(Host& host)
    : m_host(host), m_root(host.GetSize()), m_outstanding(false), m_in_frame(false), m_quit(false),
      m_clocked(false), m_clock(0), m_text(nullptr), m_last_shortcut(0), m_focus(nullptr),
      m_active(true), m_ring_on(false), m_keyboard_input(false), m_orphan(false),
      m_successor(nullptr), m_prefer(nullptr), m_focus_depth(0), m_menu_view(nullptr),
      m_menu_choice(Menu::None), m_menu_buttons(0), m_swallowed(0), m_tip_target(nullptr),
      m_tip_timer(0), m_tip_done(false), m_buttons(0), m_click_valid(false), m_click_time(0),
      m_click_position{0, 0}, m_click_button(Button::Left), m_click_count(0), m_shape_known(false),
      m_shape(PointerId::Arrow), m_dialogs(std::make_unique<DialogQueue>(*this)),
      m_toasts(std::make_unique<ToastStack>(*this))
{
    m_root.SetScale(host.Scale());
    m_root.SetObserver(this);
    m_root.SetPendingListener([this] { Changed(); });
    Changed();
}

Window::~Window()
{
    m_root.SetObserver(nullptr);
}

Root& Window::GetRoot()
{
    return m_root;
}

const Root& Window::GetRoot() const
{
    return m_root;
}

void Window::SetTheme(const Theme& theme)
{
    m_root.SetTheme(theme);
    SyncPopupTheme();
}

void Window::SetReduceMotion(bool reduce)
{
    m_root.SetReduceMotion(reduce);
    SyncPopupTheme();
}

bool Window::ReduceMotion() const
{
    return m_root.ReduceMotion();
}

void Window::SetTextSource(KeyTextFunction source)
{
    m_text = source;
}

void Window::SetCloseHandler(std::function<void()> handler)
{
    m_close = std::move(handler);
}

void Window::Resized()
{
    // The compositor ends popups of a window that changes size, so none outlives it here.
    CloseMenu();
    CancelTooltip();
    m_root.Resize(m_host.GetSize());
}

void Window::ShowDialog(std::string title, std::string body, std::vector<DialogButton> buttons,
                        std::function<void()> on_cancel)
{
    DismissTooltip();
    m_dialogs->Show(std::move(title), std::move(body), std::move(buttons), false,
                    std::move(on_cancel));
}

void Window::SetDialogScrim(bool shown)
{
    m_dialogs->SetScrim(shown);
}

void Window::ShowAlert(std::string title, std::string body, std::vector<DialogButton> buttons,
                       AlertType type)
{
    DismissTooltip();
    m_dialogs->Show(std::move(title), std::move(body), std::move(buttons), true, {}, type);
}

void Window::ShowContentDialog(std::string title, DialogContent content,
                               std::vector<DialogButton> buttons, std::function<void()> on_cancel)
{
    DismissTooltip();
    m_dialogs->ShowContent(std::move(title), std::move(content), std::move(buttons),
                           std::move(on_cancel));
}

void Window::ShowOpenDialog(const FileDialogOptions& options,
                            std::function<void(std::unique_ptr<Document>)> done)
{
    ShowFileDialog(*this, options, false, std::move(done));
}

void Window::ShowSaveDialog(const FileDialogOptions& options,
                            std::function<void(std::unique_ptr<Document>)> done)
{
    ShowFileDialog(*this, options, true, std::move(done));
}

void Window::ShowFolderDialog(const FileDialogOptions& options,
                              std::function<void(const std::string&)> done)
{
    UI::ShowFolderDialog(*this, options, std::move(done));
}

bool Window::DialogOpen() const
{
    return m_dialogs->Open();
}

size_t Window::DialogsWaiting() const
{
    return m_dialogs->Waiting();
}

DialogBox* Window::OpenDialog() const
{
    return m_dialogs->Current();
}

void Window::ShowToast(GlyphId glyph, const std::string& title, const std::string& body)
{
    m_toasts->Show(glyph, title, body);
}

size_t Window::ToastCount() const
{
    return m_toasts->Count();
}

ToastView* Window::ToastAt(size_t index) const
{
    return m_toasts->At(index);
}

void Window::Quit()
{
    m_quit = true;
    m_root.Abort();
}

bool Window::Quitting() const
{
    return m_quit;
}

bool Window::RequestOutstanding() const
{
    return m_outstanding;
}

void Window::Changed()
{
    if (m_in_frame || m_outstanding || m_quit)
    {
        return;
    }
    m_outstanding = true;
    m_host.RequestFrame();
}

uint64_t Window::Now()
{
    return m_clocked ? m_clock : m_host.NowMs();
}

uint64_t Window::NowMs()
{
    return Now();
}

bool Window::Frame(uint64_t now_ms)
{
    m_outstanding = false;
    if (m_quit)
    {
        return false;
    }
    ClockScope clock(m_clocked, m_clock, now_ms);
    m_in_frame = true;
    bool drawn = false;
    {
        Root::Pass pass(m_root);
        StepAnimations(now_ms);
        m_root.Layout();
        m_root.SyncFocusRing();
        if (!m_quit && m_root.HasDamage())
        {
            Graphics::Surface* surface = m_host.BeginFrame();
            if (surface == nullptr)
            {
                m_outstanding = true;
            }
            else
            {
                m_host.EndFrame(m_root.Paint(*surface, now_ms));
                drawn = true;
            }
        }
    }
    if (!m_quit && PaintPopups(now_ms))
    {
        drawn = true;
    }
    m_in_frame = false;
    if (!m_quit && !m_outstanding &&
        (m_root.HasDamage() || m_root.NeedsLayout() || !m_animating.empty() || PopupsPending()))
    {
        Changed();
    }
    return drawn;
}

void Window::StepAnimations(uint64_t now_ms)
{
    std::vector<Widget*> running = std::move(m_animating);
    m_animating.clear();
    for (Widget* widget : running)
    {
        if (m_quit)
        {
            return;
        }
        if (!m_root.Attached(*widget))
        {
            continue;
        }
        const bool more = widget->OnAnimate(now_ms);
        if (more && m_root.Attached(*widget) &&
            std::find(m_animating.begin(), m_animating.end(), widget) == m_animating.end())
        {
            m_animating.push_back(widget);
        }
    }
}

void Window::OnAnimate(Widget& widget)
{
    if (std::find(m_animating.begin(), m_animating.end(), &widget) == m_animating.end())
    {
        m_animating.push_back(&widget);
    }
    Changed();
}

bool Window::Animating() const
{
    return !m_animating.empty();
}

size_t Window::Run(uint64_t now_ms)
{
    if (m_quit)
    {
        return 0;
    }
    ClockScope clock(m_clocked, m_clock, now_ms);
    Root::Pass pass(m_root);
    return m_timers.Run(now_ms);
}

bool Window::NextTimerDeadline(uint64_t* deadline_ms) const
{
    return m_timers.Next(deadline_ms);
}

uint32_t Window::AddTimer(uint32_t delay_ms, std::function<void()> callback, const Widget* owner)
{
    return m_timers.Add(
        Now(), delay_ms, 0,
        [this, callback = std::move(callback)]
        {
            if (!m_quit)
            {
                callback();
            }
        },
        owner);
}

uint32_t Window::AddRepeating(uint32_t interval_ms, std::function<void()> callback,
                              const Widget* owner)
{
    return m_timers.Add(
        Now(), interval_ms, std::max<uint32_t>(interval_ms, 1),
        [this, callback = std::move(callback)]
        {
            if (!m_quit)
            {
                callback();
            }
        },
        owner);
}

void Window::CancelTimer(uint32_t id)
{
    m_timers.Cancel(id);
}

uint32_t Window::AddShortcut(uint16_t code, uint8_t modifiers, std::function<void()> callback,
                             const Widget* owner)
{
    do
    {
        ++m_last_shortcut;
    } while (m_last_shortcut == 0 ||
             std::any_of(m_shortcuts.begin(), m_shortcuts.end(),
                         [this](const Shortcut& entry) { return entry.id == m_last_shortcut; }));
    m_shortcuts.push_back(
        {m_last_shortcut, code, WithoutCapsLock(modifiers), std::move(callback), owner});
    return m_last_shortcut;
}

void Window::RemoveShortcut(uint32_t id)
{
    std::erase_if(m_shortcuts, [id](const Shortcut& entry) { return entry.id == id; });
}

Widget& Window::AddLayer(std::unique_ptr<Widget> layer, const LayerOptions& options)
{
    Widget* returns_to = m_focus;
    Widget& added = m_root.AddLayer(std::move(layer), options);
    m_returns.push_back({&added, returns_to, options.trap_focus});
    if (options.trap_focus)
    {
        Root::Pass pass(m_root);
        m_ring_on = m_keyboard_input;
        ApplyFocus(EligibleFrom(nullptr));
    }
    return added;
}

std::unique_ptr<Widget> Window::RemoveLayer(Widget& layer)
{
    const auto record =
        std::find_if(m_returns.begin(), m_returns.end(),
                     [&layer](const LayerFocus& entry) { return entry.layer == &layer; });
    bool restore = false;
    if (record != m_returns.end())
    {
        restore = m_focus == nullptr ? record->trap : m_focus->Within(layer);
        if (restore || record->trap)
        {
            m_prefer = restore ? record->returns_to : nullptr;
        }
        m_returns.erase(record);
    }
    if (restore && m_focus == nullptr)
    {
        m_orphan = true;
    }
    return m_root.RemoveLayer(layer);
}

const Widget* Window::TrapLayer() const
{
    for (size_t index = m_root.LayerCount(); index-- > 0;)
    {
        if (m_root.LayerOptionsAt(index).trap_focus && m_root.LayerAt(index)->Visible())
        {
            return m_root.LayerAt(index);
        }
    }
    return nullptr;
}

std::vector<Window::Entry> Window::Order() const
{
    std::vector<Widget*> trees;
    if (const Widget* trap = TrapLayer())
    {
        trees.push_back(const_cast<Widget*>(trap));
    }
    else
    {
        if (m_root.Content() != nullptr)
        {
            trees.push_back(m_root.Content());
        }
        for (size_t index = 0; index < m_root.LayerCount(); ++index)
        {
            trees.push_back(m_root.LayerAt(index));
        }
    }
    std::vector<Entry> order;
    std::vector<Entry> pending;
    for (Widget* tree : trees)
    {
        pending.push_back({tree, true});
        while (!pending.empty())
        {
            const Entry entry = pending.back();
            pending.pop_back();
            const bool active = entry.active && entry.widget->Visible() && entry.widget->Enabled();
            order.push_back({entry.widget, active});
            for (size_t child = entry.widget->ChildCount(); child-- > 0;)
            {
                pending.push_back({entry.widget->ChildAt(child), active});
            }
        }
    }
    return order;
}

bool Window::IsEligible(const Widget* widget) const
{
    if (widget == nullptr || !m_root.Attached(*widget) || !widget->Active() || !widget->Focusable())
    {
        return false;
    }
    const Widget* trap = TrapLayer();
    return trap == nullptr || widget->Within(*trap);
}

// The first eligible widget after `anchor` in tab order, not inside the subtree `skip`, wrapping
// round; from the start when `anchor` is null or not in the order.
Widget* Window::EligibleAfter(const Widget* anchor, const Widget* skip) const
{
    const std::vector<Entry> order = Order();
    const auto usable = [skip](const Entry& entry)
    {
        return entry.active && entry.widget->Focusable() &&
               (skip == nullptr || !entry.widget->Within(*skip));
    };
    size_t start = 0;
    size_t end = 0;
    for (size_t index = 0; index < order.size(); ++index)
    {
        if (order[index].widget == anchor)
        {
            start = index + 1;
            end = index + 1;
            break;
        }
    }
    for (size_t index = start; index < order.size(); ++index)
    {
        if (usable(order[index]))
        {
            return order[index].widget;
        }
    }
    for (size_t index = 0; index < end; ++index)
    {
        if (usable(order[index]))
        {
            return order[index].widget;
        }
    }
    return nullptr;
}

Widget* Window::EligibleFrom(Widget* start) const
{
    if (IsEligible(start))
    {
        return start;
    }
    return EligibleAfter(start, nullptr);
}

void Window::MoveFocus(bool forward)
{
    std::vector<Widget*> eligible;
    for (const Entry& entry : Order())
    {
        if (entry.active && entry.widget->Focusable())
        {
            eligible.push_back(entry.widget);
        }
    }
    if (eligible.empty())
    {
        return;
    }
    const auto found = std::find(eligible.begin(), eligible.end(), m_focus);
    size_t next = forward ? 0 : eligible.size() - 1;
    if (found != eligible.end())
    {
        const size_t index = static_cast<size_t>(found - eligible.begin());
        next = forward ? (index + 1) % eligible.size()
                       : (index + eligible.size() - 1) % eligible.size();
    }
    m_ring_on = true;
    ApplyFocus(eligible[next]);
}

void Window::SetAccessListener(AccessListener listener)
{
    if (!listener)
    {
        m_root.SetSemanticListener({});
        return;
    }
    m_root.SetSemanticListener(
        [listener = std::move(listener)](const Widget& widget, SemanticEvent event, uint32_t sub)
        { listener({widget.Id(), sub}, event); });
}

Widget* Window::Focus() const
{
    return m_focus;
}

bool Window::SetFocus(Widget* widget, FocusSource source)
{
    if (widget != nullptr && !IsEligible(widget))
    {
        return false;
    }
    Root::Pass pass(m_root);
    if (source == FocusSource::Keyboard)
    {
        m_ring_on = true;
    }
    else if (source == FocusSource::Pointer)
    {
        m_ring_on = false;
    }
    else
    {
        m_ring_on = m_keyboard_input;
    }
    ApplyFocus(widget, source != FocusSource::Pointer);
    return true;
}

bool Window::HasKeyboard() const
{
    return m_active;
}

bool Window::FocusRingShown() const
{
    return m_active && m_ring_on && m_focus != nullptr;
}

void Window::UpdateRing()
{
    m_root.SetFocusRing(FocusRingShown() ? m_focus : nullptr);
}

void Window::ApplyFocus(Widget* next, bool reveal)
{
    if (next == m_focus)
    {
        UpdateRing();
        return;
    }
    if (m_focus_depth >= MaximumFocusDepth)
    {
        return;
    }
    ++m_focus_depth;
    Widget* old = m_focus;
    m_focus = next;
    m_orphan = false;
    UpdateRing();
    if (old != nullptr)
    {
        old->m_focused = false;
        if (old->StateAffectsPaint())
        {
            old->Invalidate();
        }
        if (m_active && !m_quit && m_root.Attached(*old))
        {
            old->OnFocus(false);
        }
    }
    if (next != nullptr && m_focus == next)
    {
        next->m_focused = m_active;
        if (next->StateAffectsPaint())
        {
            next->Invalidate();
        }
        if (m_active && !m_quit)
        {
            next->OnFocus(true);
        }
        if (reveal && !m_quit && m_focus == next && m_root.Attached(*next))
        {
            const Rectangle bounds = next->Bounds();
            const int32_t growth = next->Px(Root::RingGrowth);
            next->Reveal({-growth, -growth, Saturate(int64_t{bounds.width} + int64_t{2} * growth),
                          Saturate(int64_t{bounds.height} + int64_t{2} * growth)});
        }
    }
    if (m_root.SemanticListening())
    {
        if (old != nullptr && m_root.Attached(*old))
        {
            old->Notify(SemanticEvent::State);
        }
        if (next != nullptr && m_focus == next && m_root.Attached(*next))
        {
            next->Notify(SemanticEvent::State);
            next->Notify(SemanticEvent::Focus);
        }
    }
    --m_focus_depth;
    if (m_focus_depth == 0)
    {
        UpdateTextInput();
    }
}

void Window::RepairFocus()
{
    Widget* target = nullptr;
    if (m_orphan)
    {
        target = IsEligible(m_prefer) ? m_prefer : EligibleFrom(m_successor);
    }
    else
    {
        target = EligibleAfter(m_focus, m_focus);
    }
    m_orphan = false;
    m_successor = nullptr;
    m_prefer = nullptr;
    m_ring_on = m_keyboard_input;
    ApplyFocus(target);
}

void Window::OnRemoved(Widget& subtree)
{
    if (m_tip_target != nullptr && m_tip_target->Within(subtree))
    {
        CancelTooltip();
    }
    if (m_focus != nullptr && m_focus->Within(subtree))
    {
        m_successor = EligibleAfter(&subtree, &subtree);
        m_focus->m_focused = false;
        m_focus = nullptr;
        m_orphan = true;
        UpdateRing();
    }
    else if (m_orphan && m_successor != nullptr && m_successor->Within(subtree))
    {
        m_successor = EligibleAfter(&subtree, &subtree);
    }
    if (m_prefer != nullptr && m_prefer->Within(subtree))
    {
        m_prefer = nullptr;
    }
    std::erase_if(m_returns,
                  [&subtree](LayerFocus& entry)
                  {
                      if (entry.returns_to != nullptr && entry.returns_to->Within(subtree))
                      {
                          entry.returns_to = nullptr;
                      }
                      return entry.layer == &subtree;
                  });
    std::erase_if(m_animating, [&subtree](Widget* widget) { return widget->Within(subtree); });
    std::erase_if(m_held, [&subtree](const Held& held) { return held.target->Within(subtree); });
    if (m_timers.Count() > 0 || !m_shortcuts.empty())
    {
        const std::vector<const Widget*> members = Members(subtree);
        m_timers.CancelWhere([&members](const void* owner)
                             { return owner != nullptr && Contains(members, owner); });
        std::erase_if(m_shortcuts, [&members](const Shortcut& shortcut)
                      { return shortcut.owner != nullptr && Contains(members, shortcut.owner); });
    }
}

void Window::OnPress(const std::vector<Widget*>& chain)
{
    m_keyboard_input = false;
    for (Widget* widget : chain)
    {
        if (IsEligible(widget))
        {
            m_ring_on = false;
            ApplyFocus(widget, false);
            return;
        }
    }
}

void Window::OnSettle()
{
    if (m_quit)
    {
        return;
    }
    if (m_orphan || (m_focus != nullptr && !IsEligible(m_focus)))
    {
        RepairFocus();
    }
    UpdateShape();
}

void Window::UpdateShape()
{
    if (!m_root.PointerInside())
    {
        m_shape_known = false;
        return;
    }
    PointerId shape = PointerId::Arrow;
    Widget* start = m_root.Captured();
    if (start == nullptr && !m_root.HoverChain().empty())
    {
        start = m_root.HoverChain().front();
    }
    for (const Widget* widget = start; widget != nullptr; widget = widget->Parent())
    {
        if (widget->PointerShape().has_value())
        {
            shape = *widget->PointerShape();
            break;
        }
    }
    if (!m_shape_known || shape != m_shape)
    {
        m_shape = shape;
        m_shape_known = true;
        m_host.SetPointerShape(shape);
    }
}

uint8_t Window::CountClick(const HostEvent& event)
{
    const uint64_t now = Now();
    uint8_t count = 1;
    if (m_click_valid && m_click_button == event.button && now >= m_click_time &&
        now - m_click_time <= ClickIntervalMs &&
        std::abs(static_cast<int64_t>(event.position.x) - m_click_position.x) <=
            m_root.Px(ClickDistance) &&
        std::abs(static_cast<int64_t>(event.position.y) - m_click_position.y) <=
            m_root.Px(ClickDistance))
    {
        count = m_click_count >= MaximumClickCount ? 1 : static_cast<uint8_t>(m_click_count + 1);
    }
    m_click_valid = true;
    m_click_time = now;
    m_click_position = event.position;
    m_click_button = event.button;
    m_click_count = count;
    return count;
}

void Window::SetDropTypes(const std::vector<std::string>& extensions)
{
    std::string joined;
    for (const std::string& extension : extensions)
    {
        joined += joined.empty() ? extension : " " + extension;
    }
    m_host.SetDropTypes(joined);
}

bool Window::OnDragStart(const DragData& data)
{
    m_dragging = m_host.StartDrag(data);
    return m_dragging;
}

void Window::DispatchDrag(const HostEvent& event)
{
    // A popup is no target.
    if (event.surface != nullptr)
    {
        return;
    }
    switch (event.kind)
    {
    case HostEventKind::DragOver:
    {
        const uint32_t action = m_root.DragOver(event.drag, event.position);
        if (event.drag.drag != m_drag_answered)
        {
            m_drag_answered = event.drag.drag;
            m_drag_answer = 0;
        }
        if (action != m_drag_answer)
        {
            m_drag_answer = action;
            m_host.AcceptDrag(event.drag.drag, action);
        }
        break;
    }
    case HostEventKind::DragLeave:
        m_drag_answered = 0;
        m_root.DragLeave();
        break;
    case HostEventKind::Drop:
        m_drag_answered = 0;
        if (event.drop != nullptr)
        {
            m_root.Drop(*event.drop, event.drag, event.position, event.drag_action);
        }
        else
        {
            m_root.DragLeave();
        }
        break;
    case HostEventKind::DragEnd:
        m_dragging = false;
        break;
    default:
        break;
    }
}

void Window::DispatchPointer(const HostEvent& event)
{
    if (event.surface != nullptr)
    {
        DispatchPopupPointer(event);
        return;
    }
    if (event.kind == HostEventKind::PointerButton)
    {
        const auto bit = static_cast<uint8_t>(event.button);
        if (event.pressed)
        {
            DismissTooltip();
            if (m_menu != nullptr)
            {
                CloseMenu();
                m_swallowed |= bit;
                return;
            }
        }
        else if ((m_swallowed & bit) != 0)
        {
            m_swallowed &= static_cast<uint8_t>(~bit);
            return;
        }
    }
    PointerEvent pointer;
    pointer.position = event.position;
    pointer.modifiers = event.modifiers;
    switch (event.kind)
    {
    case HostEventKind::PointerEnter:
        pointer.kind = PointerKind::Enter;
        m_shape_known = false;
        break;
    case HostEventKind::PointerLeave:
        pointer.kind = PointerKind::Leave;
        // The compositor took the press for the drag: no release follows.
        if (m_dragging)
        {
            m_buttons = 0;
        }
        break;
    case HostEventKind::PointerMove:
        pointer.kind = PointerKind::Move;
        break;
    case HostEventKind::PointerScroll:
        pointer.kind = PointerKind::Scroll;
        pointer.scroll_x = event.scroll_x;
        pointer.scroll_y = event.scroll_y;
        break;
    case HostEventKind::PointerButton:
        pointer.button = event.button;
        if (event.pressed)
        {
            m_buttons |= static_cast<uint8_t>(event.button);
            pointer.kind = PointerKind::Press;
            pointer.buttons = m_buttons;
            pointer.click_count = CountClick(event);
        }
        else
        {
            m_buttons &= static_cast<uint8_t>(~static_cast<uint8_t>(event.button));
            pointer.kind = PointerKind::Release;
            pointer.click_count =
                m_click_valid && m_click_button == event.button ? m_click_count : 1;
        }
        break;
    default:
        return;
    }
    pointer.buttons = m_buttons;
    m_root.DispatchPointer(pointer);
    UpdateShape();
    UpdateTooltip();
}

std::vector<Widget*> Window::KeyChain() const
{
    const Widget* layer = nullptr;
    for (size_t index = m_root.LayerCount(); index-- > 0;)
    {
        const LayerOptions& options = m_root.LayerOptionsAt(index);
        if ((options.takes_keys || options.trap_focus) && m_root.LayerAt(index)->Visible())
        {
            layer = m_root.LayerAt(index);
            break;
        }
    }
    Widget* start = IsEligible(m_focus) ? m_focus : nullptr;
    if (layer != nullptr && (start == nullptr || !start->Within(*layer)))
    {
        start = const_cast<Widget*>(layer);
    }
    std::vector<Widget*> chain;
    for (Widget* widget = start; widget != nullptr; widget = widget->Parent())
    {
        chain.push_back(widget);
    }
    return chain;
}

void Window::DispatchKey(const KeyEvent& key)
{
    if (!m_active)
    {
        return;
    }
    if (key.action == KeyAction::Release)
    {
        const auto held = std::find_if(m_held.begin(), m_held.end(), [&key](const Held& entry)
                                       { return entry.code == key.code; });
        if (held == m_held.end())
        {
            return;
        }
        Widget* target = held->target;
        m_held.erase(held);
        if (m_root.Attached(*target))
        {
            target->OnKey(key);
        }
        return;
    }
    m_keyboard_input = true;
    DismissTooltip();
    if (m_menu != nullptr)
    {
        HandleMenuKey(key);
        return;
    }
    Widget* handled = nullptr;
    for (Widget* widget : KeyChain())
    {
        if (m_quit)
        {
            return;
        }
        if (m_root.Attached(*widget) && widget->OnKey(key))
        {
            handled = widget;
            break;
        }
    }
    if (m_quit)
    {
        return;
    }
    if (handled != nullptr)
    {
        // The handler may have removed itself or an ancestor: its release then goes nowhere.
        if (!m_root.Attached(*handled))
        {
            return;
        }
        const bool known = std::any_of(m_held.begin(), m_held.end(), [&key](const Held& entry)
                                       { return entry.code == key.code; });
        if (!known)
        {
            m_held.push_back({key.code, handled});
        }
        return;
    }
    const uint8_t modifiers = WithoutCapsLock(key.modifiers);
    if (key.code == KeyTab && (modifiers == 0 || modifiers == Mask(Modifier::Shift)))
    {
        MoveFocus(modifiers == 0);
        return;
    }
    // Shift+F10 and the Menu key ask for the focused widget's menu (design 2.5).
    const bool menu_key = key.code == KeyMenu && modifiers == 0;
    const bool shift_f10 = key.code == KeyF10 && modifiers == Mask(Modifier::Shift);
    if ((menu_key || shift_f10) && key.action == KeyAction::Press && IsEligible(m_focus))
    {
        m_focus->OnContextMenu(m_focus->ContextPoint(), true);
        return;
    }
    const auto shortcut =
        std::find_if(m_shortcuts.begin(), m_shortcuts.end(), [&](const Shortcut& entry)
                     { return entry.code == key.code && entry.modifiers == modifiers; });
    if (shortcut != m_shortcuts.end())
    {
        if (key.action == KeyAction::Press)
        {
            const std::function<void()> callback = shortcut->callback;
            callback();
        }
        return;
    }
    const uint8_t typing_blockers =
        Mask(Modifier::Control) | Mask(Modifier::Alt) | Mask(Modifier::Super);
    if (m_text == nullptr || (key.modifiers & typing_blockers) != 0)
    {
        return;
    }
    // The toolkit's own source types through the layout's dead keys; any other is one point a key.
    char32_t points[2] = {};
    size_t count = 0;
    if (m_text == &KeyToCodePoint)
    {
        count = KeyToText(key.code, key.modifiers, points);
    }
    else
    {
        points[0] = m_text(key.code, key.modifiers);
        count = points[0] != 0 ? 1 : 0;
    }
    for (size_t index = 0; index < count; ++index)
    {
        for (Widget* widget : KeyChain())
        {
            if (m_quit)
            {
                return;
            }
            if (m_root.Attached(*widget) && widget->OnText(points[index]))
            {
                break;
            }
        }
    }
}

void Window::DispatchPreedit(const HostEvent& event)
{
    if (!m_active)
    {
        return;
    }
    if (event.preedit_end)
    {
        if (m_focus != nullptr && m_root.Attached(*m_focus))
        {
            m_focus->OnPreeditEnd();
        }
        return;
    }
    const size_t size = std::min<size_t>(event.text_size, HostTextCapacity - 1);
    const Preedit preedit{std::string_view(event.text, size), event.cursor_begin, event.cursor_end,
                          event.segment_begin, event.segment_end};
    for (Widget* widget : KeyChain())
    {
        if (m_quit)
        {
            return;
        }
        if (m_root.Attached(*widget) && widget->OnPreedit(preedit))
        {
            return;
        }
    }
}

void Window::DispatchCommit(const HostEvent& event)
{
    if (!m_active)
    {
        return;
    }
    const size_t size = std::min<size_t>(event.text_size, HostTextCapacity - 1);
    for (Widget* widget : KeyChain())
    {
        if (m_quit)
        {
            return;
        }
        if (m_root.Attached(*widget) && widget->OnCommit(std::string_view(event.text, size)))
        {
            return;
        }
    }
}

void Window::UpdateTextInput()
{
    TextInputInfo info;
    bool wanted = false;
    if (m_active && !m_quit && m_focus != nullptr && m_root.Attached(*m_focus) && m_focus->Active())
    {
        wanted = m_focus->TextInput(&info);
    }
    if (wanted)
    {
        int64_t x = info.caret.x;
        int64_t y = info.caret.y;
        for (const Widget* widget = m_focus; widget != nullptr; widget = widget->Parent())
        {
            x += widget->Bounds().x;
            y += widget->Bounds().y;
        }
        info.caret.x = Saturate(x);
        info.caret.y = Saturate(y);
    }
    if (wanted == m_text_input_set && (!wanted || info == m_text_input))
    {
        return;
    }
    m_text_input_set = wanted;
    m_text_input = info;
    m_host.SetTextInput(wanted ? &info : nullptr);
}

void Window::KeyFocusChanged(bool gained)
{
    if (m_active == gained)
    {
        return;
    }
    m_active = gained;
    if (!gained)
    {
        m_held.clear();
        m_root.CancelCapture();
        CloseMenu();
        CancelTooltip();
        Clipboard::FocusLost();
    }
    Widget* focus = m_focus;
    if (focus != nullptr)
    {
        focus->m_focused = gained;
        if (focus->StateAffectsPaint())
        {
            focus->Invalidate();
        }
        if (!m_quit && m_root.Attached(*focus))
        {
            focus->OnFocus(gained);
            focus->Notify(SemanticEvent::State);
        }
    }
    UpdateRing();
    if (m_on_active && !m_quit)
    {
        m_on_active(gained);
    }
    if (gained && m_on_keyboard_gained && !m_quit)
    {
        m_on_keyboard_gained();
    }
}

void Window::SetOnKeyboardGained(std::function<void()> callback)
{
    m_on_keyboard_gained = std::move(callback);
}

void Window::Dispatch(const HostEvent& event, uint64_t now_ms)
{
    if (m_quit)
    {
        return;
    }
    ClockScope clock(m_clocked, m_clock, now_ms);
    Root::Pass pass(m_root);
    switch (event.kind)
    {
    case HostEventKind::PointerEnter:
    case HostEventKind::PointerLeave:
    case HostEventKind::PointerMove:
    case HostEventKind::PointerButton:
    case HostEventKind::PointerScroll:
        DispatchPointer(event);
        if (m_on_crossing && !m_quit &&
            (event.kind == HostEventKind::PointerEnter ||
             event.kind == HostEventKind::PointerLeave))
        {
            m_on_crossing(event.kind == HostEventKind::PointerEnter);
        }
        break;
    case HostEventKind::Key:
        DispatchKey(event.key);
        break;
    case HostEventKind::KeyFocus:
        KeyFocusChanged(event.pressed);
        break;
    case HostEventKind::Resized:
        Resized();
        break;
    case HostEventKind::FrameReady:
        Frame(now_ms);
        break;
    case HostEventKind::ThemeChanged:
        m_root.SetReduceMotion(event.reduce_motion);
        m_root.SetTheme(WithAccent(BaseTheme(event.theme), event.accent));
        SyncPopupTheme();
        break;
    case HostEventKind::CloseRequested:
        if (m_close)
        {
            m_close();
        }
        else
        {
            Quit();
        }
        break;
    case HostEventKind::PopupDone:
        m_root.CancelCapture();
        PopupEnded(event.surface);
        break;
    case HostEventKind::LayerDone:
        m_root.CancelCapture();
        if (m_on_layer_done)
        {
            const std::function<void()> callback = m_on_layer_done;
            callback();
        }
        break;
    case HostEventKind::Disconnected:
        Quit();
        break;
    case HostEventKind::Preedit:
        DispatchPreedit(event);
        break;
    case HostEventKind::Commit:
        DispatchCommit(event);
        break;
    case HostEventKind::DragOver:
    case HostEventKind::DragLeave:
    case HostEventKind::Drop:
    case HostEventKind::DragEnd:
        DispatchDrag(event);
        break;
    }
    UpdateTextInput();
}

Rectangle Window::RootRectangle(const Widget& widget) const
{
    int64_t x = widget.Bounds().x;
    int64_t y = widget.Bounds().y;
    for (const Widget* parent = widget.Parent(); parent != nullptr; parent = parent->Parent())
    {
        x += parent->Bounds().x;
        y += parent->Bounds().y;
    }
    return {Saturate(x), Saturate(y), widget.Bounds().width, widget.Bounds().height};
}

bool Window::OpenMenu(MenuModel model, Widget& anchor)
{
    if (m_quit || !m_root.Attached(anchor))
    {
        return false;
    }
    return OpenPopupMenu(std::move(model), RootRectangle(anchor), PopupSide::Below, anchor.Id());
}

void Window::SetOnActive(std::function<void(bool)> callback)
{
    m_on_active = std::move(callback);
}

void Window::SetOnPointerCrossing(std::function<void(bool)> callback)
{
    m_on_crossing = std::move(callback);
}

bool Window::OpenMenuAt(MenuModel model, Point position)
{
    if (m_quit)
    {
        return false;
    }
    return OpenPopupMenu(std::move(model), {position.x, position.y, 0, 0}, PopupSide::Corner);
}

bool Window::OpenPopupMenu(MenuModel model, const Rectangle& anchor, PopupSide side,
                           uint32_t anchor_id)
{
    // The new popup is placed before the old one goes: with none open the compositor gives the
    // keyboard back to the focused window for a moment, and the loss would close the new menu.
    // A menu opened from the keyboard starts on its first row, as the prototype's does.
    Menu* view = nullptr;
    std::unique_ptr<PopupSurface> popup =
        MakeMenuPopup(std::move(model), anchor, side, nullptr, 0, m_keyboard_input, &view);
    CloseMenu();
    CancelTooltip();
    if (popup == nullptr)
    {
        return false;
    }
    m_menu = std::move(popup);
    m_menu_view = view;
    m_menu_anchor = anchor_id;
    m_menu_choice = Menu::None;
    m_menu_expand = Menu::None;
    m_menu_buttons = 0;
    Changed();
    return true;
}

std::unique_ptr<PopupSurface> Window::MakeMenuPopup(MenuModel model, const Rectangle& anchor,
                                                    PopupSide side, const SurfaceHost* parent,
                                                    size_t level, bool first_row, Menu** view)
{
    auto menu = std::make_unique<Menu>(std::move(model));
    menu->SetDetachedScale(m_root.Scale());
    const Size output = m_host.OutputSize();
    if (output.height > 0)
    {
        menu->SetMaximumHeight(
            std::max(0, output.height - ScalePx(MenuOutputReserve, m_root.Scale())));
    }
    const Size box = menu->Measure(Unbounded);
    menu->Arrange({0, 0, box.width, box.height});
    if (first_row)
    {
        menu->MoveFirst();
    }
    const Insets margin = PopupSurface::ShadowMargin(ShadowRole::Menu, box, m_root.Scale());
    const Size buffer{Saturate(int64_t{box.width} + margin.left + margin.right),
                      Saturate(int64_t{box.height} + margin.top + margin.bottom)};
    std::unique_ptr<SurfaceHost> host =
        m_host.OpenPopup({anchor, side, margin, parent}, buffer, PopupKind::Popup);
    if (host == nullptr)
    {
        return nullptr;
    }
    *view = menu.get();
    (*view)->SetOnChosen(
        [this, level](size_t index)
        {
            m_menu_choice = index;
            m_menu_choice_level = level;
        });
    (*view)->SetOnSubmenu(
        [this, level](size_t index)
        {
            m_menu_expand = index;
            m_menu_expand_level = level;
        });
    (*view)->SetOnPressed([this] { AddTimer(0, [this] { FinishMenuChoice(false); }); });
    (*view)->SetOnPointerRow([this, level] { SubmenuPointerMoved(level); });
    auto popup = std::make_unique<PopupSurface>(std::move(host), buffer, margin, ShadowRole::Menu,
                                                std::move(menu), m_root.GetTheme(),
                                                m_root.ReduceMotion(), m_root.Scale());
    popup->Draw(Now());
    popup->SetPendingListener([this] { Changed(); });
    return popup;
}

size_t Window::MenuLevels() const
{
    return m_menu == nullptr ? 0 : 1 + m_submenus.size();
}

Menu* Window::MenuLevel(size_t level) const
{
    return level == 0 ? m_menu_view : m_submenus[level - 1].view;
}

PopupSurface* Window::MenuSurface(size_t level) const
{
    return level == 0 ? m_menu.get() : m_submenus[level - 1].popup.get();
}

std::vector<Menu*> Window::OpenedSubmenus() const
{
    std::vector<Menu*> menus;
    menus.reserve(m_submenus.size());
    for (const Submenu& child : m_submenus)
    {
        menus.push_back(child.view);
    }
    return menus;
}

bool Window::OpenSubmenu(size_t level, size_t row, bool first_row)
{
    CancelSubmenuTimer();
    if (level >= MenuLevels() || !MenuLevel(level)->HasSubmenu(row))
    {
        return false;
    }
    Menu* parent = MenuLevel(level);
    parent->SetActive(row);
    if (level < m_submenus.size() && m_submenus[level].row == row)
    {
        if (first_row)
        {
            m_submenus[level].view->MoveFirst();
        }
        return true;
    }
    CloseSubmenus(level);
    const PopupSurface* surface = MenuSurface(level);
    const Size box{parent->Bounds().width, parent->Bounds().height};
    const Insets margin = PopupSurface::ShadowMargin(ShadowRole::Menu, box, m_root.Scale());
    const Rectangle row_box = parent->RowRectangle(row);
    // The child's first row lines up with the parent's, beside the whole box.
    const Rectangle anchor{margin.left,
                           margin.top + row_box.y - ScalePx(Menu::Inset, m_root.Scale()), box.width,
                           row_box.height};
    Menu* view = nullptr;
    std::unique_ptr<PopupSurface> popup =
        MakeMenuPopup(MenuModel(*parent->Model().At(row).submenu), anchor, PopupSide::Right,
                      &surface->Handle(), level + 1, first_row, &view);
    if (popup == nullptr)
    {
        return false;
    }
    m_submenus.push_back({std::move(popup), view, row});
    Changed();
    return true;
}

void Window::CloseSubmenus(size_t keep)
{
    if (m_submenus.size() <= keep)
    {
        return;
    }
    // The deepest first: a parent's end would end its children under them.
    while (m_submenus.size() > keep)
    {
        m_submenus.pop_back();
    }
    Changed();
}

void Window::CancelSubmenuTimer()
{
    if (m_submenu_timer != 0)
    {
        m_timers.Cancel(m_submenu_timer);
        m_submenu_timer = 0;
    }
}

void Window::SubmenuPointerMoved(size_t level)
{
    // The pointer is in a child: its ancestors keep their rows and nothing pending closes it.
    for (size_t at = 0; at < level && at < m_submenus.size(); ++at)
    {
        MenuLevel(at)->SetActive(m_submenus[at].row);
    }
    CancelSubmenuTimer();
    const size_t row = MenuLevel(level)->ActiveRow();
    const bool has_child = level < m_submenus.size();
    if (row == Menu::None || (has_child && m_submenus[level].row == row) ||
        (!has_child && !MenuLevel(level)->HasSubmenu(row)))
    {
        return;
    }
    m_submenu_timer = AddTimer(SubmenuDelayMs, [this, level] { SubmenuTimer(level); });
}

void Window::SubmenuTimer(size_t level)
{
    m_submenu_timer = 0;
    if (level >= MenuLevels())
    {
        return;
    }
    const size_t row = MenuLevel(level)->ActiveRow();
    if (row == Menu::None || (level < m_submenus.size() && m_submenus[level].row == row))
    {
        return;
    }
    CloseSubmenus(level);
    OpenSubmenu(level, row, false);
}

void Window::CloseMenu()
{
    const bool was_open = m_menu != nullptr;
    CancelSubmenuTimer();
    CloseSubmenus(0);
    m_menu_expand = Menu::None;
    m_menu_view = nullptr;
    m_menu_anchor = 0;
    m_menu_choice = Menu::None;
    m_menu_buttons = 0;
    m_menu.reset();
    if (was_open && m_on_menu_closed)
    {
        // A copy: the callback may open a menu, which closes none, or set another callback.
        const std::function<void()> callback = m_on_menu_closed;
        callback();
    }
}

void Window::SetOnLayerDone(std::function<void()> callback)
{
    m_on_layer_done = std::move(callback);
}

void Window::SetOnMenuClosed(std::function<void()> callback)
{
    m_on_menu_closed = std::move(callback);
}

bool Window::MenuOpen() const
{
    return m_menu != nullptr;
}

Menu* Window::OpenedMenu() const
{
    return m_menu_view;
}

uint32_t Window::MenuAnchorId() const
{
    return m_menu_anchor;
}

const Widget* Window::OpenedTooltip() const
{
    return m_tip != nullptr ? &m_tip->Content() : nullptr;
}

void Window::HandleMenuKey(const KeyEvent& key)
{
    if (key.action == KeyAction::Release)
    {
        return;
    }
    CancelSubmenuTimer();
    const uint8_t modifiers = WithoutCapsLock(key.modifiers);
    // Keys go to the deepest menu with a selected row: a child the pointer opened and has not
    // entered leaves them to its parent.
    size_t level = m_submenus.size();
    while (level > 0 && MenuLevel(level)->ActiveRow() == Menu::None)
    {
        --level;
    }
    if (key.code == KeyEscape && modifiers == 0)
    {
        if (key.action == KeyAction::Press)
        {
            if (m_submenus.empty())
            {
                CloseMenu();
            }
            else
            {
                CloseSubmenus(m_submenus.size() - 1);
            }
        }
        return;
    }
    if ((key.code == KeyLeft || key.code == KeyRight) && modifiers == 0)
    {
        if (key.action != KeyAction::Press)
        {
            return;
        }
        const bool right = key.code == KeyRight;
        if (!right && !m_submenus.empty())
        {
            CloseSubmenus(m_submenus.size() - 1);
            return;
        }
        if (right && OpenSubmenu(level, MenuLevel(level)->ActiveRow(), true))
        {
            return;
        }
        if (m_menu_view->Model().OnEdge())
        {
            const std::function<void(bool)> edge = m_menu_view->Model().OnEdge();
            edge(right);
        }
        return;
    }
    Menu* target = MenuLevel(level);
    const size_t before = target->ActiveRow();
    target->OnKey(key);
    if (target->ActiveRow() != before)
    {
        CloseSubmenus(level);
    }
    FinishMenuChoice(true);
}

void Window::FinishMenuChoice(bool from_keyboard)
{
    if (m_menu_expand != Menu::None)
    {
        const size_t row = std::exchange(m_menu_expand, Menu::None);
        OpenSubmenu(m_menu_expand_level, row, from_keyboard);
        return;
    }
    if (m_menu_choice == Menu::None || m_menu_view == nullptr ||
        m_menu_choice_level >= MenuLevels())
    {
        return;
    }
    const std::function<void()> action =
        MenuLevel(m_menu_choice_level)->Model().At(m_menu_choice).action;
    CloseMenu();
    if (action && !m_quit)
    {
        action();
    }
    UpdateTextInput();
}

void Window::DispatchPopupPointer(const HostEvent& event)
{
    size_t level = 0;
    while (level < MenuLevels() && &MenuSurface(level)->Handle() != event.surface)
    {
        ++level;
    }
    if (level >= MenuLevels())
    {
        return;
    }
    PointerEvent pointer;
    pointer.position = event.position;
    pointer.modifiers = event.modifiers;
    switch (event.kind)
    {
    case HostEventKind::PointerEnter:
        pointer.kind = PointerKind::Enter;
        break;
    case HostEventKind::PointerLeave:
        pointer.kind = PointerKind::Leave;
        break;
    case HostEventKind::PointerMove:
        pointer.kind = PointerKind::Move;
        break;
    case HostEventKind::PointerScroll:
        pointer.kind = PointerKind::Scroll;
        pointer.scroll_x = event.scroll_x;
        pointer.scroll_y = event.scroll_y;
        break;
    case HostEventKind::PointerButton:
        pointer.button = event.button;
        pointer.click_count = 1;
        if (event.pressed)
        {
            m_menu_buttons |= static_cast<uint8_t>(event.button);
            pointer.kind = PointerKind::Press;
        }
        else
        {
            m_menu_buttons &= static_cast<uint8_t>(~static_cast<uint8_t>(event.button));
            pointer.kind = PointerKind::Release;
        }
        break;
    default:
        return;
    }
    pointer.buttons = m_menu_buttons;
    if (event.kind == HostEventKind::PointerEnter)
    {
        SubmenuPointerMoved(level);
    }
    {
        Root& root = MenuSurface(level)->GetRoot();
        Root::Pass pass(root);
        root.DispatchPointer(pointer);
    }
    // Leaving for the child, or for nowhere, keeps the row whose child is open.
    if (event.kind == HostEventKind::PointerLeave && level < m_submenus.size())
    {
        MenuLevel(level)->SetActive(m_submenus[level].row);
    }
    FinishMenuChoice(false);
}

void Window::PopupEnded(const SurfaceHost* surface)
{
    if (surface == nullptr)
    {
        return;
    }
    for (size_t child = 0; child < m_submenus.size(); ++child)
    {
        if (&m_submenus[child].popup->Handle() == surface)
        {
            CloseSubmenus(child);
            UpdateTextInput();
            return;
        }
    }
    if (m_menu != nullptr && &m_menu->Handle() == surface)
    {
        CloseMenu();
    }
    else if (m_tip != nullptr && &m_tip->Handle() == surface)
    {
        // It stays dismissed until the pointer has left the widget.
        m_tip.reset();
        m_tip_done = true;
    }
    UpdateTextInput();
}

bool Window::PaintPopups(uint64_t now_ms)
{
    bool drawn = false;
    std::vector<PopupSurface*> popups{m_menu.get()};
    for (const Submenu& child : m_submenus)
    {
        popups.push_back(child.popup.get());
    }
    popups.push_back(m_tip.get());
    for (PopupSurface* popup : popups)
    {
        if (popup == nullptr)
        {
            continue;
        }
        if (popup->Draw(now_ms))
        {
            drawn = true;
        }
        else if (popup->BeginFrameFailed())
        {
            m_outstanding = true;
        }
    }
    return drawn;
}

bool Window::PopupsPending() const
{
    return (m_menu != nullptr && m_menu->Pending()) || (m_tip != nullptr && m_tip->Pending()) ||
           std::any_of(m_submenus.begin(), m_submenus.end(),
                       [](const Submenu& child) { return child.popup->Pending(); });
}

void Window::SyncPopupTheme()
{
    std::vector<PopupSurface*> popups{m_menu.get(), m_tip.get()};
    for (const Submenu& child : m_submenus)
    {
        popups.push_back(child.popup.get());
    }
    for (PopupSurface* popup : popups)
    {
        if (popup != nullptr)
        {
            popup->GetRoot().SetReduceMotion(m_root.ReduceMotion());
            popup->GetRoot().SetTheme(m_root.GetTheme());
        }
    }
}

bool Window::TooltipShown() const
{
    return m_tip != nullptr;
}

const Widget* Window::TooltipTarget() const
{
    return m_tip_target;
}

void Window::SetTooltipSide(PopupSide side)
{
    m_tip_side = side;
}

void Window::SetTooltipsWithoutFocus(bool enabled)
{
    m_tips_without_focus = enabled;
}

void Window::UpdateTooltip()
{
    Widget* target = nullptr;
    if ((m_active || m_tips_without_focus) && m_menu == nullptr && m_root.PointerInside())
    {
        for (Widget* widget : m_root.HoverChain())
        {
            if (!widget->Tip().empty())
            {
                target = widget;
                break;
            }
        }
    }
    if (target == m_tip_target)
    {
        return;
    }
    CancelTooltip();
    m_tip_target = target;
    if (target != nullptr)
    {
        m_tip_timer =
            AddTimer(TooltipView::DelayMs, [this, target] { ShowTooltip(target); }, target);
    }
}

void Window::ShowTooltip(Widget* target)
{
    m_tip_timer = 0;
    if (m_quit || !(m_active || m_tips_without_focus) || m_menu != nullptr ||
        m_tip_target != target || m_tip_done || m_tip != nullptr || !m_root.Attached(*target))
    {
        return;
    }
    auto view = std::make_unique<TooltipView>(target->Tip());
    view->SetDetachedScale(m_root.Scale());
    const Size box = view->Measure(Unbounded);
    view->Arrange({0, 0, box.width, box.height});
    std::unique_ptr<SurfaceHost> host = m_host.OpenPopup(
        {RootRectangle(*target), m_tip_side, {0, 0, 0, 0}}, box, PopupKind::Tooltip);
    if (host == nullptr)
    {
        m_tip_done = true;
        return;
    }
    m_tip = std::make_unique<PopupSurface>(std::move(host), box, Insets{0, 0, 0, 0}, std::nullopt,
                                           std::move(view), m_root.GetTheme(),
                                           m_root.ReduceMotion(), m_root.Scale());
    m_tip->Draw(Now());
    m_tip->SetPendingListener([this] { Changed(); });
    Changed();
}

void Window::DismissTooltip()
{
    if (m_tip_target == nullptr)
    {
        return;
    }
    if (m_tip_timer != 0)
    {
        m_timers.Cancel(m_tip_timer);
        m_tip_timer = 0;
    }
    m_tip.reset();
    m_tip_done = true;
}

void Window::RestartTooltip()
{
    CancelTooltip();
    UpdateTooltip();
}

void Window::CancelTooltip()
{
    if (m_tip_timer != 0)
    {
        m_timers.Cancel(m_tip_timer);
        m_tip_timer = 0;
    }
    m_tip.reset();
    m_tip_target = nullptr;
    m_tip_done = false;
}

} // namespace FeatherOS::UI
