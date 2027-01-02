#include "window_host.h"

#include "window_access.h"

#include "keymap.h"
#include "user/ui/scale.h"
#include "user/desktop/wire/messages.h"
#include "user/keymap/keymap.h"

#include <algorithm>
#include <limits>
#include <time.h>

namespace FeatherOS::UI
{

namespace
{

namespace Wire = Desktop::Wire;

// The ids the compositor's Theme message may carry: ThemeId and AccentId have eight each.
constexpr uint32_t ThemeIds = 8;
constexpr uint32_t AccentIds = 8;
constexpr uint8_t KnownModifiers = 0x1F;
constexpr uint32_t KernelAltGr = 32;

// Right Alt arrives as Alt and AltGr: a layout with a third level takes it as AltGr alone, any
// other as Alt.
uint8_t ClientModifiers(uint32_t raw)
{
    uint8_t modifiers = static_cast<uint8_t>(raw & KnownModifiers);
    if ((raw & KernelAltGr) != 0 && Keymap::HasThirdLevel(KeyboardLayout()))
    {
        modifiers =
            static_cast<uint8_t>((modifiers & ~Mask(Modifier::Alt)) | Mask(Modifier::AltGr));
    }
    return modifiers;
}

// /dev/mouse's button codes, which the compositor passes on.
constexpr uint32_t ButtonLeft = 0x110;
constexpr uint32_t ButtonRight = 0x111;
constexpr uint32_t ButtonMiddle = 0x112;
constexpr uint32_t ButtonSide = 0x113;
constexpr uint32_t ButtonBack = 0x116;

Wire::PointerShape ShapeOf(PointerId shape)
{
    switch (shape)
    {
    case PointerId::Arrow:
        return Wire::PointerShape::Arrow;
    case PointerId::Link:
        return Wire::PointerShape::Link;
    case PointerId::Text:
        return Wire::PointerShape::Text;
    case PointerId::Working:
        return Wire::PointerShape::Working;
    case PointerId::Busy:
        return Wire::PointerShape::Busy;
    case PointerId::Move:
        return Wire::PointerShape::Move;
    case PointerId::Moving:
        return Wire::PointerShape::Moving;
    case PointerId::ResizeVertical:
        return Wire::PointerShape::ResizeVertical;
    case PointerId::ResizeHorizontal:
        return Wire::PointerShape::ResizeHorizontal;
    case PointerId::ResizeNwse:
        return Wire::PointerShape::ResizeNwse;
    case PointerId::ResizeNesw:
        return Wire::PointerShape::ResizeNesw;
    case PointerId::NotAllowed:
        return Wire::PointerShape::NotAllowed;
    case PointerId::Precise:
        return Wire::PointerShape::Precise;
    }
    return Wire::PointerShape::Arrow;
}

int32_t Negated(int32_t value)
{
    return value == std::numeric_limits<int32_t>::min() ? std::numeric_limits<int32_t>::max()
                                                        : -value;
}

} // namespace

class WindowHost::PopupHost final : public SurfaceHost
{
public:
    explicit PopupHost(WindowHost& owner) : m_owner(&owner) {}

    ~PopupHost() override
    {
        if (m_owner != nullptr)
        {
            std::erase(m_owner->m_popups, this);
        }
        m_popup.Destroy();
    }

    Desktop::Window* Surface()
    {
        return m_popup.Surface();
    }

    bool Open(Desktop::Window& parent, const PopupPlacement& placement, Size size, PopupKind kind)
    {
        const Desktop::PopupPlacement wire{placement.anchor,
                                           placement.side,
                                           {placement.margin.left, placement.margin.top,
                                            placement.margin.right, placement.margin.bottom}};
        m_size = size;
        return m_popup.Open(
            parent, wire, static_cast<uint32_t>(size.width), static_cast<uint32_t>(size.height),
            kind == PopupKind::Tooltip ? Desktop::PopupKind::Tooltip : Desktop::PopupKind::Popup);
    }

    // The window host is going away: the popup's surface goes first.
    void Orphan()
    {
        m_popup.Destroy();
        m_owner = nullptr;
    }

    Size GetSize() const override
    {
        return m_size;
    }

    Graphics::Surface* BeginFrame() override
    {
        Desktop::Window* window = m_popup.Surface();
        Graphics::Region stale;
        Graphics::Surface* surface = window == nullptr ? nullptr : window->BeginDraw(&stale);
        if (surface == nullptr && m_owner != nullptr)
        {
            m_owner->m_buffer_wanted = true;
            m_owner->m_retry_at = m_owner->NowMs() + BufferRetryMs;
        }
        return surface;
    }

    void EndFrame(const Graphics::Region& damage) override
    {
        if (Desktop::Window* window = m_popup.Surface())
        {
            window->EndDraw(damage);
        }
    }

    void RequestFrame() override {}

    Desktop::Popup& GetPopup()
    {
        return m_popup;
    }

    Point pointer{0, 0};

private:
    WindowHost* m_owner;
    Desktop::Popup m_popup;
    Size m_size{0, 0};
};

WindowHost::WindowHost(Desktop::Connection& connection)
    : m_own_hub(std::make_unique<ConnectionHub>(connection)), m_hub(m_own_hub.get()),
      m_connection(connection), m_surface(&m_window), m_configure_pending(false), m_serial(0),
      m_width(0), m_height(0), m_frame_ready(false), m_committed(false), m_buffer_wanted(false),
      m_retry_at(0), m_ended(false), m_modifiers(0), m_pointer{0, 0}
{
    m_hub->Register(this);
}

WindowHost::WindowHost(ConnectionHub& hub)
    : m_hub(&hub), m_connection(hub.GetConnection()), m_surface(&m_window),
      m_configure_pending(false), m_serial(0), m_width(0), m_height(0), m_frame_ready(false),
      m_committed(false), m_buffer_wanted(false), m_retry_at(0), m_ended(false), m_modifiers(0),
      m_pointer{0, 0}
{
    m_hub->Register(this);
    if (m_hub->Ended())
    {
        NoteEnded();
    }
}

WindowHost::~WindowHost()
{
    Release();
    m_hub->Unregister(this);
}

void WindowHost::Release()
{
    for (PopupHost* popup : m_popups)
    {
        popup->Orphan();
    }
    m_popups.clear();
    m_surface->Destroy();
    m_surface = &m_window;
}

void WindowHost::SetAccessWindow(Window& window)
{
    m_access = std::make_unique<WindowAccess>(
        window, m_connection, [this] { return m_surface != nullptr ? m_surface->Number() : 0; },
        [this] { return static_cast<int64_t>(m_hub->NowMs()); });
    m_access->SetFlags(m_hub->AccessFlags());
}

WindowAccess* WindowHost::Access() const
{
    return m_access.get();
}

bool WindowHost::OwnsSurface(uint32_t number) const
{
    return number != 0 && m_surface != nullptr && m_surface->Number() == number;
}

void WindowHost::SetSurface(Desktop::Window* surface)
{
    m_surface = surface;
}

Desktop::Connection& WindowHost::GetConnection()
{
    return m_connection;
}

bool WindowHost::Open(Size size, bool guarded)
{
    if (size.width <= 0 || size.height <= 0 ||
        !m_window.Create(&m_connection, static_cast<uint32_t>(size.width),
                         static_cast<uint32_t>(size.height)) ||
        (guarded && !m_window.SetGuarded()))
    {
        return false;
    }
    return AwaitConfigure();
}

bool WindowHost::AwaitConfigure()
{
    const int64_t give_up = m_connection.NowMilliseconds() + ConfigureTimeoutMs;
    while (!m_surface->Configured())
    {
        const int64_t left = give_up - m_connection.NowMilliseconds();
        if (left <= 0 || m_connection.Dispatch(static_cast<int>(left)) < 0)
        {
            return false;
        }
    }
    // The window is not drawn yet, so a size taken now is not a change anyone must hear of.
    ApplyConfigure();
    return true;
}

Size WindowHost::GetSize() const
{
    return {static_cast<int32_t>(m_surface->Width()), static_cast<int32_t>(m_surface->Height())};
}

void WindowHost::SetFrameObserver(std::function<void(int64_t, int64_t)> observer)
{
    m_frame_observer = std::move(observer);
}

namespace
{
int64_t MicrosecondsNow()
{
    timespec now{};
    clock_gettime(CLOCK_MONOTONIC, &now);
    return static_cast<int64_t>(now.tv_sec) * 1000000 + now.tv_nsec / 1000;
}
} // namespace

Graphics::Surface* WindowHost::BeginFrame()
{
    if (m_frame_observer)
    {
        m_frame_start_us = MicrosecondsNow();
    }
    Graphics::Region stale;
    Graphics::Surface* surface = m_surface->BeginDraw(&stale);
    if (surface == nullptr)
    {
        m_buffer_wanted = true;
        m_retry_at = NowMs() + BufferRetryMs;
        return nullptr;
    }
    m_buffer_wanted = false;
    return surface;
}

void WindowHost::EndFrame(const Graphics::Region& damage)
{
    m_surface->EndDraw(damage);
    m_committed = true;
    if (m_frame_observer)
    {
        int64_t area = 0;
        for (size_t i = 0; i < damage.RectangleCount(); ++i)
        {
            const Graphics::Rectangle rectangle = damage.RectangleAt(i);
            area += static_cast<int64_t>(rectangle.width) * rectangle.height;
        }
        m_frame_observer(MicrosecondsNow() - m_frame_start_us, area);
    }
}

void WindowHost::RequestFrame()
{
    if (!m_committed)
    {
        if (!m_frame_ready)
        {
            m_frame_order = m_hub->NextOrder();
        }
        m_frame_ready = true;
        return;
    }
    m_surface->RequestFrame();
}

uint64_t WindowHost::NowMs()
{
    return m_hub->NowMs();
}

void WindowHost::SetPointerShape(PointerId shape)
{
    m_surface->SetPointer(ShapeOf(shape));
}

void WindowHost::SetTitle(const char* title)
{
    m_surface->SetTitle(title);
}

bool WindowHost::RaiseWindow(const WindowHost& other)
{
    return m_surface->RaiseWindow(*other.m_surface);
}

std::unique_ptr<SurfaceHost> WindowHost::OpenPopup(const PopupPlacement& placement, Size size,
                                                   PopupKind kind)
{
    if (size.width <= 0 || size.height <= 0 || m_ended)
    {
        return nullptr;
    }
    Desktop::Window* parent = m_surface;
    if (placement.parent != nullptr)
    {
        parent = nullptr;
        for (PopupHost* open : m_popups)
        {
            if (static_cast<const SurfaceHost*>(open) == placement.parent)
            {
                parent = open->Surface();
            }
        }
    }
    if (parent == nullptr)
    {
        return nullptr;
    }
    auto popup = std::make_unique<PopupHost>(*this);
    if (!popup->Open(*parent, placement, size, kind))
    {
        return nullptr;
    }
    m_popups.push_back(popup.get());
    return popup;
}

Size WindowHost::OutputSize() const
{
    return {static_cast<int32_t>(std::min<uint32_t>(m_connection.OutputWidth(), INT32_MAX)),
            static_cast<int32_t>(std::min<uint32_t>(m_connection.OutputHeight(), INT32_MAX))};
}

int32_t WindowHost::Scale() const
{
    return UI::SupportedScale(static_cast<int32_t>(m_connection.OutputScale()));
}

Desktop::Window& WindowHost::GetWindow()
{
    return *m_surface;
}

bool WindowHost::CurrentTheme(ThemeId* theme, AccentId* accent, bool* reduce_motion) const
{
    if (m_connection.Theme() >= ThemeIds || m_connection.Accent() >= AccentIds)
    {
        return false;
    }
    *theme = static_cast<ThemeId>(m_connection.Theme());
    *accent = static_cast<AccentId>(m_connection.Accent());
    *reduce_motion = (m_connection.ThemeFlags() & Wire::ThemeFlagReduceMotion) != 0;
    SetKeyboardLayout(static_cast<uint8_t>(
        (m_connection.ThemeFlags() & Wire::ThemeFlagLayoutMask) >> Wire::ThemeFlagLayoutShift));
    return true;
}

bool WindowHost::ApplyConfigure()
{
    if (!m_surface->Configured())
    {
        return false;
    }
    m_configure_pending = false;
    bool resized = false;
    if (m_width != 0 && m_height != 0 &&
        (m_width != m_surface->Width() || m_height != m_surface->Height()))
    {
        resized = m_surface->Resize(m_width, m_height);
    }
    m_surface->Acknowledge(m_serial);
    return resized;
}

bool WindowHost::Take(HostEvent* event)
{
    if (m_configure_pending && ApplyConfigure())
    {
        *event = HostEvent{};
        event->kind = HostEventKind::Resized;
        return true;
    }
    if (!m_events.empty())
    {
        *event = m_events.front().event;
        m_events.pop_front();
        return true;
    }
    if (m_frame_ready)
    {
        m_frame_ready = false;
        *event = HostEvent{};
        event->kind = HostEventKind::FrameReady;
        return true;
    }
    return false;
}

bool WindowHost::PendingOrder(uint64_t* order) const
{
    if (m_configure_pending)
    {
        *order = m_configure_order;
    }
    else if (!m_events.empty())
    {
        *order = m_events.front().order;
    }
    else if (m_frame_ready)
    {
        *order = m_frame_order;
    }
    else
    {
        return false;
    }
    return true;
}

bool WindowHost::RetryAt(uint64_t* at) const
{
    *at = m_retry_at;
    return m_buffer_wanted;
}

void WindowHost::RetryNow()
{
    m_buffer_wanted = false;
    m_frame_ready = true;
    m_frame_order = m_hub->NextOrder();
}

void WindowHost::Queue(const HostEvent& event)
{
    m_events.push_back({m_hub->NextOrder(), event});
}

void WindowHost::NoteEnded()
{
    if (m_ended)
    {
        return;
    }
    m_ended = true;
    HostEvent event;
    event.kind = HostEventKind::Disconnected;
    Queue(event);
}

bool WindowHost::Wait(uint64_t deadline_ms, HostEvent* event)
{
    return m_hub->WaitFor(deadline_ms, this, nullptr, event);
}

bool WindowHost::Mine(const Desktop::Window* window) const
{
    return window == m_surface;
}

bool WindowHost::Owns(const Desktop::Window* window) const
{
    return Mine(window) || PopupOf(window) != nullptr;
}

WindowHost::PopupHost* WindowHost::PopupOf(const Desktop::Window* window) const
{
    for (PopupHost* popup : m_popups)
    {
        if (popup->GetPopup().Surface() == window && window != nullptr)
        {
            return popup;
        }
    }
    return nullptr;
}

Point* WindowHost::PointerOf(const Desktop::Window* window)
{
    if (Mine(window))
    {
        return &m_pointer;
    }
    PopupHost* popup = PopupOf(window);
    return popup == nullptr ? nullptr : &popup->pointer;
}

const SurfaceHost* WindowHost::SurfaceOf(const Desktop::Window* window) const
{
    return Mine(window) ? nullptr : PopupOf(window);
}

HostEvent WindowHost::PointerHostEvent(HostEventKind kind, const Desktop::Window* window) const
{
    HostEvent event;
    event.kind = kind;
    event.surface = SurfaceOf(window);
    const PopupHost* popup = PopupOf(window);
    event.position = popup != nullptr ? popup->pointer : m_pointer;
    event.modifiers = m_modifiers;
    return event;
}

void WindowHost::OnConfigure(Desktop::Window* window, uint32_t serial, uint32_t width,
                             uint32_t height, uint32_t)
{
    if (Mine(window))
    {
        if (!m_configure_pending)
        {
            m_configure_order = m_hub->NextOrder();
        }
        m_configure_pending = true;
        m_serial = serial;
        m_width = width;
        m_height = height;
    }
}

void WindowHost::OnCloseRequest(Desktop::Window* window)
{
    if (Mine(window))
    {
        HostEvent event;
        event.kind = HostEventKind::CloseRequested;
        Queue(event);
    }
}

void WindowHost::OnTheme(uint32_t theme, uint32_t accent, uint32_t flags)
{
    if (theme >= ThemeIds || accent >= AccentIds)
    {
        return;
    }
    HostEvent event;
    event.kind = HostEventKind::ThemeChanged;
    event.theme = static_cast<ThemeId>(theme);
    event.accent = static_cast<AccentId>(accent);
    event.reduce_motion = (flags & Wire::ThemeFlagReduceMotion) != 0;
    SetKeyboardLayout(
        static_cast<uint8_t>((flags & Wire::ThemeFlagLayoutMask) >> Wire::ThemeFlagLayoutShift));
    Queue(event);
}

void WindowHost::OnFrame(Desktop::Window* window, uint32_t)
{
    if (Mine(window))
    {
        if (!m_frame_ready)
        {
            m_frame_order = m_hub->NextOrder();
        }
        m_frame_ready = true;
    }
}

void WindowHost::OnRelease(Desktop::Window* window)
{
    if ((Mine(window) || PopupOf(window) != nullptr) && m_buffer_wanted)
    {
        RetryNow();
    }
}

void WindowHost::OnPointerEnter(Desktop::Window* window, int32_t x, int32_t y)
{
    if (Point* pointer = PointerOf(window))
    {
        *pointer = {x, y};
        Queue(PointerHostEvent(HostEventKind::PointerEnter, window));
    }
}

void WindowHost::OnPointerLeave(Desktop::Window* window)
{
    if (PointerOf(window) != nullptr)
    {
        Queue(PointerHostEvent(HostEventKind::PointerLeave, window));
    }
}

void WindowHost::OnPointerMotion(Desktop::Window* window, int32_t x, int32_t y, uint32_t)
{
    if (Point* pointer = PointerOf(window))
    {
        *pointer = {x, y};
        Queue(PointerHostEvent(HostEventKind::PointerMove, window));
    }
}

void WindowHost::OnPointerButton(Desktop::Window* window, uint32_t button, bool pressed, uint32_t,
                                 uint32_t modifiers)
{
    if (PointerOf(window) == nullptr)
    {
        return;
    }
    m_modifiers = ClientModifiers(modifiers);
    HostEvent event = PointerHostEvent(HostEventKind::PointerButton, window);
    switch (button)
    {
    case ButtonLeft:
        event.button = Button::Left;
        break;
    case ButtonRight:
        event.button = Button::Right;
        break;
    case ButtonMiddle:
        event.button = Button::Middle;
        break;
    case ButtonSide:
    case ButtonBack:
        event.button = Button::Back;
        break;
    default:
        return;
    }
    event.pressed = pressed;
    Queue(event);
}

void WindowHost::OnPointerScroll(Desktop::Window* window, int32_t horizontal, int32_t vertical,
                                 uint32_t)
{
    if (PointerOf(window) != nullptr)
    {
        HostEvent event = PointerHostEvent(HostEventKind::PointerScroll, window);
        event.scroll_x = horizontal;
        // The wire counts notches up, the toolkit down.
        event.scroll_y = Negated(vertical);
        Queue(event);
    }
}

bool WindowHost::StartDrag(const DragData& data)
{
    return m_hub->StartDrag(*this, data);
}

void WindowHost::SetDropTypes(const std::string& extensions)
{
    m_connection.DragTypes(m_window, extensions);
}

void WindowHost::AcceptDrag(uint32_t drag, uint32_t action)
{
    // A layer host's surface is not m_window.
    if (m_surface != nullptr)
    {
        m_connection.DragAccept(*m_surface, drag, action);
    }
}

void WindowHost::OnDragOver(Desktop::Window* window, const DragInfo& info, Point position)
{
    if (!Mine(window))
    {
        return;
    }
    HostEvent event;
    event.kind = HostEventKind::DragOver;
    event.drag = info;
    event.drag.modifiers = ClientModifiers(info.modifiers);
    event.position = position;
    Queue(event);
}

void WindowHost::OnDragLeave(Desktop::Window* window)
{
    if (!Mine(window))
    {
        return;
    }
    HostEvent event;
    event.kind = HostEventKind::DragLeave;
    Queue(event);
}

void WindowHost::QueueDrop(const DragInfo& info, Point position, uint32_t action,
                           std::shared_ptr<const DropData> drop)
{
    HostEvent event;
    event.kind = HostEventKind::Drop;
    event.drag = info;
    event.drag.modifiers = ClientModifiers(info.modifiers);
    event.position = position;
    event.drag_action = action;
    event.drop = std::move(drop);
    Queue(event);
}

void WindowHost::QueueDragEnd(uint32_t action)
{
    HostEvent event;
    event.kind = HostEventKind::DragEnd;
    event.drag_action = action;
    Queue(event);
}

void WindowHost::OnPopupDone(Desktop::Window* popup)
{
    if (Mine(popup))
    {
        HostEvent event;
        event.kind = HostEventKind::LayerDone;
        Queue(event);
        return;
    }
    if (const SurfaceHost* surface = SurfaceOf(popup); surface != nullptr)
    {
        HostEvent event;
        event.kind = HostEventKind::PopupDone;
        event.surface = surface;
        Queue(event);
    }
}

void WindowHost::OnKeyEnter(Desktop::Window* window, uint32_t modifiers)
{
    if (Mine(window))
    {
        m_modifiers = ClientModifiers(modifiers);
        HostEvent event;
        event.kind = HostEventKind::KeyFocus;
        event.pressed = true;
        Queue(event);
    }
}

void WindowHost::OnKeyLeave(Desktop::Window* window)
{
    if (Mine(window))
    {
        HostEvent event;
        event.kind = HostEventKind::KeyFocus;
        event.pressed = false;
        Queue(event);
    }
}

void WindowHost::OnKey(Desktop::Window* window, uint32_t code, uint32_t kind, uint32_t modifiers,
                       uint32_t)
{
    if (!Mine(window) || code > std::numeric_limits<uint16_t>::max())
    {
        return;
    }
    m_modifiers = ClientModifiers(modifiers);
    HostEvent event;
    event.kind = HostEventKind::Key;
    event.key.code = static_cast<uint16_t>(code);
    event.key.modifiers = m_modifiers;
    switch (kind)
    {
    case Wire::KeyPress:
        event.key.action = KeyAction::Press;
        break;
    case Wire::KeyRepeat:
        event.key.action = KeyAction::Repeat;
        break;
    default:
        event.key.action = KeyAction::Release;
        break;
    }
    Queue(event);
}

} // namespace FeatherOS::UI
