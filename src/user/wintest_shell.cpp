#include "user/wintest_shell.h"

#include "user/command_line.h"
#include "user/desktop/client/connection.h"
#include "user/desktop/client/shell.h"
#include "user/desktop/client/socket_peer.h"
#include "user/desktop/client/test_pattern.h"
#include "user/desktop/client/window.h"
#include "user/desktop/wire/messages.h"
#include "user/graphics/region.h"

#include <errno.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <memory>
#include <string>
#include <vector>

namespace FeatherOS::Wintest
{

namespace
{

namespace D = FeatherOS::Desktop;
namespace G = FeatherOS::Graphics;
namespace Wire = FeatherOS::Desktop::Wire;

constexpr int ConnectTimeoutMs = 5000;
constexpr int64_t FloodMs = 4000;
constexpr int64_t FloodWatchMs = 5500;
constexpr size_t MaxAppWindows = 6;

struct AppOptions
{
    std::string id;
    std::string title;
    uint32_t width = 320;
    uint32_t height = 200;
    bool no_window = false;
    bool ignore_quit = false;
    bool hang = false;
    // `--menu`: exports a menu list, replaces it at the first choice. `--menu-flood`: sends new
    // lists of 256 items for a while once it has the keyboard.
    bool menu = false;
    bool flood = false;
    // `--notify`: sends this many notifications at once, ids from 1 (M42 1.9).
    bool notify = false;
    uint32_t notify_count = 12;
};

class App final : public D::Listener
{
public:
    App(const AppOptions& options, D::Connection* connection)
        : m_options(options), m_connection(connection)
    {
    }

    int Run();

    void OnConfigure(D::Window* window, uint32_t serial, uint32_t width, uint32_t height,
                     uint32_t state) override;
    void OnCloseRequest(D::Window* window) override;
    void OnFrame(D::Window* window, uint32_t time_ms) override;
    void OnKeyEnter(D::Window* window, uint32_t modifiers) override;
    void OnKeyLeave(D::Window* window) override;
    void OnQuitRequested() override;
    void OnOpenWindow() override;
    void OnMenuChosen(uint32_t serial, uint32_t id) override;
    void OnNotifyActivated(uint32_t id) override;
    void OnDisconnected(D::DisconnectReason reason, uint32_t code, const char* text) override;

private:
    struct Entry
    {
        D::Window window;
        std::string title;
        bool presented = false;
    };

    bool Open();
    void ExportMenu(uint32_t serial);
    bool SendList(uint32_t serial, uint32_t count);
    void Flood();
    void SendNotifications();
    Entry* Of(const D::Window* window);
    void Say(const char* format, ...) __attribute__((format(printf, 2, 3)));

    AppOptions m_options;
    D::Connection* m_connection;
    std::vector<std::unique_ptr<Entry>> m_windows;
    unsigned m_opened = 0;
    bool m_done = false;
    bool m_hung = false;
    bool m_replaced = false;
    bool m_flood_due = false;
    bool m_flooded = false;
};

void App::Say(const char* format, ...)
{
    printf("wintest app %s: ", m_options.id.c_str());
    va_list arguments;
    va_start(arguments, format);
    vprintf(format, arguments);
    va_end(arguments);
    putchar('\n');
    fflush(stdout);
}

App::Entry* App::Of(const D::Window* window)
{
    for (const auto& entry : m_windows)
    {
        if (&entry->window == window)
        {
            return entry.get();
        }
    }
    return nullptr;
}

bool App::Open()
{
    if (m_windows.size() >= MaxAppWindows)
    {
        Say("window limit");
        return false;
    }
    auto entry = std::make_unique<Entry>();
    ++m_opened;
    entry->title = m_opened == 1 ? (m_options.title.empty() ? m_options.id : m_options.title)
                                 : (m_options.title.empty() ? m_options.id : m_options.title) +
                                       " " + std::to_string(m_opened);
    if (!entry->window.Create(m_connection, m_options.width, m_options.height))
    {
        Say("cannot create a window");
        return false;
    }
    entry->window.SetTitle(entry->title.c_str());
    G::Region stale;
    G::Surface* surface = entry->window.BeginDraw(&stale);
    if (surface == nullptr)
    {
        return false;
    }
    D::DrawTestPattern(surface, D::TestPatternSeed(entry->title.c_str()));
    entry->window.RequestFrame();
    entry->window.EndDraw(G::Region(G::Rectangle{0, 0, surface->Width(), surface->Height()}));
    Say("window %s opened", entry->title.c_str());
    m_windows.push_back(std::move(entry));
    return true;
}

int App::Run()
{
    m_connection->SetListener(this);
    if (!m_connection->Open(m_options.id.c_str()))
    {
        printf("wintest: cannot open the connection\n");
        return 1;
    }
    m_connection->SetAppFlags(Wire::AppOpensWindows | Wire::AppQuitsWithLastWindow);
    if (!m_options.no_window && !Open())
    {
        return 1;
    }
    if (m_options.no_window)
    {
        Say("no window");
    }
    if (m_options.menu)
    {
        ExportMenu(1);
    }
    if (m_options.notify)
    {
        SendNotifications();
    }
    while (!m_done)
    {
        if (m_flood_due)
        {
            m_flood_due = false;
            Flood();
        }
        if (m_hung)
        {
            // Reads nothing and answers no ping: the compositor finds it unresponsive.
            pause();
            continue;
        }
        if (m_connection->Dispatch(-1) < 0)
        {
            break;
        }
    }
    m_connection->Flush(1000);
    return 0;
}

void App::OnConfigure(D::Window* window, uint32_t serial, uint32_t width, uint32_t height, uint32_t)
{
    if (width != 0 && height != 0 && window->Resize(width, height))
    {
        G::Region stale;
        G::Surface* surface = window->BeginDraw(&stale);
        Entry* entry = Of(window);
        if (surface != nullptr && entry != nullptr)
        {
            D::DrawTestPattern(surface, D::TestPatternSeed(entry->title.c_str()));
            window->EndDraw(G::Region(G::Rectangle{0, 0, surface->Width(), surface->Height()}));
        }
    }
    window->Acknowledge(serial);
}

void App::OnFrame(D::Window* window, uint32_t)
{
    Entry* entry = Of(window);
    if (entry == nullptr || entry->presented)
    {
        return;
    }
    entry->presented = true;
    Say("window %s presented", entry->title.c_str());
    if (m_options.hang)
    {
        Say("hanging");
        m_hung = true;
    }
}

void App::OnCloseRequest(D::Window* window)
{
    Entry* entry = Of(window);
    Say("close %s", entry != nullptr ? entry->title.c_str() : "?");
    for (auto at = m_windows.begin(); at != m_windows.end(); ++at)
    {
        if (&(*at)->window == window)
        {
            window->Destroy();
            m_windows.erase(at);
            break;
        }
    }
    if (m_windows.empty())
    {
        Say("last window closed");
        m_done = true;
    }
}

void App::OnKeyEnter(D::Window* window, uint32_t)
{
    Entry* entry = Of(window);
    Say("key enter %s", entry != nullptr ? entry->title.c_str() : "?");
    if (m_options.flood && !m_flooded)
    {
        m_flooded = true;
        m_flood_due = true;
    }
}

// One title and its items, then a second title: 256 items of the flood, or the few of the menu.
bool App::SendList(uint32_t serial, uint32_t count)
{
    const auto entry = [serial](uint32_t index, uint32_t menu, uint32_t kind, uint32_t flags,
                                uint32_t id, const char* text)
    {
        Wire::MenuItem item = {};
        item.serial = serial;
        item.index = index;
        item.menu = menu;
        item.kind = kind;
        item.flags = flags;
        item.id = id;
        Wire::CopyString(item.text, Wire::MenuTextLength, text);
        return item;
    };
    if (!m_connection->MenuBegin(serial, count))
    {
        return false;
    }
    for (uint32_t index = 0; index < count; ++index)
    {
        char text[32];
        snprintf(text, sizeof(text), "Item %u", index);
        const bool ok = m_connection->MenuItem(
            index == 0 ? entry(0, 0, Wire::MenuKindItem, Wire::MenuEnabled, 0, "Flood")
                       : entry(index, 1, Wire::MenuKindItem, Wire::MenuEnabled, index, text));
        if (!ok)
        {
            return false;
        }
    }
    return m_connection->MenuEnd(serial);
}

void App::Flood()
{
    Say("flood start");
    const int64_t until = m_connection->NowMilliseconds() + FloodMs;
    uint32_t serial = 100;
    uint32_t lists = 0;
    while (m_connection->Connected() && m_connection->NowMilliseconds() < until)
    {
        // Only into an empty queue: the program's own limit would end it, and it is the
        // compositor that is on trial.
        if (!m_connection->Flush(200))
        {
            continue;
        }
        if (SendList(serial + 1, Wire::MaxMenuItems))
        {
            ++serial;
            ++lists;
        }
        m_connection->Dispatch(0);
    }
    m_connection->Flush(1000);
    Say("flood done lists %u last serial %u", lists, serial);
}

void App::ExportMenu(uint32_t serial)
{
    const auto entry = [serial](uint32_t index, uint32_t menu, uint32_t kind, uint32_t flags,
                                uint32_t id, const char* text)
    {
        Wire::MenuItem item = {};
        item.serial = serial;
        item.index = index;
        item.menu = menu;
        item.kind = kind;
        item.flags = flags;
        item.id = id;
        Wire::CopyString(item.text, Wire::MenuTextLength, text);
        return item;
    };
    const uint32_t on = Wire::MenuEnabled;
    std::vector<Wire::MenuItem> items;
    if (serial == 1)
    {
        items = {entry(0, 0, Wire::MenuKindItem, on, 0, "File"),
                 entry(1, 1, Wire::MenuKindItem, on, 1, "New\tSuper+N"),
                 entry(2, 1, Wire::MenuKindItem, on, 2, "Open\tSuper+O"),
                 entry(3, 1, Wire::MenuKindSeparator, 0, 0, ""),
                 entry(4, 1, Wire::MenuKindItem, on, 3, "Close"),
                 entry(5, 0, Wire::MenuKindItem, on, 0, "Edit"),
                 entry(6, 2, Wire::MenuKindItem, 0, 4, "Undo"),
                 entry(7, 2, Wire::MenuKindItem, on, 5, "Copy")};
    }
    else
    {
        items = {entry(0, 0, Wire::MenuKindItem, on, 0, "View"),
                 entry(1, 1, Wire::MenuKindItem, on, 11, "Zoom In"),
                 entry(2, 1, Wire::MenuKindItem, on, 12, "Zoom Out")};
    }
    m_connection->MenuBegin(serial, static_cast<uint32_t>(items.size()));
    for (const Wire::MenuItem& item : items)
    {
        m_connection->MenuItem(item);
    }
    m_connection->MenuEnd(serial);
    Say("exported %u items %zu", serial, items.size());
}

// All at once: the compositor passes a burst of 8 and drops the rest without a word.
void App::SendNotifications()
{
    for (uint32_t id = 1; id <= m_options.notify_count; ++id)
    {
        Wire::Notify notify = {};
        notify.id = id;
        const std::string text = "wintest note " + std::to_string(id);
        Wire::CopyString(notify.text, Wire::NoticeTextLength, text.c_str());
        if (!m_connection->Notify(notify))
        {
            Say("notify failed at %u", id);
            return;
        }
    }
    Say("notified %u", m_options.notify_count);
}

void App::OnNotifyActivated(uint32_t id)
{
    Say("notify activated %u", id);
}

void App::OnMenuChosen(uint32_t serial, uint32_t id)
{
    Say("chosen %u %u", serial, id);
    if (m_options.menu && !m_replaced)
    {
        m_replaced = true;
        ExportMenu(2);
        m_connection->MenuState(2, 11, 0);
        Say("state 2 11 0");
    }
}

void App::OnKeyLeave(D::Window* window)
{
    Entry* entry = Of(window);
    Say("key leave %s", entry != nullptr ? entry->title.c_str() : "?");
}

void App::OnQuitRequested()
{
    Say("quit requested");
    if (m_options.ignore_quit)
    {
        Say("quit ignored");
        return;
    }
    m_done = true;
}

void App::OnOpenWindow()
{
    Say("open window requested");
    Open();
}

void App::OnDisconnected(D::DisconnectReason, uint32_t code, const char* text)
{
    Say("disconnected %u %s", code, text != nullptr ? text : "");
    m_done = true;
}

bool ParseApp(int argc, char** argv, AppOptions* options)
{
    options->id = argv[2];
    for (int i = 3; i < argc; ++i)
    {
        if (strcmp(argv[i], "--title") == 0 && i + 1 < argc)
        {
            options->title = argv[++i];
        }
        else if (strcmp(argv[i], "--no-window") == 0)
        {
            options->no_window = true;
        }
        else if (strcmp(argv[i], "--ignore-quit") == 0)
        {
            options->ignore_quit = true;
        }
        else if (strcmp(argv[i], "--hang") == 0)
        {
            options->hang = true;
        }
        else if (strcmp(argv[i], "--count") == 0 && i + 1 < argc)
        {
            const long count = strtol(argv[++i], nullptr, 10);
            if (count < 1 || count > 1000)
            {
                return false;
            }
            options->notify_count = static_cast<uint32_t>(count);
        }
        else
        {
            return false;
        }
    }
    return !options->id.empty() && options->id.size() < Wire::AppIdLength &&
           (!options->hang || !options->no_window);
}

// The shell stand-in. It prints what the compositor tells it, in order, so that a test can wait on
// the lines and see ShellHint 3 before the app is gone.
class Printer final : public D::ShellListener
{
public:
    D::ShellMirror mirror;

    void OnShellState(const Wire::ShellState& body) override
    {
        mirror.OnShellState(body);
        printf("wintest shell: state workspace %u of %u focused window %u app %u flags %u\n",
               body.workspace, body.workspace_count, body.focused_window, body.focused_app,
               body.flags);
        fflush(stdout);
    }
    void OnShellWindow(uint32_t window, const Wire::ShellWindow& body) override
    {
        mirror.OnShellWindow(window, body);
        printf("wintest shell: window %u app %u flags %u workspace %u zone %u order %u \"%s\"\n",
               window, body.app, body.flags, body.workspace, body.zone, body.order, body.title);
        fflush(stdout);
    }
    void OnShellWindowGone(uint32_t window) override
    {
        mirror.OnShellWindowGone(window);
        printf("wintest shell: window %u gone\n", window);
        fflush(stdout);
    }
    void OnShellApp(uint32_t app, const Wire::ShellApp& body) override
    {
        mirror.OnShellApp(app, body);
        printf("wintest shell: app %u %s flags %u windows %u\n", app, body.app_id, body.flags,
               body.windows);
        fflush(stdout);
    }
    void OnShellAppGone(uint32_t app) override
    {
        mirror.OnShellAppGone(app);
        printf("wintest shell: app %u gone\n", app);
        fflush(stdout);
    }
    void OnShellHint(uint32_t kind, uint32_t value) override
    {
        mirror.OnShellHint(kind, value);
        printf("wintest shell: hint %u %u\n", kind, value);
        fflush(stdout);
    }
    // The flood's lists are too many to print; the lists of `--menu` are few.
    void OnAppMenuBegin(uint32_t app, const Wire::MenuBegin& body) override
    {
        mirror.OnAppMenuBegin(app, body);
        ++begins;
    }
    void OnAppMenuItem(uint32_t app, const Wire::MenuItem& body) override
    {
        mirror.OnAppMenuItem(app, body);
    }
    void OnAppMenuEnd(uint32_t app, const Wire::MenuEnd& body) override
    {
        mirror.OnAppMenuEnd(app, body);
        const auto found = mirror.menus.find(app);
        if (found != mirror.menus.end() && found->second.items.size() < 16)
        {
            printf("wintest shell: menu %u serial %u items %zu\n", app, body.serial,
                   found->second.items.size());
            fflush(stdout);
        }
    }
    void OnAppMenuState(uint32_t app, const Wire::MenuState& body) override
    {
        mirror.OnAppMenuState(app, body);
        printf("wintest shell: menu-state %u serial %u id %u flags %u\n", app, body.serial, body.id,
               body.flags);
        fflush(stdout);
    }

    void OnNotification(uint32_t app, const Wire::Notify& body) override
    {
        mirror.OnNotification(app, body);
        printf("wintest shell: notice %u %u \"%s\"\n", app, body.id, body.text);
        fflush(stdout);
    }
    void OnShortcut(uint32_t id, uint32_t time_ms) override
    {
        mirror.OnShortcut(id, time_ms);
        printf("wintest shell: shortcut %u\n", id);
        fflush(stdout);
    }

    uint64_t begins = 0;
};

struct HostileOptions
{
    // Apps to act on, found in the list by their names: one that hangs and one that answers.
    std::string target;
    std::string bystander;
    // The process holds no role: every request below must end the connection with NotPermitted.
    bool no_role = false;
    // Apps to take menus from: one that exports a list and answers a choice, and one that floods.
    std::string menu_app;
    std::string menu_flood;
    // An app of `--notify` whose notifications it counts, and clicks one of; and the shell's keys
    // and look (M42 1.4, 1.9, 1.12).
    std::string notice_app;
    bool keys = false;
};

class Hostile final : public D::Listener
{
public:
    explicit Hostile(const HostileOptions& options) : m_options(options) {}

    int Run();

    void OnDisconnected(D::DisconnectReason reason, uint32_t code, const char* text) override
    {
        m_ended = true;
        m_reason = reason;
        m_code = code;
        snprintf(m_text, sizeof(m_text), "%s", text != nullptr ? text : "");
    }

private:
    struct Link
    {
        D::SocketPeer peer;
        std::unique_ptr<D::Connection> connection;
        Printer printer;
    };

    bool Connect(Link* link, const char* name);
    // Waits for traffic for `ms`; true while the connection lives.
    bool Wait(Link* link, int ms);
    void Verdict(const char* name, Link* link);
    void Probe(const char* name, bool attach, uint32_t action, uint32_t window, uint32_t app,
               uint32_t value);
    void Flood();
    void ForceQuits();
    void Target();
    bool FindApp(Link* link, const std::string& name, uint32_t* app, uint32_t* window, int ms);
    bool WaitMenu(Link* link, uint32_t app, uint32_t serial, int ms);
    void MenuChoices();
    void MenuFlood();
    void Notices();
    void Keys();

    HostileOptions m_options;
    bool m_ended = false;
    D::DisconnectReason m_reason = D::DisconnectReason::None;
    uint32_t m_code = 0;
    char m_text[64] = {};
};

bool Hostile::Connect(Link* link, const char* name)
{
    m_ended = false;
    if (!link->peer.Connect(nullptr, ConnectTimeoutMs))
    {
        printf("wintest: cannot connect: %s\n", strerror(errno));
        return false;
    }
    link->connection = std::make_unique<D::Connection>(&link->peer);
    link->connection->SetListener(this);
    link->connection->SetShellListener(&link->printer);
    if (!link->connection->Open(name))
    {
        printf("wintest: cannot open the connection\n");
        return false;
    }
    return true;
}

bool Hostile::Wait(Link* link, int ms)
{
    const int64_t until = link->connection->NowMilliseconds() + ms;
    while (!m_ended)
    {
        const int64_t left = until - link->connection->NowMilliseconds();
        if (left <= 0)
        {
            break;
        }
        if (link->connection->Dispatch(static_cast<int>(left)) < 0)
        {
            break;
        }
    }
    return !m_ended;
}

void Hostile::Verdict(const char* name, Link* link)
{
    Wait(link, 600);
    if (m_ended)
    {
        printf("wintest shell-hostile: %s: ended %u %s\n", name, m_code, m_text);
    }
    else
    {
        printf("wintest shell-hostile: %s: survived\n", name);
    }
    fflush(stdout);
}

void Hostile::Probe(const char* name, bool attach, uint32_t action, uint32_t window, uint32_t app,
                    uint32_t value)
{
    Link link;
    if (!Connect(&link, "shell-hostile"))
    {
        return;
    }
    if (attach)
    {
        link.connection->ShellAttach();
    }
    link.connection->ShellAct(action, window, app, value);
    Verdict(name, &link);
}

void Hostile::Flood()
{
    Link link;
    if (!Connect(&link, "shell-hostile") || !link.connection->ShellAttach())
    {
        return;
    }
    // More than the compositor reads at a wake: the program's own queue limit may end it first.
    for (uint32_t index = 0; index < 4000 && link.connection->Connected(); ++index)
    {
        link.connection->ShellAct(Wire::ActionActivate, 0x7FFF0000U + index, 0, 0);
        if (index % 200 == 0)
        {
            link.connection->Dispatch(0);
        }
    }
    Verdict("flood", &link);
}

// Numbers no client has: none of them may end anything, and the shell stays.
void Hostile::ForceQuits()
{
    Link link;
    if (!Connect(&link, "shell-hostile") || !link.connection->ShellAttach())
    {
        return;
    }
    const uint32_t numbers[] = {0, 1000, 1001, 5000, 0x7FFFFFFFU, 0xFFFFFFFFU};
    for (const uint32_t app : numbers)
    {
        link.connection->ShellAct(Wire::ActionForceQuit, 0, app, 0);
        link.connection->ShellAct(Wire::ActionQuit, 0, app, 0);
        link.connection->ShellAct(Wire::ActionForceQuit, app, 0, 0);
    }
    Verdict("force-quit-numbers", &link);
}

// Force Quit of a real app: one that answers is left alone, one that hangs is ended.
void Hostile::Target()
{
    Link link;
    if (!Connect(&link, "shell-hostile") || !link.connection->ShellAttach())
    {
        return;
    }
    const auto find = [&link](const std::string& name) -> uint32_t
    {
        for (const auto& entry : link.printer.mirror.apps)
        {
            if (name == entry.second.app_id)
            {
                return entry.first;
            }
        }
        return 0;
    };
    uint32_t target = 0;
    uint32_t bystander = 0;
    const int64_t give_up = link.connection->NowMilliseconds() + 15000;
    while (!m_ended && link.connection->NowMilliseconds() < give_up)
    {
        link.connection->Dispatch(200);
        target = find(m_options.target);
        bystander = m_options.bystander.empty() ? 1 : find(m_options.bystander);
        if (target != 0 && bystander != 0)
        {
            break;
        }
    }
    if (target == 0 || bystander == 0)
    {
        printf("wintest shell-hostile: target: not listed\n");
        fflush(stdout);
        return;
    }
    if (!m_options.bystander.empty())
    {
        link.connection->ShellAct(Wire::ActionForceQuit, 0, bystander, 0);
        Wait(&link, 800);
        const bool kept = link.printer.mirror.apps.count(bystander) != 0;
        printf("wintest shell-hostile: force-quit %s: %s\n", m_options.bystander.c_str(),
               kept ? "refused while it answers" : "ended while it answered");
        fflush(stdout);
    }
    const auto unresponsive = [&link, target]()
    {
        const auto found = link.printer.mirror.apps.find(target);
        return found != link.printer.mirror.apps.end() &&
               (found->second.flags & Wire::ShellAppUnresponsive) != 0;
    };
    const int64_t hang_until = link.connection->NowMilliseconds() + 30000;
    while (!m_ended && !unresponsive() && link.connection->NowMilliseconds() < hang_until)
    {
        link.connection->Dispatch(200);
    }
    if (!unresponsive())
    {
        printf("wintest shell-hostile: target %s: never unresponsive\n", m_options.target.c_str());
        fflush(stdout);
        return;
    }
    printf("wintest shell-hostile: target %s: unresponsive\n", m_options.target.c_str());
    fflush(stdout);
    link.connection->ShellAct(Wire::ActionForceQuit, 0, target, 0);
    const int64_t until = link.connection->NowMilliseconds() + 8000;
    while (!m_ended && link.printer.mirror.apps.count(target) != 0 &&
           link.connection->NowMilliseconds() < until)
    {
        link.connection->Dispatch(200);
    }
    printf("wintest shell-hostile: force-quit %s: %s\n", m_options.target.c_str(),
           link.printer.mirror.apps.count(target) == 0 ? "ended it" : "left it");
    fflush(stdout);
}

bool Hostile::FindApp(Link* link, const std::string& name, uint32_t* app, uint32_t* window, int ms)
{
    const int64_t give_up = link->connection->NowMilliseconds() + ms;
    while (!m_ended && link->connection->NowMilliseconds() < give_up)
    {
        link->connection->Dispatch(100);
        *app = 0;
        *window = 0;
        for (const auto& entry : link->printer.mirror.apps)
        {
            if (name == entry.second.app_id)
            {
                *app = entry.first;
            }
        }
        for (const auto& entry : link->printer.mirror.windows)
        {
            if (*app != 0 && entry.second.app == *app)
            {
                *window = entry.first;
            }
        }
        if (*app != 0 && *window != 0)
        {
            return true;
        }
    }
    return false;
}

bool Hostile::WaitMenu(Link* link, uint32_t app, uint32_t serial, int ms)
{
    const int64_t give_up = link->connection->NowMilliseconds() + ms;
    while (!m_ended && link->connection->NowMilliseconds() < give_up)
    {
        link->connection->Dispatch(100);
        const auto found = link->printer.mirror.menus.find(app);
        if (found != link->printer.mirror.menus.end() && found->second.serial == serial)
        {
            return true;
        }
    }
    return false;
}

// The app's list reaches the shell, a choice from it reaches the app, and a choice from a list
// that was replaced does not (I12, D8).
void Hostile::MenuChoices()
{
    Link link;
    if (!Connect(&link, "shell-hostile") || !link.connection->ShellAttach())
    {
        return;
    }
    uint32_t app = 0;
    uint32_t window = 0;
    if (!FindApp(&link, m_options.menu_app, &app, &window, 15000))
    {
        printf("wintest shell-hostile: menu-choose: %s not listed\n", m_options.menu_app.c_str());
        fflush(stdout);
        return;
    }
    link.connection->ShellAct(Wire::ActionActivate, window, 0, 0);
    if (!WaitMenu(&link, app, 1, 15000))
    {
        printf("wintest shell-hostile: menu-choose: list 1 never came\n");
        fflush(stdout);
        return;
    }
    printf("wintest shell-hostile: menu-choose: list 1 has %zu items\n",
           link.printer.mirror.menus.at(app).items.size());
    link.connection->AppMenuChoose(app, 1, 2);
    printf("wintest shell-hostile: menu-choose: chose 1 2\n");
    fflush(stdout);
    if (!WaitMenu(&link, app, 2, 15000))
    {
        printf("wintest shell-hostile: menu-choose: list 2 never came\n");
        fflush(stdout);
        return;
    }
    Wait(&link, 800);
    uint32_t flags = 99;
    for (const Wire::MenuItem& item : link.printer.mirror.menus.at(app).items)
    {
        if (item.id == 11)
        {
            flags = item.flags;
        }
    }
    printf("wintest shell-hostile: menu-choose: list 2, item 11 flags %u\n", flags);
    // The list the shell chose from is gone: this is dropped, the next one is not.
    link.connection->AppMenuChoose(app, 1, 2);
    link.connection->AppMenuChoose(app, 2, 12);
    link.connection->AppMenuChoose(app + 1000, 2, 12);
    Wait(&link, 1500);
    printf("wintest shell-hostile: menu-choose: done %s\n", m_ended ? "ended" : "survived");
    fflush(stdout);
}

// A flood of 256-item lists from the focused app, while this shell stops reading for a while: the
// compositor sends at most ten lists a second, and never so much that the shell is ended (I10).
void Hostile::MenuFlood()
{
    Link link;
    if (!Connect(&link, "shell-hostile") || !link.connection->ShellAttach())
    {
        return;
    }
    uint32_t app = 0;
    uint32_t window = 0;
    if (!FindApp(&link, m_options.menu_flood, &app, &window, 15000))
    {
        printf("wintest shell-hostile: menu-flood: %s not listed\n", m_options.menu_flood.c_str());
        fflush(stdout);
        return;
    }
    const int64_t start = link.connection->NowMilliseconds();
    link.printer.begins = 0;
    link.connection->ShellAct(Wire::ActionActivate, window, 0, 0);
    bool stalled = false;
    while (!m_ended && link.connection->NowMilliseconds() < start + FloodWatchMs)
    {
        link.connection->Dispatch(50);
        if (!stalled && link.connection->NowMilliseconds() > start + 1500)
        {
            stalled = true;
            usleep(1500 * 1000);
        }
    }
    const int64_t elapsed = link.connection->NowMilliseconds() - start;
    const uint64_t begins = link.printer.begins;
    Wait(&link, 1500);
    uint32_t serial = 0;
    const auto found = link.printer.mirror.menus.find(app);
    if (found != link.printer.mirror.menus.end())
    {
        serial = found->second.serial;
    }
    printf("wintest shell-hostile: menu-flood: begins %llu in %lld ms, %s, errors %llu, "
           "final serial %u\n",
           static_cast<unsigned long long>(begins), static_cast<long long>(elapsed),
           m_ended ? "ended" : "survived",
           static_cast<unsigned long long>(link.printer.mirror.menu_errors), serial);
    fflush(stdout);
}

// The app of `--notify` sent twelve at once: the first shell attached was sent the burst of 8 (the
// ring is emptied by it); a click on one reaches the app that sent it (M42 1.9, I10).
void Hostile::Notices()
{
    Link link;
    if (!Connect(&link, "shell-hostile") || !link.connection->ShellAttach())
    {
        return;
    }
    uint32_t app = 0;
    const int64_t give_up = link.connection->NowMilliseconds() + 15000;
    while (!m_ended && link.connection->NowMilliseconds() < give_up && app == 0)
    {
        link.connection->Dispatch(100);
        for (const auto& entry : link.printer.mirror.apps)
        {
            if (m_options.notice_app == entry.second.app_id)
            {
                app = entry.first;
            }
        }
    }
    if (app == 0)
    {
        printf("wintest shell-hostile: notices: no app %s\n", m_options.notice_app.c_str());
        fflush(stdout);
        return;
    }
    link.connection->ShellAct(Wire::ActionNotifyActivated, 0, app, 1);
    // Numbers that are no app's: nothing happens and the shell stays.
    link.connection->ShellAct(Wire::ActionNotifyActivated, 0, 0xFFFFFFFFU, 1);
    link.connection->ShellAct(Wire::ActionNotifyActivated, 0, 0, 1);
    Wait(&link, 1500);
    printf("wintest shell-hostile: notices: clicked 1, %s\n", m_ended ? "ended" : "survived");
    fflush(stdout);
}

// Registers keys, some of which the window table owns, and sets a look; then reports the presses
// the compositor forwards until the test has pressed three of them.
void Hostile::Keys()
{
    Link link;
    if (!Connect(&link, "shell-hostile") || !link.connection->ShellAttach())
    {
        return;
    }
    constexpr uint32_t KeyW = 17;
    constexpr uint32_t KeyQ = 16;
    constexpr uint32_t KeyH = 35;
    constexpr uint32_t KeyEsc = 1;
    constexpr uint32_t KeySpace = 57;
    // 4 and 5 are keys of the window table and are ignored; 3 is one it only reserves.
    link.connection->RegisterShortcut(1, KeyQ, 0, 0);
    link.connection->RegisterShortcut(2, KeyH, Wire::ModShift, 0);
    link.connection->RegisterShortcut(3, KeySpace, 0, 0);
    link.connection->RegisterShortcut(4, KeyW, 0, 0);
    link.connection->RegisterShortcut(5, KeyEsc, Wire::ModShift | Wire::ModAlt, 0);
    link.connection->SetLook(
        Wire::SetLook{4, 2, Wire::LookButtonsRight | Wire::LookPlainWallpaper, 5, 32, 0, 0});
    link.connection->Flush(1000);
    printf("wintest shell-hostile: keys ready\n");
    fflush(stdout);
    const int64_t give_up = link.connection->NowMilliseconds() + 60000;
    while (!m_ended && link.connection->NowMilliseconds() < give_up &&
           link.printer.mirror.presses.size() < 3)
    {
        link.connection->Dispatch(100);
    }
    Wait(&link, 500);
    printf("wintest shell-hostile: keys heard %zu, %s\n", link.printer.mirror.presses.size(),
           m_ended ? "ended" : "survived");
    fflush(stdout);
}

int Hostile::Run()
{
    if (m_options.no_role)
    {
        Probe("attach-without-role", true, Wire::ActionActivate, 0, 0, 0);
        Probe("action-without-role", false, Wire::ActionForceQuit, 0, 1, 0);
        printf("wintest shell-hostile: done without a role\n");
        fflush(stdout);
        return 0;
    }
    Probe("attach", true, Wire::ActionActivate, 0, 0, 0);
    Probe("action-before-attach", false, Wire::ActionActivate, 0, 0, 0);
    Probe("unknown-action", true, 99, 0, 0, 0);
    Probe("action-zero", true, 0, 0, 0, 0);
    Probe("snap-zone-8", true, Wire::ActionSnap, 1, 0, 8);
    Probe("workspace-0", true, Wire::ActionSetWorkspace, 0, 0, 0);
    Probe("workspace-10", true, Wire::ActionMoveToWorkspace, 1, 0, 10);
    Probe("value-on-close", true, Wire::ActionClose, 1, 0, 1);
    Probe("foreign-numbers", true, Wire::ActionClose, 0xFFFFFFFFU, 0xFFFFFFFFU, 0);
    {
        Link link;
        if (Connect(&link, "shell-hostile"))
        {
            link.connection->ShellAttach();
            link.connection->ShellAttach();
            Verdict("second-attach", &link);
        }
    }
    {
        Link link;
        if (Connect(&link, "shell-hostile"))
        {
            link.connection->SetIconRect(1, 0, 0, 100000, 10);
            link.connection->ShellAttach();
            Verdict("icon-before-attach", &link);
        }
    }
    Flood();
    ForceQuits();
    if (!m_options.menu_app.empty())
    {
        MenuChoices();
    }
    if (!m_options.menu_flood.empty())
    {
        MenuFlood();
    }
    if (!m_options.target.empty())
    {
        Target();
    }
    if (!m_options.notice_app.empty())
    {
        Notices();
    }
    if (m_options.keys)
    {
        Keys();
    }
    printf("wintest shell-hostile: done with the role\n");
    fflush(stdout);
    return 0;
}

} // namespace

const char ShellHelp[] =
    "App and shell stand-in modes (design M42 1.5):\n"
    "  --app ID [--title T] [--no-window] [--ignore-quit] [--hang] is an app of that name: it\n"
    "                       says Hello as ID, tells the compositor that it opens windows and "
    "quits\n"
    "                       with its last, opens a window (the test pattern of its title) and\n"
    "                       another at each OpenWindow, quits at QuitRequested (--ignore-quit\n"
    "                       keeps running), and with --hang stops reading once its window is\n"
    "                       presented. --no-window opens none. Prints 'wintest app ID: ...'.\n"
    "  --menu ID [...]      is --app that also exports a list of menus (M42 1.6), prints\n"
    "                       'chosen SERIAL ID' for each choice and replaces its list at the "
    "first.\n"
    "  --menu-flood ID [...] is --app that, once it has the keyboard, sends new lists of 256 "
    "items\n"
    "                       for four seconds.\n"
    "  --notify ID [--count N] [...] is --app that sends N (12) notifications at once, ids "
    "from 1\n"
    "                       (M42 1.9), and prints 'notify activated ID' for a click.\n"
    "  --shell-hostile [--target ID] [--bystander ID] [--no-role] [--menu-app ID] [--menu-flood "
    "ID]\n"
    "                       [--notices ID] [--keys]\n"
    "                       is a stand-in for the shell: it\n"
    "                       attaches, prints\n"
    "                       every message it is sent as 'wintest shell: ...', and sends actions "
    "it\n"
    "                       must not get through, each on a connection of its own, printing\n"
    "                       'wintest shell-hostile: NAME: survived' or 'ended CODE TEXT'. With\n"
    "                       --target it also asks Force Quit of that app once it hangs, and of "
    "the\n"
    "                       --bystander, which answers, first.\n"
    "                       --no-role is for a process that holds no role: all must end with 8.\n"
    "                       --menus names the app of --menu, which it activates, chooses from its\n"
    "                       list, and chooses again from the list it was replaced by, and the\n"
    "                       app of --menu-flood, whose floods it watches while it stops reading\n"
    "                       for a while.\n"
    "                       --notices names the app of --notify: it counts what reaches it and "
    "clicks\n"
    "                       the first. --keys registers shortcuts and sets a look, prints "
    "'keys ready',\n"
    "                       and prints 'wintest shell: shortcut ID' for each press sent to it "
    "(three\n"
    "                       end the wait).\n";

bool IsShellMode(const char* flag)
{
    return strcmp(flag, "--app") == 0 || strcmp(flag, "--menu") == 0 ||
           strcmp(flag, "--menu-flood") == 0 || strcmp(flag, "--notify") == 0 ||
           strcmp(flag, "--shell-hostile") == 0;
}

int RunShellMode(int argc, char** argv)
{
    if (strcmp(argv[1], "--app") == 0 || strcmp(argv[1], "--menu") == 0 ||
        strcmp(argv[1], "--menu-flood") == 0 || strcmp(argv[1], "--notify") == 0)
    {
        AppOptions options;
        if (argc < 3 || !ParseApp(argc, argv, &options))
        {
            fputs("usage: wintest --app|--menu|--menu-flood|--notify ID [--title T] [--no-window] "
                  "[--ignore-quit] [--hang] [--count N]\n",
                  stderr);
            return 1;
        }
        options.menu = strcmp(argv[1], "--menu") == 0;
        options.flood = strcmp(argv[1], "--menu-flood") == 0;
        options.notify = strcmp(argv[1], "--notify") == 0;
        D::SocketPeer peer;
        if (!peer.Connect(nullptr, ConnectTimeoutMs))
        {
            printf("wintest: cannot connect: %s\n", strerror(errno));
            return 1;
        }
        D::Connection connection(&peer);
        App app(options, &connection);
        return app.Run();
    }
    HostileOptions options;
    for (int i = 2; i < argc; ++i)
    {
        if (strcmp(argv[i], "--target") == 0 && i + 1 < argc)
        {
            options.target = argv[++i];
        }
        else if (strcmp(argv[i], "--bystander") == 0 && i + 1 < argc)
        {
            options.bystander = argv[++i];
        }
        else if (strcmp(argv[i], "--no-role") == 0)
        {
            options.no_role = true;
        }
        else if (strcmp(argv[i], "--notices") == 0 && i + 1 < argc)
        {
            options.notice_app = argv[++i];
        }
        else if (strcmp(argv[i], "--keys") == 0)
        {
            options.keys = true;
        }
        else if (strcmp(argv[i], "--menus") == 0 && i + 1 < argc)
        {
            const std::string both = argv[++i];
            const size_t comma = both.find(',');
            options.menu_app = both.substr(0, comma);
            options.menu_flood = comma == std::string::npos ? "" : both.substr(comma + 1);
        }
        else
        {
            fputs("usage: wintest --shell-hostile [--target ID] [--bystander ID] [--no-role]\n"
                  "       [--menus APP,FLOODER] [--notices ID] [--keys]\n",
                  stderr);
            return 1;
        }
    }
    Hostile hostile(options);
    return hostile.Run();
}

} // namespace FeatherOS::Wintest
