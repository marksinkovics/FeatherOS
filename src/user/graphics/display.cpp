#include "display.h"

#include "display_backend.h"
#include "libc/include/featheros/framebuffer.h"
#include "region.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <unistd.h>

namespace FeatherOS::Graphics
{

namespace
{

int SystemOpen(const char* path)
{
    return open(path, O_RDWR | O_NONBLOCK);
}

int SystemControl(int descriptor, unsigned long request, void* argument)
{
    return ioctl(descriptor, request, argument);
}

long SystemRead(int descriptor, void* buffer, size_t length)
{
    return static_cast<long>(read(descriptor, buffer, length));
}

int SystemPoll(int descriptor, int timeout_ms)
{
    pollfd events = {descriptor, POLLIN, 0};
    return poll(&events, 1, timeout_ms);
}

int SystemClose(int descriptor)
{
    return close(descriptor);
}

const System RealSystem = {SystemOpen, SystemControl, SystemRead, SystemPoll, SystemClose};

EventKind DecodeKind(uint8_t kind)
{
    switch (kind)
    {
    case FB_EVENT_RELEASE:
        return EventKind::Release;
    case FB_EVENT_PRESS:
        return EventKind::Press;
    case FB_EVENT_REPEAT:
        return EventKind::Repeat;
    case FB_EVENT_SHOWN:
        return EventKind::Shown;
    case FB_EVENT_HIDDEN:
        return EventKind::Hidden;
    case FB_EVENT_RESIZED:
        return EventKind::Resized;
    default:
        return EventKind::Unknown;
    }
}

WindowBackendFactory WindowFactory = nullptr;

class FramebufferBackend final : public DisplayBackend
{
public:
    explicit FramebufferBackend(const System* system) : m_system(system) {}

    ~FramebufferBackend() override
    {
        Close();
    }

    Status Open(int32_t* width, int32_t* height, uint32_t* console) override
    {
        const int descriptor = m_system->Open("/dev/fb0");
        if (descriptor < 0)
        {
            return Fail(Status::OpenFailed);
        }
        fb_info info = {};
        if (m_system->Control(descriptor, FB_GET_INFO, &info) != 0)
        {
            const Status status = Fail(Status::InfoFailed);
            m_system->Close(descriptor);
            return status;
        }
        m_descriptor = descriptor;
        *width = static_cast<int32_t>(info.width);
        *height = static_cast<int32_t>(info.height);
        *console = info.console;
        return Status::Ok;
    }

    Status Start(uint32_t acquire_flags) override
    {
        if (m_system->Control(m_descriptor, FB_ACQUIRE,
                              reinterpret_cast<void*>(static_cast<uintptr_t>(acquire_flags))) != 0)
        {
            const Status status = Fail(Status::AcquireFailed);
            Abandon();
            return status;
        }
        m_acquired = true;
        m_next_event = 0;
        m_event_count = 0;
        return Status::Ok;
    }

    void Close() override
    {
        if (m_descriptor < 0)
        {
            return;
        }
        if (m_acquired)
        {
            m_system->Control(m_descriptor, FB_RELEASE, nullptr);
        }
        Abandon();
    }

    Status Present(const Surface& screen, const Rectangle* areas, size_t count) override
    {
        const auto stride = static_cast<uint32_t>(screen.Width());
        for (size_t index = 0; index < count; ++index)
        {
            const Rectangle& area = areas[index];
            fb_present request = {};
            request.pixels = screen.Pixels() + static_cast<size_t>(area.y) * stride +
                             static_cast<size_t>(area.x);
            request.stride = stride;
            request.x = area.x;
            request.y = area.y;
            request.width = static_cast<uint32_t>(area.width);
            request.height = static_cast<uint32_t>(area.height);
            if (m_system->Control(m_descriptor, FB_PRESENT, &request) != 0)
            {
                return Fail(Status::PresentFailed);
            }
        }
        return Status::Ok;
    }

    Status WaitEvent(int32_t timeout_ms, Event* event) override
    {
        if (m_next_event == m_event_count)
        {
            const int ready = m_system->Poll(m_descriptor, timeout_ms);
            if (ready < 0)
            {
                return errno == EINTR ? Status::Interrupted : Fail(Status::ReadFailed);
            }
            if (ready == 0)
            {
                return Status::Timeout;
            }
            fb_event raw[EventBatch];
            const long length = m_system->Read(m_descriptor, raw, sizeof(raw));
            if (length < 0)
            {
                if (errno == EAGAIN)
                {
                    return Status::Timeout;
                }
                return errno == EINTR ? Status::Interrupted : Fail(Status::ReadFailed);
            }
            if (length == 0 || static_cast<size_t>(length) % sizeof(fb_event) != 0)
            {
                m_error = EIO;
                return Status::ReadFailed;
            }
            m_next_event = 0;
            m_event_count = static_cast<uint32_t>(static_cast<size_t>(length) / sizeof(fb_event));
            for (uint32_t index = 0; index < m_event_count; ++index)
            {
                m_events[index] = {DecodeKind(raw[index].kind), raw[index].modifiers,
                                   raw[index].code, raw[index].time_ms};
            }
        }
        if (event != nullptr)
        {
            *event = m_events[m_next_event];
        }
        ++m_next_event;
        return Status::Ok;
    }

    Status Query(int32_t* width, int32_t* height) override
    {
        fb_info info = {};
        if (m_system->Control(m_descriptor, FB_GET_INFO, &info) != 0)
        {
            return Fail(Status::InfoFailed);
        }
        *width = static_cast<int32_t>(info.width);
        *height = static_cast<int32_t>(info.height);
        return Status::Ok;
    }

    Status ListModes(Modes* modes) override
    {
        fb_modes raw = {};
        if (m_system->Control(m_descriptor, FB_GET_MODES, &raw) != 0)
        {
            return Fail(Status::ModeFailed);
        }
        modes->count = raw.count < MaximumModes ? raw.count : MaximumModes;
        modes->changeable = raw.changeable != 0;
        for (uint32_t index = 0; index < modes->count; ++index)
        {
            modes->modes[index] = {static_cast<int32_t>(raw.modes[index].width),
                                   static_cast<int32_t>(raw.modes[index].height)};
        }
        return Status::Ok;
    }

    Status SetMode(int32_t width, int32_t height) override
    {
        const fb_mode request = {static_cast<uint32_t>(width), static_cast<uint32_t>(height)};
        if (m_system->Control(m_descriptor, FB_SET_MODE, const_cast<fb_mode*>(&request)) != 0)
        {
            return Fail(Status::ModeFailed);
        }
        return Status::Ok;
    }

    Status DroppedEvents(uint32_t* count) override
    {
        fb_info info = {};
        if (m_system->Control(m_descriptor, FB_GET_INFO, &info) != 0)
        {
            return Fail(Status::InfoFailed);
        }
        *count = info.dropped_events;
        return Status::Ok;
    }

    int Descriptor() const override
    {
        return m_descriptor;
    }
    int Error() const override
    {
        return m_error;
    }

private:
    static constexpr uint32_t EventBatch = 16;

    Status Fail(Status status)
    {
        m_error = errno;
        return status;
    }

    void Abandon()
    {
        m_system->Close(m_descriptor);
        m_descriptor = -1;
        m_acquired = false;
    }

    const System* m_system;
    int m_descriptor = -1;
    int m_error = 0;
    bool m_acquired = false;
    Event m_events[EventBatch] = {};
    uint32_t m_next_event = 0;
    uint32_t m_event_count = 0;
};

} // namespace

Status DisplayBackend::Query(int32_t*, int32_t*)
{
    return Status::InfoFailed;
}

Status DisplayBackend::ListModes(Modes* modes)
{
    modes->count = 0;
    modes->changeable = false;
    return Status::Ok;
}

Status DisplayBackend::SetMode(int32_t, int32_t)
{
    errno = EINVAL;
    return Status::ModeFailed;
}

void SetWindowBackendFactory(WindowBackendFactory factory)
{
    WindowFactory = factory;
}

const System* DefaultSystem()
{
    return &RealSystem;
}

Display::Display() : Display(&RealSystem) {}

Display::Display(const System* system)
    : m_system(system), m_backend(nullptr), m_open(false), m_error(0), m_console(0), m_screen(0, 0),
      m_dirty(0, 0)
{
}

// Swift imports a type only when it can be moved; the moved-from Display is closed.
Display::Display(Display&& other) noexcept
    : m_system(other.m_system), m_backend(other.m_backend), m_open(other.m_open),
      m_error(other.m_error), m_console(other.m_console),
      m_screen(static_cast<Surface&&>(other.m_screen)), m_dirty(other.m_dirty)
{
    other.m_backend = nullptr;
    other.m_open = false;
}

Display::~Display()
{
    Close();
    delete m_backend;
}

Status Display::Note(Status status)
{
    if (status != Status::Ok && status != Status::Timeout && status != Status::Interrupted &&
        status != Status::NotOpen)
    {
        m_error = m_backend->Error();
    }
    return status;
}

// A console is the controlling terminal's number from FB_GET_INFO: 0 on a pseudo-terminal or
// without one, which is also when FB_ACQUIRE could not succeed.
bool Display::OnConsole() const
{
    const int descriptor = m_system->Open("/dev/fb0");
    if (descriptor < 0)
    {
        return false;
    }
    fb_info info = {};
    const bool known = m_system->Control(descriptor, FB_GET_INFO, &info) == 0;
    m_system->Close(descriptor);
    return known && info.console != 0;
}

Status Display::Open()
{
    return Open(0);
}

Status Display::Open(uint32_t acquire_flags)
{
    if (IsOpen())
    {
        return Status::Ok;
    }
    delete m_backend;
    m_backend = nullptr;
    int32_t width = 0;
    int32_t height = 0;
    uint32_t console = 0;
    if (WindowFactory != nullptr && !OnConsole())
    {
        DisplayBackend* window = WindowFactory();
        if (window != nullptr && window->Open(&width, &height, &console) == Status::Ok)
        {
            m_backend = window;
        }
        else
        {
            delete window;
        }
    }
    if (m_backend == nullptr)
    {
        m_backend = new FramebufferBackend(m_system);
        const Status opened = m_backend->Open(&width, &height, &console);
        if (opened != Status::Ok)
        {
            return Note(opened);
        }
    }
    Surface screen(width, height);
    if (!screen.Valid())
    {
        m_backend->Close();
        m_error = ENOMEM;
        return Status::OutOfMemory;
    }
    const Status started = m_backend->Start(acquire_flags);
    if (started != Status::Ok)
    {
        return Note(started);
    }
    m_open = true;
    m_console = console;
    m_screen = static_cast<Surface&&>(screen);
    m_dirty = DirtyRegion(m_screen.Width(), m_screen.Height());
    return Status::Ok;
}

void Display::Close()
{
    if (!m_open)
    {
        return;
    }
    m_backend->Close();
    m_open = false;
    m_dirty.Clear();
}

bool Display::IsOpen() const
{
    return m_open;
}

int32_t Display::Width() const
{
    return m_screen.Width();
}

int32_t Display::Height() const
{
    return m_screen.Height();
}

uint32_t Display::Console() const
{
    return m_console;
}

int Display::Descriptor() const
{
    return m_open ? m_backend->Descriptor() : -1;
}

int Display::Error() const
{
    return m_error;
}

Surface* Display::Screen()
{
    return &m_screen;
}

void Display::Invalidate(int32_t x, int32_t y, int32_t width, int32_t height)
{
    m_dirty.Add(x, y, width, height);
}

void Display::InvalidateAll()
{
    m_dirty.AddAll();
}

Status Display::Present()
{
    if (!IsOpen())
    {
        return Status::NotOpen;
    }
    Rectangle areas[DirtyRegion::Capacity];
    const uint32_t count = m_dirty.Count();
    for (uint32_t index = 0; index < count; ++index)
    {
        areas[index] = m_dirty.At(index);
    }
    const Status status = Note(m_backend->Present(m_screen, areas, count));
    if (status == Status::Ok)
    {
        m_dirty.Clear();
    }
    return status;
}

Status Display::Present(const Region& region)
{
    if (!IsOpen())
    {
        return Status::NotOpen;
    }
    Region visible = region;
    visible.Intersect(Rectangle{0, 0, m_screen.Width(), m_screen.Height()});
    if (visible.RectangleCount() > MaxPresentRectangles)
    {
        const Rectangle bounds = visible.Bounds();
        return Note(m_backend->Present(m_screen, &bounds, 1));
    }
    Rectangle areas[MaxPresentRectangles];
    for (size_t index = 0; index < visible.RectangleCount(); ++index)
    {
        areas[index] = visible.RectangleAt(index);
    }
    return Note(m_backend->Present(m_screen, areas, visible.RectangleCount()));
}

Status Display::WaitEvent(int32_t timeout_ms, Event* event)
{
    if (!IsOpen())
    {
        return Status::NotOpen;
    }
    const Status status = Note(m_backend->WaitEvent(timeout_ms, event));
    if (status == Status::Ok && event != nullptr && event->kind == EventKind::Resized)
    {
        return Follow();
    }
    return status;
}

Status Display::Follow()
{
    int32_t width = 0;
    int32_t height = 0;
    const Status queried = Note(m_backend->Query(&width, &height));
    if (queried != Status::Ok)
    {
        return queried;
    }
    Surface screen(width, height);
    if (!screen.Valid())
    {
        m_error = ENOMEM;
        return Status::OutOfMemory;
    }
    m_screen = static_cast<Surface&&>(screen);
    m_dirty = DirtyRegion(m_screen.Width(), m_screen.Height());
    m_dirty.AddAll();
    return Status::Ok;
}

Status Display::ListModes(Modes* modes)
{
    if (!IsOpen())
    {
        return Status::NotOpen;
    }
    return Note(m_backend->ListModes(modes));
}

Status Display::SetMode(int32_t width, int32_t height)
{
    if (!IsOpen())
    {
        return Status::NotOpen;
    }
    return Note(m_backend->SetMode(width, height));
}

Status Display::DroppedEvents(uint32_t* count)
{
    if (!IsOpen())
    {
        return Status::NotOpen;
    }
    return Note(m_backend->DroppedEvents(count));
}

} // namespace FeatherOS::Graphics
