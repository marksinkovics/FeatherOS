#include "application.h"

#include "keymap.h"
#include "tokens.h"

#include <algorithm>
#include <limits>
#include <utility>

namespace FeatherOS::UI
{

class Application::Events final : public AppHandler
{
public:
    explicit Events(Application& application) : m_application(application) {}

    void Forward(Desktop::ShellListener* listener)
    {
        m_shell = listener;
    }

    void OnQuitRequested() override
    {
        Queue(Pending::Kind::Quit, 0, 0);
    }

    void OnOpenWindow() override
    {
        Queue(Pending::Kind::Open, 0, 0);
    }

    void OnMenuChosen(uint32_t serial, uint32_t id) override
    {
        Queue(Pending::Kind::Menu, serial, id);
    }

    void OnNotifyActivated(uint32_t id) override
    {
        Queue(Pending::Kind::Notify, id, 0);
    }

    void OnShellState(const Desktop::Wire::ShellState& state) override
    {
        if (m_shell != nullptr)
        {
            m_shell->OnShellState(state);
        }
    }

    void OnShellWindow(uint32_t window, const Desktop::Wire::ShellWindow& body) override
    {
        if (m_shell != nullptr)
        {
            m_shell->OnShellWindow(window, body);
        }
    }

    void OnShellWindowGone(uint32_t window) override
    {
        if (m_shell != nullptr)
        {
            m_shell->OnShellWindowGone(window);
        }
    }

    void OnShellApp(uint32_t app, const Desktop::Wire::ShellApp& body) override
    {
        if (m_shell != nullptr)
        {
            m_shell->OnShellApp(app, body);
        }
    }

    void OnShellAppGone(uint32_t app) override
    {
        if (m_shell != nullptr)
        {
            m_shell->OnShellAppGone(app);
        }
    }

    void OnShellHint(uint32_t kind, uint32_t value) override
    {
        if (m_shell != nullptr)
        {
            m_shell->OnShellHint(kind, value);
        }
    }

    void OnAppMenuBegin(uint32_t app, const Desktop::Wire::MenuBegin& body) override
    {
        if (m_shell != nullptr)
        {
            m_shell->OnAppMenuBegin(app, body);
        }
    }

    void OnAppMenuItem(uint32_t app, const Desktop::Wire::MenuItem& body) override
    {
        if (m_shell != nullptr)
        {
            m_shell->OnAppMenuItem(app, body);
        }
    }

    void OnAppMenuEnd(uint32_t app, const Desktop::Wire::MenuEnd& body) override
    {
        if (m_shell != nullptr)
        {
            m_shell->OnAppMenuEnd(app, body);
        }
    }

    void OnAppMenuState(uint32_t app, const Desktop::Wire::MenuState& body) override
    {
        if (m_shell != nullptr)
        {
            m_shell->OnAppMenuState(app, body);
        }
    }

    void OnNotification(uint32_t app, const Desktop::Wire::Notify& body) override
    {
        if (m_shell != nullptr)
        {
            m_shell->OnNotification(app, body);
        }
    }

    void OnShortcut(uint32_t id, uint32_t time_ms) override
    {
        if (m_shell != nullptr)
        {
            m_shell->OnShortcut(id, time_ms);
        }
    }

private:
    void Queue(Pending::Kind kind, uint32_t first, uint32_t second)
    {
        m_application.m_pending.push_back({kind, first, second});
        m_application.m_hub.Wake();
    }

    Application& m_application;
    Desktop::ShellListener* m_shell = nullptr;
};

Application::Application(Desktop::Connection& connection)
    : m_connection(connection), m_hub(connection), m_events(std::make_unique<Events>(*this)),
      m_quits_with_last_window(false), m_still(false), m_quit(false), m_disconnected(false)
{
    m_hub.SetAppHandler(m_events.get());
}

Application::~Application()
{
    m_entries.clear();
    m_hub.SetAppHandler(nullptr);
}

bool Application::QuitsWithLastWindow() const
{
    return m_quits_with_last_window;
}

void Application::SetQuitsWithLastWindow(bool quits)
{
    m_quits_with_last_window = quits;
    SendFlags();
}

void Application::SetStill(bool still)
{
    m_still = still;
}

void Application::SetOpensWindows(std::function<void()> handler)
{
    m_open_handler = std::move(handler);
    SendFlags();
}

void Application::SetQuitRequestedHandler(std::function<void()> handler)
{
    m_quit_handler = std::move(handler);
}

void Application::SetNotifyActivatedHandler(std::function<void(uint32_t)> handler)
{
    m_notify_handler = std::move(handler);
}

void Application::SetShellListener(Desktop::ShellListener* listener)
{
    m_events->Forward(listener);
}

void Application::SendFlags()
{
    uint32_t flags = 0;
    if (m_open_handler)
    {
        flags |= Desktop::Wire::AppOpensWindows;
    }
    if (m_quits_with_last_window)
    {
        flags |= Desktop::Wire::AppQuitsWithLastWindow;
    }
    m_connection.SetAppFlags(flags);
}

bool Application::SetMenus(const MenuBarModel& menus)
{
    namespace Wire = Desktop::Wire;
    const uint32_t serial = ++m_menu_serial;
    const std::vector<Wire::MenuItem> items = menus.Export(serial);
    m_menus = menus;
    bool sent = m_connection.MenuBegin(serial, static_cast<uint32_t>(items.size()));
    for (const Wire::MenuItem& item : items)
    {
        sent = m_connection.MenuItem(item) && sent;
    }
    return m_connection.MenuEnd(serial) && sent;
}

uint32_t Application::MenuSerial() const
{
    return m_menu_serial;
}

ConnectionHub& Application::Hub()
{
    return m_hub;
}

Window* Application::GetWindow() const
{
    return m_entries.empty() ? nullptr : m_entries.front()->window.get();
}

WindowHost* Application::GetHost() const
{
    return m_entries.empty() ? nullptr : m_entries.front()->host.get();
}

size_t Application::WindowCount() const
{
    return m_entries.size();
}

Window* Application::WindowAt(size_t index) const
{
    return index < m_entries.size() ? m_entries[index]->window.get() : nullptr;
}

WindowHost* Application::HostOf(const Window* window) const
{
    const Entry* entry = EntryOf(window);
    return entry == nullptr ? nullptr : entry->host.get();
}

LayerHost* Application::LayerOf(const Window* window) const
{
    const Entry* entry = EntryOf(window);
    return entry == nullptr ? nullptr : entry->layer;
}

Application::Entry* Application::EntryOf(const WindowHost* host) const
{
    for (const auto& entry : m_entries)
    {
        if (entry->host.get() == host)
        {
            return entry.get();
        }
    }
    return nullptr;
}

Application::Entry* Application::EntryOf(const Window* window) const
{
    for (const auto& entry : m_entries)
    {
        if (entry->window.get() == window)
        {
            return entry.get();
        }
    }
    return nullptr;
}

bool Application::Disconnected() const
{
    return m_disconnected;
}

void Application::Quit()
{
    m_quit = true;
}

void Application::ApplyTheme(Entry& entry, ThemeId theme, AccentId accent, bool reduce_motion)
{
    entry.window->SetReduceMotion(reduce_motion || m_still);
    entry.window->SetTheme(WithAccent(BaseTheme(theme), accent));
}

Window* Application::Adopt(std::unique_ptr<WindowHost> host)
{
    auto entry = std::make_unique<Entry>();
    entry->host = std::move(host);
    entry->window = std::make_unique<Window>(*entry->host);
    Entry* raw = entry.get();
    raw->window->SetTextSource(&KeyToCodePoint);
    raw->window->SetCloseHandler([raw] { raw->close_requested = true; });
    ThemeId theme = ThemeId::Dusk;
    AccentId accent = AccentId::Default;
    bool reduce_motion = false;
    raw->host->CurrentTheme(&theme, &accent, &reduce_motion);
    ApplyTheme(*raw, theme, accent, reduce_motion);
    m_entries.push_back(std::move(entry));
    return raw->window.get();
}

Window* Application::OpenWindow(const char* title, Size size)
{
    if (m_entries.size() >= MaxWindows)
    {
        return nullptr;
    }
    auto host = std::make_unique<WindowHost>(m_hub);
    if (!host->Open(size))
    {
        return nullptr;
    }
    host->SetTitle(title);
    return Adopt(std::move(host));
}

Window* Application::OpenLayer(const Desktop::Wire::SetLayer& placement, Size size,
                               Graphics::PixelFormat format)
{
    if (m_entries.size() >= MaxWindows)
    {
        return nullptr;
    }
    auto host = std::make_unique<LayerHost>(m_hub);
    if (!host->Open(placement, size, format))
    {
        return nullptr;
    }
    LayerHost* layer = host.get();
    Window* window = Adopt(std::move(host));
    window->GetRoot().SetTransparent(format == Graphics::PixelFormat::PremultipliedArgb);
    EntryOf(window)->layer = layer;
    return window;
}

bool Application::Close(Window* window)
{
    Entry* entry = EntryOf(window);
    if (entry == nullptr)
    {
        return false;
    }
    entry->close_requested = true;
    return true;
}

bool Application::Closing(const Entry& entry) const
{
    return entry.close_requested || entry.window->Quitting();
}

void Application::SweepClosed()
{
    const size_t before = m_entries.size();
    std::erase_if(m_entries,
                  [this](const std::unique_ptr<Entry>& entry) { return Closing(*entry); });
    if (before != 0 && m_entries.empty() && m_quits_with_last_window)
    {
        m_quit = true;
    }
}

void Application::ProcessPending()
{
    while (!m_pending.empty() && !m_quit)
    {
        const std::vector<Pending> batch = std::move(m_pending);
        m_pending.clear();
        for (const Pending& event : batch)
        {
            switch (event.kind)
            {
            case Pending::Kind::Quit:
                if (m_quit_handler)
                {
                    m_quit_handler();
                }
                else
                {
                    Quit();
                }
                break;
            case Pending::Kind::Open:
                if (m_open_handler)
                {
                    m_open_handler();
                }
                break;
            case Pending::Kind::Menu:
                if (m_menus.has_value() && event.first == m_menu_serial)
                {
                    m_menus->Choose(event.second);
                }
                break;
            case Pending::Kind::Notify:
                if (m_notify_handler)
                {
                    m_notify_handler(event.first);
                }
                break;
            }
        }
    }
}

int Application::Run()
{
    while (!m_quit && !m_disconnected)
    {
        ProcessPending();
        if (m_quit)
        {
            break;
        }
        if (m_entries.empty())
        {
            if (m_quits_with_last_window)
            {
                break;
            }
            // No window listens, so only the end of the connection and the events that are the
            // program's own matter.
            WindowHost* host = nullptr;
            HostEvent event;
            m_hub.Wait(std::numeric_limits<uint64_t>::max(), &host, &event);
            m_disconnected = m_hub.Ended();
            continue;
        }
        uint64_t deadline = std::numeric_limits<uint64_t>::max();
        const uint64_t now = m_hub.NowMs();
        // A handler that opens a window grows the list, so the loop counts as it goes.
        for (size_t index = 0; index < m_entries.size(); ++index)
        {
            Entry& entry = *m_entries[index];
            entry.window->Run(now);
            uint64_t due = std::numeric_limits<uint64_t>::max();
            if (!Closing(entry) && entry.window->NextTimerDeadline(&due))
            {
                deadline = std::min(deadline, due);
            }
        }
        SweepClosed();
        if (m_quit || m_entries.empty() || !m_pending.empty())
        {
            continue;
        }
        WindowHost* host = nullptr;
        HostEvent event;
        if (m_hub.Wait(deadline, &host, &event))
        {
            Entry* entry = EntryOf(host);
            if (entry != nullptr && !Closing(*entry))
            {
                if (event.kind == HostEventKind::Disconnected)
                {
                    m_disconnected = true;
                }
                if (event.kind == HostEventKind::ThemeChanged)
                {
                    ApplyTheme(*entry, event.theme, event.accent, event.reduce_motion);
                }
                else
                {
                    entry->window->Dispatch(event, m_hub.NowMs());
                }
            }
        }
        SweepClosed();
    }
    return m_disconnected ? 1 : 0;
}

} // namespace FeatherOS::UI
