#include "application.h"

#include "clipboard.h"
#include "document.h"
#include "keymap.h"
#include "portal_client.h"
#include "tokens.h"

#include "user/desktop/session/gate.h"

#include <string.h>

#include <algorithm>
#include <deque>
#include <limits>
#include <utility>

namespace FeatherOS::UI
{

std::vector<std::unique_ptr<Document>> LaunchDocuments(size_t limit)
{
    static bool taken = false;
    std::vector<std::unique_ptr<Document>> documents;
    if (taken)
    {
        return documents;
    }
    taken = true;
    const Desktop::Session::GateLaunch& launch = Desktop::Session::LaunchedWith();
    for (size_t index = 0; index < launch.documents.size(); ++index)
    {
        std::unique_ptr<Document> document = DocumentFactory::FromDescriptor(
            Desktop::Session::FirstDocumentDescriptor + static_cast<int>(index),
            launch.documents[index], limit);
        if (document != nullptr)
        {
            documents.push_back(std::move(document));
        }
    }
    return documents;
}

class Application::Events final : public AppHandler, public ClipboardRemote
{
public:
    explicit Events(Application& application) : m_application(application) {}

    void Forward(Desktop::ShellListener* listener)
    {
        m_shell = listener;
    }

    void OnReconnected() override
    {
        m_application.Reannounce();
    }

    void OnQuitRequested() override
    {
        Queue(Pending::Kind::Quit, 0, 0);
    }

    void OnOpenWindow() override
    {
        Queue(Pending::Kind::Open, 0, 0);
    }

    void OnOpenDocument(const Desktop::Wire::OpenDocument& document) override
    {
        if (!m_application.m_document_handler || m_documents.size() >= MaxWindows)
        {
            m_application.m_connection.DocumentDropped();
            return;
        }
        m_documents.emplace_back(
            document.grant,
            std::string(document.text, strnlen(document.text, sizeof(document.text))));
        Queue(Pending::Kind::Document, 0, 0);
    }

    std::pair<uint32_t, std::string> TakeDocument()
    {
        std::pair<uint32_t, std::string> next = std::move(m_documents.front());
        m_documents.pop_front();
        return next;
    }

    void OnMenuChosen(uint32_t serial, uint32_t id) override
    {
        Queue(Pending::Kind::Menu, serial, id);
    }

    void OnNotifyActivated(uint32_t id) override
    {
        Queue(Pending::Kind::Notify, id, 0);
    }

    void OnClipboardData(const Desktop::Wire::ClipboardSet& chunk) override
    {
        if (chunk.serial != m_asked)
        {
            return;
        }
        if (m_assembly.Add(chunk, static_cast<int64_t>(m_application.m_hub.NowMs())) ==
            Desktop::Wire::ClipboardAssembly::Result::Complete)
        {
            m_answer.kind = m_assembly.Kind();
            m_answer.bytes = m_assembly.Take();
            Queue(Pending::Kind::Clipboard, 0, 0);
        }
    }

    void OnSettingChanged(const Desktop::Wire::SettingValue& value) override
    {
        if (!m_application.m_setting_handler || m_settings.size() >= MaxQueuedSettings)
        {
            return;
        }
        m_settings.emplace_back(value.serial, value.text);
        Queue(Pending::Kind::Setting, 0, 0);
    }

    void OnModes(const Desktop::Wire::Modes& modes) override
    {
        if (m_application.m_modes_handler && m_display.size() < MaxQueuedDisplay)
        {
            m_display.push_back({true, modes, {}});
            Queue(Pending::Kind::Display, 0, 0);
        }
    }

    void OnModeResult(const Desktop::Wire::ModeResult& result) override
    {
        if (m_application.m_mode_result_handler && m_display.size() < MaxQueuedDisplay)
        {
            m_display.push_back({false, {}, result});
            Queue(Pending::Kind::Display, 0, 0);
        }
    }

    struct DisplayNote
    {
        bool list;
        Desktop::Wire::Modes modes;
        Desktop::Wire::ModeResult result;
    };

    DisplayNote TakeDisplay()
    {
        DisplayNote next = m_display.front();
        m_display.pop_front();
        return next;
    }

    std::pair<uint32_t, std::string> TakeSetting()
    {
        std::pair<uint32_t, std::string> next = std::move(m_settings.front());
        m_settings.pop_front();
        return next;
    }

    ClipboardContent TakeAnswer()
    {
        return std::exchange(m_answer, ClipboardContent());
    }

    void Ask() override
    {
        m_asked = ++m_serial;
        m_assembly.Reset();
        m_application.m_connection.ClipboardGet(m_asked);
    }

    void NotShared() override
    {
        for (const std::unique_ptr<Entry>& entry : m_application.m_entries)
        {
            if (entry->window != nullptr && entry->window->HasKeyboard())
            {
                entry->window->ShowToast(GlyphId::Warning, "Copy not shared",
                                         "Other apps cannot paste this copy");
                return;
            }
        }
    }

    // Chunks go only into room: the connection ends when its queue passes its bound, and a text of
    // 64 KiB is more than the queue holds.
    bool Send(Desktop::Wire::ClipboardKind kind, std::string_view text) override
    {
        const uint32_t kind_bits = static_cast<uint32_t>(kind) << Desktop::Wire::ClipboardKindShift;
        Desktop::Connection& connection = m_application.m_connection;
        const uint32_t serial = ++m_serial;
        size_t offset = 0;
        do
        {
            if (connection.QueuedBytes() + Desktop::Wire::MaxMessageSize >
                Desktop::Connection::MaxQueuedBytes / 2)
            {
                connection.Flush(ClipboardRoomMs);
                if (connection.QueuedBytes() + Desktop::Wire::MaxMessageSize >
                    Desktop::Connection::MaxQueuedBytes / 2)
                {
                    return false;
                }
            }
            Desktop::Wire::ClipboardSet chunk = {};
            chunk.serial = serial;
            const size_t take =
                std::min<size_t>(Desktop::Wire::ClipboardChunkLength, text.size() - offset);
            chunk.length = static_cast<uint32_t>(take);
            std::copy_n(text.data() + offset, take, chunk.text);
            const bool last = offset + take == text.size();
            chunk.flags = (offset == 0 ? Desktop::Wire::ClipboardFirst : 0U) |
                          (last ? Desktop::Wire::ClipboardLast : 0U) | kind_bits;
            if (!connection.ClipboardSet(chunk))
            {
                return false;
            }
            offset += take;
        } while (offset < text.size());
        return true;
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

    void OnAppSetting(uint32_t app, const Desktop::Wire::SettingSet& body) override
    {
        if (m_shell != nullptr)
        {
            m_shell->OnAppSetting(app, body);
        }
    }

    void OnShortcut(uint32_t id, uint32_t time_ms) override
    {
        if (m_shell != nullptr)
        {
            m_shell->OnShortcut(id, time_ms);
        }
    }

    void OnBackgroundPress(const Desktop::Wire::BackgroundPress& body) override
    {
        if (m_shell != nullptr)
        {
            m_shell->OnBackgroundPress(body);
        }
    }

private:
    void Queue(Pending::Kind kind, uint32_t first, uint32_t second)
    {
        m_application.m_pending.push_back({kind, first, second});
        m_application.m_hub.Wake();
    }

    static constexpr int ClipboardRoomMs = 250;
    static constexpr size_t MaxQueuedSettings = 64;
    static constexpr size_t MaxQueuedDisplay = 16;

    Application& m_application;
    Desktop::ShellListener* m_shell = nullptr;
    uint32_t m_serial = 0;
    uint32_t m_asked = 0;
    Desktop::Wire::ClipboardAssembly m_assembly;
    ClipboardContent m_answer;
    std::deque<std::pair<uint32_t, std::string>> m_settings;
    std::deque<DisplayNote> m_display;
    std::deque<std::pair<uint32_t, std::string>> m_documents;
};

Application::Application(Desktop::Connection& connection)
    : m_connection(connection), m_hub(connection), m_events(std::make_unique<Events>(*this)),
      m_quits_with_last_window(false), m_still(false), m_quit(false), m_disconnected(false)
{
    m_hub.SetAppHandler(m_events.get());
    m_connection.SetReconnect(true);
    Clipboard::SetRemote(m_events.get());
}

Application::~Application()
{
    Clipboard::SetRemote(nullptr);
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

void Application::SetOpensWindows(std::function<void(std::string_view)> handler)
{
    m_note_handler = std::move(handler);
    SendFlags();
}

void Application::SetDocumentHandler(
    std::function<void(std::string_view, std::unique_ptr<Document>)> handler, size_t limit)
{
    m_document_handler = std::move(handler);
    m_document_limit = limit;
    SendFlags();
}

void Application::SetWindowClosedHandler(std::function<void(Window*)> handler)
{
    m_closed_handler = std::move(handler);
}

void Application::Deliver(uint32_t grant, const std::string& text)
{
    if (grant == 0)
    {
        m_document_handler(text, nullptr);
        return;
    }
#ifndef FEATHEROS_DOCUMENT_HOST_USER
    std::string name;
    const int descriptor = TakeDroppedFile(grant, &name);
    if (descriptor < 0)
    {
        return;
    }
    std::unique_ptr<Document> document =
        DocumentFactory::FromHeld(descriptor, name, m_document_limit);
    if (document != nullptr)
    {
        m_document_handler({}, std::move(document));
    }
#endif
}

void Application::SetQuitRequestedHandler(std::function<bool()> handler)
{
    m_quit_handler = std::move(handler);
}

void Application::SetNotifyActivatedHandler(std::function<void(uint32_t)> handler)
{
    m_notify_handler = std::move(handler);
}

void Application::SetTick(uint32_t interval_ms, std::function<void()> tick)
{
    m_tick = std::move(tick);
    m_tick_interval = interval_ms;
    m_tick_due = 0;
}

void Application::SetSettingChangedHandler(
    std::function<void(uint32_t serial, std::string_view text)> handler)
{
    m_setting_handler = std::move(handler);
}

void Application::SetModeHandlers(std::function<void(const Desktop::Wire::Modes&)> modes,
                                  std::function<void(const Desktop::Wire::ModeResult&)> result)
{
    m_modes_handler = std::move(modes);
    m_mode_result_handler = std::move(result);
}

void Application::SetShellListener(Desktop::ShellListener* listener)
{
    m_events->Forward(listener);
}

void Application::SendFlags()
{
    uint32_t flags = 0;
    if (m_open_handler || m_note_handler)
    {
        flags |= Desktop::Wire::AppOpensWindows;
    }
    if (m_quits_with_last_window)
    {
        flags |= Desktop::Wire::AppQuitsWithLastWindow;
    }
    if (m_document_handler)
    {
        flags |= Desktop::Wire::AppTakesDocuments;
    }
    m_connection.SetAppFlags(flags);
}

namespace
{

bool SameMenuList(const std::vector<Desktop::Wire::MenuItem>& a,
                  const std::vector<Desktop::Wire::MenuItem>& b)
{
    if (a.empty() || a.size() != b.size())
    {
        return false;
    }
    for (size_t at = 0; at < a.size(); ++at)
    {
        const Desktop::Wire::MenuItem& left = a[at];
        const Desktop::Wire::MenuItem& right = b[at];
        if (left.index != right.index || left.menu != right.menu || left.kind != right.kind ||
            left.flags != right.flags || left.id != right.id || left.glyph != right.glyph ||
            strncmp(left.text, right.text, Desktop::Wire::MenuTextLength) != 0)
        {
            return false;
        }
    }
    return true;
}

} // namespace

void Application::Reannounce()
{
    SendFlags();
    if (m_menus.has_value())
    {
        m_sent_menu.clear();
        const MenuBarModel menus = *m_menus;
        SetMenus(menus);
    }
}

bool Application::SetMenus(const MenuBarModel& menus)
{
    namespace Wire = Desktop::Wire;
    const uint32_t serial = m_menu_serial + 1;
    const std::vector<Wire::MenuItem> items = menus.Export(serial);
    m_menus = menus;
    // A choice names the serial the shell holds; sending an identical list again (a window
    // regaining the keyboard) would make a choice made meanwhile stale.
    if (SameMenuList(items, m_sent_menu))
    {
        return true;
    }
    m_menu_serial = serial;
    m_sent_menu = items;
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

uint64_t Application::NowMs()
{
    return m_hub.NowMs();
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

bool Application::Ended() const
{
    return m_quit || m_disconnected || (m_quits_with_last_window && m_entries.empty());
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
    raw->host->SetAccessWindow(*raw->window);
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
    return OpenWindowAs(title, size, false);
}

Window* Application::OpenGuardedWindow(const char* title, Size size)
{
    return OpenWindowAs(title, size, true);
}

Window* Application::OpenWindowAs(const char* title, Size size, bool guarded)
{
    if (m_entries.size() >= MaxWindows)
    {
        return nullptr;
    }
    auto host = std::make_unique<WindowHost>(m_hub);
    if (!host->Open({ScalePx(size.width, host->Scale()), ScalePx(size.height, host->Scale())},
                    guarded))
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
    if (m_closed_handler)
    {
        for (const std::unique_ptr<Entry>& entry : m_entries)
        {
            if (Closing(*entry))
            {
                m_closed_handler(entry->window.get());
            }
        }
    }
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
                if (!m_quit_handler || m_quit_handler())
                {
                    Quit();
                }
                else
                {
                    m_connection.QuitRefuse();
                }
                break;
            case Pending::Kind::Open:
                if (m_open_handler)
                {
                    m_open_handler();
                }
                else if (m_note_handler)
                {
                    m_note_handler(std::string_view());
                }
                break;
            case Pending::Kind::Menu:
                if (m_menus.has_value() && event.first == m_menu_serial)
                {
                    m_menus->Choose(event.second);
                }
                break;
            case Pending::Kind::Document:
            {
                const auto [grant, text] = m_events->TakeDocument();
                const size_t before = m_entries.size();
                Deliver(grant, text);
                if (m_entries.size() == before)
                {
                    m_connection.DocumentDropped();
                }
                break;
            }
            case Pending::Kind::Notify:
                if (m_notify_handler)
                {
                    m_notify_handler(event.first);
                }
                break;
            case Pending::Kind::Clipboard:
            {
                const ClipboardContent answer = m_events->TakeAnswer();
                Clipboard::Deliver(answer.kind, answer.bytes);
                break;
            }
            case Pending::Kind::Setting:
            {
                const auto [serial, text] = m_events->TakeSetting();
                if (m_setting_handler)
                {
                    m_setting_handler(serial, text);
                }
                break;
            }
            case Pending::Kind::Display:
            {
                const Events::DisplayNote note = m_events->TakeDisplay();
                if (note.list && m_modes_handler)
                {
                    m_modes_handler(note.modes);
                }
                else if (!note.list && m_mode_result_handler)
                {
                    m_mode_result_handler(note.result);
                }
                break;
            }
            }
        }
    }
}

void Application::Watch(int descriptor, uint32_t interest,
                        std::function<void(uint32_t ready)> handler)
{
    m_watched = descriptor;
    m_watch_handler = std::move(handler);
    m_connection.Watch(descriptor, interest);
}

void Application::WatchReaders(const std::vector<int>& descriptors, std::function<void()> handler)
{
    if (handler)
    {
        m_watch_handler = [handler = std::move(handler)](uint32_t) { handler(); };
    }
    m_connection.WatchReaders(descriptors.data(), descriptors.size());
}

void Application::RunWatchHandler()
{
    if (!m_watch_handler)
    {
        return;
    }
    const uint32_t ready = m_connection.TakeWatchReady();
    if (ready != 0)
    {
        const std::function<void(uint32_t)> handler = m_watch_handler;
        handler(ready);
    }
}

void Application::SetWatchInterest(uint32_t interest)
{
    if (m_watched >= 0)
    {
        m_connection.Watch(m_watched, interest);
    }
}

void Application::Unwatch()
{
    m_watched = -1;
    m_watch_handler = nullptr;
    m_connection.Watch(-1, 0);
}

int Application::Run()
{
    DeliverNote();
    while (!m_quit && !m_disconnected)
    {
        if (Iterate(true) == Pass::End)
        {
            break;
        }
    }
    return m_disconnected ? 1 : 0;
}

bool Application::Step()
{
    DeliverNote();
    return !m_quit && !m_disconnected && Iterate(false) == Pass::Worked;
}

void Application::DeliverNote()
{
    if (!m_note_delivered && m_note_handler)
    {
        m_note_delivered = true;
        const std::string& note = Desktop::Session::LaunchedWith().note;
        if (!note.empty())
        {
            m_note_handler(note);
        }
    }
}

Application::Pass Application::Iterate(bool wait)
{
    const bool pending = !m_pending.empty();
    ProcessPending();
    if (m_quit)
    {
        return Pass::End;
    }
    if (m_tick && m_hub.NowMs() >= m_tick_due)
    {
        m_tick_due = m_hub.NowMs() + m_tick_interval;
        m_tick();
        if (m_quit)
        {
            return Pass::End;
        }
    }
    if (m_entries.empty())
    {
        if (m_quits_with_last_window)
        {
            return Pass::End;
        }
        // No window listens, so only the end of the connection and the events that are the
        // program's own matter.
        WindowHost* host = nullptr;
        HostEvent event;
        uint64_t until = m_tick ? m_tick_due : std::numeric_limits<uint64_t>::max();
        if (!wait)
        {
            until = m_hub.NowMs();
        }
        m_hub.SetWake(until);
        m_hub.Wait(until, &host, &event);
        m_disconnected = m_hub.Ended();
        RunWatchHandler();
        return pending || !m_pending.empty() ? Pass::Worked : Pass::Idle;
    }
    uint64_t deadline = m_tick ? m_tick_due : std::numeric_limits<uint64_t>::max();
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
        return Pass::Worked;
    }
    WindowHost* host = nullptr;
    HostEvent event;
    m_hub.SetWake(deadline);
    const bool got = m_hub.Wait(wait ? deadline : now, &host, &event);
    RunWatchHandler();
    if (got)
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
    return got || pending ? Pass::Worked : Pass::Idle;
}

} // namespace FeatherOS::UI
