#include "scene/scene.h"

#include "libc/include/featheros/framebuffer.h"
#include "libc/include/featheros/input.h"
#include "user/desktop/session/control.h"
#include "user/desktop/wire/messages.h"
#include "user/ui/window_host.h"
#include "user/ui/art.h"
#include "user/ui/fonts.h"
#include "user/uitest/finder.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstdlib>
#include <cstring>

namespace FeatherOS::Testing
{

namespace
{

// The values compositor.cpp starts with.
constexpr UI::AccentId Accent = UI::AccentId::Default;
constexpr int32_t PointerSize = 24;
constexpr uint32_t Workspaces = 4;
constexpr size_t ReadChunk = 2048; // what the kernel hands over per read

constexpr int64_t StepMs = 20;
constexpr int64_t TabletRange = 32767;


int64_t SceneNow = 0;
const Desktop::Server* ActiveServer = nullptr;
// A round is 20 ms of real time, so the server's AdvanceStallMs answers long before this.
constexpr int MaxAdvanceRounds = 400;
constexpr int MaxSettleSteps = 50;
constexpr uint32_t TesterApp = 0x7f000000;

bool Settle(bool ok, const std::string& text, std::string* failure)
{
    if (!ok)
    {
        if (failure == nullptr)
        {
            FAIL(text);
        }
        *failure = text;
    }
    return ok;
}

int64_t NowOfScene()
{
    return ActiveServer->UiNow();
}

} // namespace

class Scene::Host final : public UITestCore::Backend
{
public:
    explicit Host(Scene& scene) : m_scene(scene)
    {
    }

    std::vector<UITestCore::WindowInfo> WindowsOf(const std::string& app) override
    {
        std::vector<UITestCore::WindowInfo> windows;
        for (const Root& root : m_scene.RootsOf(app))
        {
            windows.push_back({root.surface, m_scene.m_server.AppIdOf(root.surface),
                               m_scene.m_server.TitleOf(root.surface)});
        }
        return windows;
    }

    std::vector<UITestCore::Node> Tree(const UITestCore::WindowInfo& window) override
    {
        std::vector<UITestCore::Node> tree;
        for (const Root& root : m_scene.RootsOf(""))
        {
            if (root.surface != window.handle)
            {
                continue;
            }
            const std::vector<UI::WalkedNode> walked = UI::WalkTree(*root.window);
            const std::vector<Desktop::SurfaceId> surfaces = m_scene.SurfacesOf(root, walked);
            for (size_t at = 0; at < walked.size(); ++at)
            {
                const UI::SemanticNode& node = walked[at].node;
                UITestCore::Node copy;
                copy.id = node.id;
                copy.role = node.role;
                copy.name = std::string(node.name);
                copy.value = std::string(node.value);
                copy.identifier = std::string(walked[at].identifier);
                copy.states = node.states;
                copy.has_range = node.has_range;
                copy.number = node.number;
                copy.bounds = node.bounds;
                copy.depth = walked[at].depth;
                copy.relation = node.relation;
                copy.window = window.handle;
                copy.surface = surfaces[at];
                tree.push_back(std::move(copy));
            }
        }
        return tree;
    }

    bool ScreenRect(const UITestCore::Node& node, UI::Rectangle* screen) override
    {
        int32_t x = 0;
        int32_t y = 0;
        const bool placed = m_scene.m_server.SurfaceOrigin(
            static_cast<Desktop::SurfaceId>(node.surface), &x, &y);
        // A popup's nodes are in its own surface's pixels, not the window's.
        *screen = {x + node.bounds.x, y + node.bounds.y, node.bounds.width, node.bounds.height};
        return placed;
    }

    bool Step() override
    {
        return m_scene.Move(StepMs);
    }

    bool Animating() override
    {
        return m_scene.Pending();
    }

    int64_t Now() override
    {
        return m_scene.Now();
    }

private:
    Scene& m_scene;
};

class Scene::Driver final : public Desktop::Listener
{
public:
    Driver(Bridge& bridge, Desktop::ClientId client, const int64_t& now,
           std::function<void()> pump)
        : m_peer(bridge, client, now, std::move(pump)), m_connection(&m_peer)
    {
        m_connection.SetListener(this);
    }

    bool Open()
    {
        return m_connection.Open("featheros.tester");
    }

    void Send(int64_t milliseconds)
    {
        m_answered = false;
        REQUIRE(m_connection.Advance(++m_serial, static_cast<uint32_t>(milliseconds)));
    }

    void Service()
    {
        m_connection.Dispatch(0);
    }

    Shot Capture(const Desktop::Wire::Capture& what, uint32_t width, uint32_t height,
                 const std::function<void()>& round)
    {
        Desktop::Connection::CaptureBuffer buffer;
        REQUIRE(m_connection.CreateCaptureBuffer(width, height, &buffer));
        m_captured.reset();
        REQUIRE(m_connection.Capture(++m_serial, buffer.number, what));
        for (int turn = 0; turn < MaxAdvanceRounds && !m_captured.has_value(); ++turn)
        {
            round();
        }
        REQUIRE(m_captured.has_value());
        REQUIRE(m_captured->serial == m_serial);
        Shot shot;
        shot.answer = *m_captured;
        if (shot.answer.status == Desktop::Wire::CaptureDone)
        {
            const Graphics::Surface view = Graphics::Surface::View(
                buffer.pixels, static_cast<int32_t>(shot.answer.width),
                static_cast<int32_t>(shot.answer.height),
                Graphics::PixelFormat::PremultipliedArgb);
            shot.picture = view;
        }
        m_connection.DestroyCaptureBuffer(&buffer);
        return shot;
    }

    template <typename Body> uint32_t Inject(Body event, const std::function<void()>& round)
    {
        event.serial = ++m_serial;
        m_injected.reset();
        REQUIRE(m_connection.Inject(event));
        for (int turn = 0; turn < MaxAdvanceRounds && !m_injected.has_value(); ++turn)
        {
            round();
        }
        REQUIRE(m_injected.has_value());
        REQUIRE(m_injected->serial == m_serial);
        return m_injected->status;
    }

    void OnInjected(const Desktop::Wire::Injected& injected) override
    {
        m_injected = injected;
    }

    void OnCaptured(const Desktop::Wire::Captured& captured) override
    {
        m_captured = captured;
    }

    bool Answered() const
    {
        return m_answered;
    }

    const Desktop::Wire::Advanced& Answer() const
    {
        return m_answer;
    }

    void OnAdvanced(const Desktop::Wire::Advanced& advanced) override
    {
        m_answer = advanced;
        m_answered = true;
    }

private:
    BridgePeer m_peer;
    Desktop::Connection m_connection;
    Desktop::Wire::Advanced m_answer = {};
    uint32_t m_serial = 0;
    bool m_answered = true;
    std::optional<Desktop::Wire::Captured> m_captured;
    std::optional<Desktop::Wire::Injected> m_injected;
};

Scene::Scene(int32_t width, int32_t height, int32_t scale, UI::ThemeId theme)
    : m_width(width), m_height(height), m_scale(scale), m_theme(theme), m_screen(width, height),
      m_server(&m_bridge, &m_stage.GetScene()), m_desk(&m_server, &m_stage.GetScene()),
      m_shell_link(&m_server, &m_desk), m_seat(&m_desk, false),
      m_round(this, &m_stage, &m_server, &m_desk, &m_shell_link, &m_seat, scale)
{
    m_host = std::make_unique<Host>(*this);
    SceneNow = 1000;
    UI::SetFontDirectory(FEATHEROS_FONT_DIRECTORY "/");
    REQUIRE(UI::LoadArt(FEATHEROS_OUTLINES_FILE) == Graphics::OutlineStatus::Ok);
    m_server.SetCurtain(&m_stage.GetCurtain());
    m_desk.SetLog(this);
    m_stage.SetOutput(width, height);
    m_stage.SetTheme(m_theme, Accent);
    m_seat.SetOutput(width, height);
    m_desk.SetScale(m_scale);
    m_server.SetScale(m_scale);
    m_stage.GetCursor().SetSize(PointerSize * m_scale / 1000);
    m_desk.SetTheme(m_theme, Accent);
    m_desk.SetLayout(Desktop::Wm::ButtonLayout::Left);
    m_desk.SetReserved({});
    m_desk.SetWorkspaceCount(Workspaces);
    m_desk.SetMotion(true, 0);
    m_desk.SetTransitions(Desktop::Desk::AllTransitions);
    ActiveServer = &m_server;
    m_desk.SetClock(&NowOfScene);
    m_desk.SetOutput(width, height);
    m_server.SetOutput(width, height);
    m_server.SetTheme(static_cast<uint32_t>(m_theme), static_cast<uint32_t>(Accent),
                      Desktop::Wire::ThemeFlagReduceMotion);

    Desktop::Session::Grant grant = {};
    grant.process_low = TesterApp;
    grant.roles = Desktop::Session::RoleTester;
    Desktop::Wire::CopyString(grant.app_id, Desktop::Session::ControlAppIdLength,
                              "featheros.tester");
    REQUIRE(m_server.GrantRole(grant));
    REQUIRE(m_server.Accept(TesterApp, TesterApp, SceneNow, true, 1000, 1000, false, true));
    m_bridge.LinkOf(TesterApp);
    m_driver = std::make_unique<Driver>(m_bridge, TesterApp, SceneNow, [this] { Pump(); });
    REQUIRE(m_driver->Open());
    Advance(0);
}

Scene::~Scene()
{
    // The programs say goodbye through the bridge, so they go before it and the server.
    for (const std::unique_ptr<Program>& program : m_programs)
    {
        program->application.reset();
        program->reader.reset();
        program->connection.reset();
    }
    m_driver.reset();
}

UI::Application& Scene::Launch(const char* app_id)
{
    return Start(app_id, std::nullopt);
}

UI::Application& Scene::LaunchShell(const char* app_id)
{
    return Start(app_id, Desktop::Session::RoleShell);
}

UI::Application& Scene::LaunchRegistered(const char* app_id)
{
    return Start(app_id, 0);
}

UI::Application& Scene::Start(const char* app_id, std::optional<uint32_t> granted_roles)
{
    const bool shell = granted_roles == Desktop::Session::RoleShell;
    const Desktop::ClientId client = m_next_client++;
    if (granted_roles)
    {
        Desktop::Session::Grant grant = {};
        grant.process_low = 1000 + client;
        grant.roles = *granted_roles;
        Desktop::Wire::CopyString(grant.app_id, Desktop::Session::ControlAppIdLength, app_id);
        REQUIRE(m_server.GrantRole(grant));
    }
    REQUIRE(m_server.Accept(client, 1000 + client, SceneNow, shell, 1000, 1000, false, true));
    m_bridge.LinkOf(client);
    auto program = std::make_unique<Program>();
    program->client = client;
    program->peer =
        std::make_unique<BridgePeer>(m_bridge, client, SceneNow, [this] { Pump(); });
    program->connection = std::make_unique<Desktop::Connection>(program->peer.get());
    REQUIRE(program->connection->Open(app_id));
    program->application = std::make_unique<UI::Application>(*program->connection);
    m_programs.push_back(std::move(program));
    return *m_programs.back()->application;
}

Scene::Reader& Scene::LaunchReader(const char* app_id, uint32_t roles)
{
    const Desktop::ClientId client = m_next_client++;
    Desktop::Session::Grant grant = {};
    grant.process_low = 1000 + client;
    grant.roles = roles;
    Desktop::Wire::CopyString(grant.app_id, Desktop::Session::ControlAppIdLength, app_id);
    REQUIRE(m_server.GrantRole(grant));
    REQUIRE(m_server.Accept(client, 1000 + client, SceneNow, true, 1000, 1000, false, true));
    m_bridge.LinkOf(client);
    auto program = std::make_unique<Program>();
    program->client = client;
    program->reader =
        std::make_unique<Reader>(m_bridge, client, SceneNow, [this] { Pump(); });
    REQUIRE(program->reader->Open(app_id));
    m_programs.push_back(std::move(program));
    return *m_programs.back()->reader;
}

Desktop::Peer& Scene::LaunchGuest(const char* app_id, uint32_t roles)
{
    const Desktop::ClientId client = m_next_client++;
    Desktop::Session::Grant grant = {};
    grant.process_low = 1000 + client;
    grant.roles = roles;
    Desktop::Wire::CopyString(grant.app_id, Desktop::Session::ControlAppIdLength, app_id);
    REQUIRE(m_server.GrantRole(grant));
    REQUIRE(m_server.Accept(client, 1000 + client, SceneNow, true, 1000, 1000, false, true));
    m_bridge.LinkOf(client);
    auto program = std::make_unique<Program>();
    program->client = client;
    program->peer = std::make_unique<BridgePeer>(m_bridge, client, SceneNow, [this] { Pump(); });
    m_programs.push_back(std::move(program));
    return *m_programs.back()->peer;
}

Scene::Reader::Reader(Bridge& bridge, Desktop::ClientId client, const int64_t& now,
                      std::function<void()> pump)
    : m_peer(std::make_unique<BridgePeer>(bridge, client, now, std::move(pump))),
      m_events(std::make_unique<Desktop::Wire::Decoder>(Desktop::Wire::Direction::Events))
{
}

Scene::Reader::~Reader() = default;

bool Scene::Reader::Open(const char* app_id)
{
    // The handshake is the library's; the connection is not used after it.
    m_connection = std::make_unique<Desktop::Connection>(m_peer.get());
    return m_connection->Open(app_id);
}

void Scene::Reader::Write(const uint8_t* bytes, size_t size)
{
    REQUIRE(size != 0);
    size_t at = 0;
    while (at < size)
    {
        size_t written = 0;
        REQUIRE(m_peer->Write(bytes + at, size - at, &written) == Desktop::Peer::Io::Done);
        at += written;
    }
}

bool Scene::Reader::Service()
{
    bool moved = false;
    uint8_t buffer[2048];
    for (;;)
    {
        size_t count = 0;
        if (m_peer->Read(buffer, sizeof(buffer), &count) != Desktop::Peer::Io::Done)
        {
            break;
        }
        moved = true;
        size_t at = 0;
        while (at < count)
        {
            const size_t used = m_events->Feed(buffer + at, count - at);
            REQUIRE(used != 0);
            at += used;
            Desktop::Wire::Message message;
            while (m_events->Next(&message) == Desktop::Wire::DecodeStatus::Ready)
            {
                if (message.opcode == Desktop::Wire::Opcode::Ping)
                {
                    Send(0, Desktop::Wire::Pong{message.body.ping.serial});
                }
                else
                {
                    m_inbox.push_back(message);
                }
            }
        }
    }
    return moved;
}

bool Scene::Reader::Next(Desktop::Wire::Message* message)
{
    if (m_inbox.empty())
    {
        return false;
    }
    *message = m_inbox.front();
    m_inbox.pop_front();
    return true;
}

bool Scene::Reader::TakeReply(Desktop::Wire::Opcode opcode, uint32_t serial,
                              Desktop::Wire::Message* out)
{
    for (auto it = m_inbox.begin(); it != m_inbox.end(); ++it)
    {
        if (it->opcode == opcode && *reinterpret_cast<const uint32_t*>(&it->body) == serial)
        {
            *out = *it;
            m_inbox.erase(it);
            return true;
        }
    }
    return false;
}

Desktop::Connection& Scene::ConnectionOf(const UI::Application& application)
{
    for (const std::unique_ptr<Program>& program : m_programs)
    {
        if (program->application.get() == &application)
        {
            return *program->connection;
        }
    }
    FAIL("not a program of this scene");
    return *m_programs.front()->connection;
}

void Scene::Later(std::function<void()> work)
{
    m_later.push_back(std::move(work));
}

void Scene::Kill(const UI::Application& application)
{
    for (const std::unique_ptr<Program>& program : m_programs)
    {
        if (program->application.get() == &application)
        {
            program->peer->Close();
        }
    }
}

void Scene::RunRound()
{
    Pump();
    for (const std::unique_ptr<Program>& program : m_programs)
    {
        if (program->reader == nullptr && program->application == nullptr)
        {
            continue;
        }
        const bool worked = program->reader != nullptr ? program->reader->Service()
                                                       : program->application->Step();
        m_program_worked = m_program_worked || worked;
        // The process exits, and its connection ends with it.
        if (program->application != nullptr && !program->exited &&
            program->application->Ended())
        {
            program->exited = true;
            program->peer->Close();
            // `desktop` does this when it reaps a program; until then the compositor keeps
            // showing the shell a granted app that left.
            m_server.RevokeRole(1000 + program->client);
            m_program_worked = true;
        }
    }
    for (const std::function<void()>& work : std::exchange(m_later, {}))
    {
        work();
        m_program_worked = true;
    }
    m_driver->Service();
}

bool Scene::WaitAnswer()
{
    for (int round = 0; round < MaxAdvanceRounds && !m_driver->Answered(); ++round)
    {
        RunRound();
    }
    return m_driver->Answered();
}

bool Scene::Move(int64_t milliseconds)
{
    m_program_worked = false;
    if (!m_driver->Answered())
    {
        WaitAnswer();
    }
    m_driver->Send(milliseconds);
    const bool answered = WaitAnswer();
    const Desktop::Wire::Advanced& answer = m_driver->Answer();
    if (!answered || answer.status != Desktop::Wire::AdvanceDone)
    {
        FAIL("Advance(" << milliseconds << ") "
                        << (answered ? "ended with status " + std::to_string(answer.status) +
                                           " at " + answer.app_id
                                     : std::string("got no answer"))
                        << "\n"
                        << TreesOf(""));
    }
    return answer.flags != 0 || m_program_worked;
}

bool Scene::Advance(int64_t milliseconds)
{
    return Move(milliseconds);
}

void Scene::InterleaveWrites(bool on)
{
    m_bridge.SetPumpOnWrite(on);
}

void Scene::Service()
{
    RunRound();
}

bool Scene::Pending() const
{
    for (const std::unique_ptr<Program>& program : m_programs)
    {
        if (program->application == nullptr)
        {
            continue;
        }
        UI::Application& application = *program->application;
        for (size_t index = 0; index < application.WindowCount(); ++index)
        {
            if (application.WindowAt(index)->Animating())
            {
                return true;
            }
        }
    }
    return false;
}

bool Scene::WaitFor(const std::function<bool()>& predicate, int64_t limit_ms, std::string* failure)
{
    std::string text;
    return Settle(UITestCore::WaitFor(*m_host, predicate, limit_ms, &text), text, failure);
}

bool Scene::WaitForState(const std::string& path, UI::State state, int64_t limit_ms,
                         std::string* failure)
{
    std::string text;
    return Settle(UITestCore::WaitForState(*m_host, path, state, limit_ms, &text), text, failure);
}

bool Scene::WaitIdle(int64_t limit_ms, std::string* failure)
{
    std::string text;
    return Settle(UITestCore::WaitIdle(*m_host, limit_ms, &text), text, failure);
}

void Scene::Wake()
{
    // Not through the Tester: its Advance waits for the programs to be quiet, and a wake is
    // wanted while one has not stepped yet.
    const int64_t ui = m_server.UiNow() + StepMs;
    m_server.TimePacer().Set(ui);
    m_server.TimeReached(ui);
    Pump();
}

void Scene::SetReduceMotion(bool reduce)
{
    m_reduce_motion = reduce;
    m_server.SetTheme(static_cast<uint32_t>(m_theme), static_cast<uint32_t>(Accent),
                      reduce ? Desktop::Wire::ThemeFlagReduceMotion : 0);
}

void Scene::SetScreenClosed(bool closed)
{
    Desktop::Session::SetSession message = {};
    message.look = static_cast<uint32_t>(Desktop::Session::SessionLook::Wallpaper);
    message.phase = static_cast<uint32_t>(closed ? Desktop::Session::SessionPhase::Locked
                                                 : Desktop::Session::SessionPhase::Active);
    REQUIRE(m_server.SetSession(message));
}

bool Scene::ReduceMotion() const
{
    return m_reduce_motion;
}

bool Scene::Pump()
{
    SceneNow += StepMs;
    const uint64_t frames = m_round.Frames();
    m_round.Tick(SceneNow);
    // As the compositor's loop does, so that an injection queued in the last round is applied.
    m_round.ApplyInput();
    std::vector<Desktop::ClientId> ready;
    for (const auto& [client, link] : m_bridge.Links())
    {
        if (!link.gone && !link.closed_by_server &&
            (!link.to_server.empty() || link.closed_by_client))
        {
            ready.push_back(client);
        }
    }
    m_round.Finish(ready, SceneNow);
    bool busy = !ready.empty() || m_round.Frames() != frames;
    for (const auto& [client, link] : m_bridge.Links())
    {
        busy = busy || (!link.gone && (!link.to_client.empty() ||
                                       (!link.closed_by_server && !link.to_server.empty())));
    }
    Desktop::ClientId capturer = 0;
    Desktop::Wire::Capture capture = {};
    busy = busy || m_server.NextCapture(&capturer, &capture);
    return busy || m_round.Clock().DueAt(SceneNow) != Desktop::NoDeadline;
}

bool Scene::MappedWritable(const uint32_t* pixels) const
{
    return m_bridge.Writable(pixels);
}

void Scene::SetOutputHidden(bool hidden)
{
    m_hidden = hidden;
}

Scene::Shot Scene::Capture(const Desktop::Wire::Capture& what)
{
    return m_driver->Capture(what, static_cast<uint32_t>(m_width),
                             static_cast<uint32_t>(m_height), [this] { RunRound(); });
}

int32_t Scene::Timeout() const
{
    return m_round.Timeout(SceneNow * 1000);
}

void Scene::SetCaptureProbe(std::function<void(bool)> probe)
{
    m_capture_probe = std::move(probe);
}

void Scene::CaptureStarts()
{
    if (m_capture_probe)
    {
        m_capture_probe(true);
    }
}

void Scene::CaptureEnded()
{
    if (m_capture_probe)
    {
        m_capture_probe(false);
    }
}

Graphics::Surface Scene::ComposeAfresh()
{
    // Setting the output damages all of it, here for the fresh surface and after it for the
    // screen.
    Graphics::Surface fresh(m_width, m_height);
    m_stage.GetCursor().SetVisible(false);
    m_stage.GetScene().SetOutput(m_width, m_height);
    m_stage.Compose(&fresh);
    m_stage.GetScene().SetOutput(m_width, m_height);
    return fresh;
}

int64_t Scene::Time()
{
    return SceneNow;
}

Graphics::Surface* Scene::Target()
{
    return &m_screen;
}

bool Scene::Present(const Graphics::Region&)
{
    if (m_watched.width > 0)
    {
        const uint64_t hash = HashOfWatched();
        m_area_changes += hash != m_watched_hash ? 1 : 0;
        m_watched_hash = hash;
    }
    return true;
}

bool Scene::MayPresent()
{
    return !m_hidden;
}

bool Scene::ApplyNextInput()
{
    if (m_input.empty())
    {
        return false;
    }
    m_input.front()();
    m_input.pop_front();
    return true;
}

void Scene::ReadClient(Desktop::ClientId client, int64_t now)
{
    Bridge::Link& link = m_bridge.LinkOf(client);
    Desktop::ReadBudget budget;
    const uint64_t mapped_before = m_bridge.Mapped();
    while (budget.Left(m_bridge.Mapped() - mapped_before) && !link.closed_by_server)
    {
        if (link.to_server.empty())
        {
            if (link.closed_by_client)
            {
                link.gone = true;
                m_server.ClientGone(client);
            }
            return;
        }
        Bridge::Chunk& chunk = link.to_server.front();
        const size_t take = std::min(budget.Capacity(ReadChunk), chunk.bytes.size());
        const std::vector<uint8_t> bytes(chunk.bytes.begin(),
                                         chunk.bytes.begin() + static_cast<std::ptrdiff_t>(take));
        const int descriptor = chunk.descriptor;
        const size_t descriptors = descriptor >= 0 ? 1 : 0;
        chunk.descriptor = -1;
        chunk.bytes.erase(chunk.bytes.begin(),
                          chunk.bytes.begin() + static_cast<std::ptrdiff_t>(take));
        if (chunk.bytes.empty())
        {
            link.to_server.pop_front();
        }
        budget.Charge(take, descriptors);
        m_server.Receive(client, bytes.data(), bytes.size(), &descriptor, descriptors, false, now);
    }
}

void Scene::Report(uint16_t type, uint16_t code, int32_t value)
{
    const auto time = static_cast<uint32_t>(SceneNow);
    m_input.push_back([this, type, code, value, time]
                      { m_seat.MouseRecord(type, code, value, time); });
}

void Scene::MovePointer(int32_t x, int32_t y)
{
    const auto tablet = [](int32_t pixel, int32_t side)
    { return static_cast<int32_t>((pixel * TabletRange + (side - 1) / 2) / (side - 1)); };
    Report(EV_ABS, ABS_X, tablet(x, m_width));
    Report(EV_ABS, ABS_Y, tablet(y, m_height));
    Report(EV_SYN, SYN_REPORT, 0);
    m_round.ApplyInput();
}

void Scene::Press(uint16_t button, bool down)
{
    Report(EV_KEY, button, down ? 1 : 0);
    Report(EV_SYN, SYN_REPORT, 0);
    m_round.ApplyInput();
}

void Scene::Click(int32_t x, int32_t y)
{
    MovePointer(x, y);
    Report(EV_KEY, BTN_LEFT, 1);
    Report(EV_SYN, SYN_REPORT, 0);
    Report(EV_KEY, BTN_LEFT, 0);
    Report(EV_SYN, SYN_REPORT, 0);
    m_round.ApplyInput();
}

void Scene::RightClick(int32_t x, int32_t y)
{
    MovePointer(x, y);
    Report(EV_KEY, BTN_RIGHT, 1);
    Report(EV_SYN, SYN_REPORT, 0);
    Report(EV_KEY, BTN_RIGHT, 0);
    Report(EV_SYN, SYN_REPORT, 0);
    m_round.ApplyInput();
}

void Scene::Drag(int32_t from_x, int32_t from_y, int32_t to_x, int32_t to_y)
{
    MovePointer(from_x, from_y);
    Press(BTN_LEFT, true);
    for (int step = 1; step <= UITestCore::DragSteps; ++step)
    {
        MovePointer(from_x + (to_x - from_x) * step / UITestCore::DragSteps,
                    from_y + (to_y - from_y) * step / UITestCore::DragSteps);
    }
    Press(BTN_LEFT, false);
}

void Scene::Scroll(int32_t x, int32_t y, int32_t down, int32_t right)
{
    MovePointer(x, y);
    // The wire counts notches up and left.
    if (down != 0)
    {
        Report(EV_REL, REL_WHEEL, -down);
    }
    if (right != 0)
    {
        Report(EV_REL, REL_HWHEEL, right);
    }
    Report(EV_SYN, SYN_REPORT, 0);
    m_round.ApplyInput();
}

void Scene::Click(const Element& element)
{
    const UI::Point at = CentreOf(element);
    Click(at.x, at.y);
}

void Scene::RightClick(const Element& element)
{
    const UI::Point at = CentreOf(element);
    RightClick(at.x, at.y);
}

void Scene::Drag(const Element& from, const Element& to)
{
    const UI::Point start = CentreOf(from);
    const UI::Point end = CentreOf(to);
    Drag(start.x, start.y, end.x, end.y);
}

void Scene::Scroll(const Element& element, int32_t down, int32_t right)
{
    const UI::Point at = CentreOf(element);
    Scroll(at.x, at.y, down, right);
}

void Scene::Hover(const Element& element)
{
    const UI::Point at = CentreOf(element);
    MovePointer(at.x, at.y);
}

UI::Point Scene::CentreOf(const Element& element)
{
    const UI::Rectangle screen = ScreenOf(element);
    return {screen.x + screen.width / 2, screen.y + screen.height / 2};
}

UI::Rectangle Scene::ScreenOf(const Element& element)
{
    for (const Root& root : RootsOf(""))
    {
        if (root.window != element.window || root.surface != element.surface)
        {
            continue;
        }
        int32_t x = 0;
        int32_t y = 0;
        if (element.whole)
        {
            REQUIRE(m_server.SurfaceOrigin(root.surface, &x, &y));
            const UI::Size size = root.application->HostOf(root.window)->GetSize();
            return {x, y, size.width, size.height};
        }
        const std::vector<UI::WalkedNode> walked = UI::WalkTree(*root.window);
        const std::vector<Desktop::SurfaceId> surfaces = SurfacesOf(root, walked);
        for (size_t at = 0; at < walked.size(); ++at)
        {
            if (walked[at].node.id == element.id && walked[at].node.role == element.role)
            {
                REQUIRE(surfaces[at] != 0);
                REQUIRE(m_server.SurfaceOrigin(surfaces[at], &x, &y));
                const UI::Rectangle& bounds = walked[at].node.bounds;
                return {x + bounds.x, y + bounds.y, bounds.width, bounds.height};
            }
        }
    }
    FAIL("the element " << UI::RoleName(element.role) << ":" << element.name
                        << " is gone\n"
                        << TreesOf(""));
    return {};
}

void Scene::Key(uint16_t code, uint32_t modifiers)
{
    Keys({{code, modifiers}});
}

void Scene::Key(const std::string& chord)
{
    Stroke stroke;
    if (!UITestCore::ParseChord(chord, &stroke))
    {
        FAIL("no key or modifier in \"" << chord << "\"");
    }
    Key(stroke.code, stroke.modifiers);
}

template <typename Body> uint32_t Scene::InjectAll(const std::vector<Body>& events)
{
    uint32_t status = Desktop::Wire::InjectDone;
    for (const Body& event : events)
    {
        const uint32_t answer = m_driver->Inject(event, [this] { RunRound(); });
        status = status == Desktop::Wire::InjectDone ? answer : status;
    }
    for (int step = 0; step < MaxSettleSteps && Move(0); ++step)
    {
    }
    return status;
}

uint32_t Scene::Inject(const std::string& chord)
{
    Stroke stroke;
    if (!UITestCore::ParseChord(chord, &stroke))
    {
        FAIL("no key or modifier in \"" << chord << "\"");
    }
    return InjectAll(UITestCore::ChordEvents(stroke));
}

uint32_t Scene::InjectClick(int32_t x, int32_t y, bool right, bool twice)
{
    return InjectAll(UITestCore::ClickEvents(x, y, right, twice));
}

uint32_t Scene::InjectClick(const Element& element, bool right, bool twice)
{
    const UI::Point at = CentreOf(element);
    return InjectClick(at.x, at.y, right, twice);
}

uint32_t Scene::InjectDrag(int32_t from_x, int32_t from_y, int32_t to_x, int32_t to_y)
{
    return InjectAll(UITestCore::DragEvents(from_x, from_y, to_x, to_y));
}

void Scene::Keys(const std::vector<Stroke>& strokes)
{
    const auto time = static_cast<uint32_t>(SceneNow);
    for (const Stroke& stroke : strokes)
    {
        for (const Desktop::KeyKind kind : {Desktop::KeyKind::Press, Desktop::KeyKind::Release})
        {
            m_input.push_back([this, stroke, kind, time]
                              { m_seat.KeyEvent(stroke.code, kind, stroke.modifiers, time); });
        }
    }
    m_round.ApplyInput();
}

bool Scene::Element::Has(UI::State state) const
{
    return (states & UI::Mask(state)) != 0;
}

UI::Point Scene::Element::Centre() const
{
    REQUIRE(placed);
    return {screen.x + screen.width / 2, screen.y + screen.height / 2};
}

std::vector<Scene::Root> Scene::RootsOf(const std::string& app) const
{
    std::vector<Root> roots;
    for (const std::unique_ptr<Program>& program : m_programs)
    {
        if (program->application == nullptr || program->exited)
        {
            continue;
        }
        UI::Application& application = *program->application;
        for (size_t index = 0; index < application.WindowCount(); ++index)
        {
            UI::Window* window = application.WindowAt(index);
            UI::WindowHost* host = application.HostOf(window);
            if (host == nullptr)
            {
                continue;
            }
            const Desktop::SurfaceId surface =
                m_server.FindSurface(program->client, host->GetWindow().Number());
            if (surface != 0 && (app.empty() || app == m_server.AppIdOf(surface) ||
                                 app == m_server.TitleOf(surface)))
            {
                roots.push_back({&application, window, surface});
            }
        }
    }
    return roots;
}

Desktop::SurfaceId Scene::OpenPopupOf(Desktop::SurfaceId window, uint32_t role) const
{
    for (auto popup = m_popups.rbegin(); popup != m_popups.rend(); ++popup)
    {
        const Desktop::SurfaceId surface = popup->surface;
        if (m_server.SurfaceExists(surface) && !m_server.PopupEnded(surface) &&
            m_server.RoleOf(surface) == role && m_server.PopupOwnerOf(surface) == window)
        {
            return surface;
        }
    }
    return 0;
}

std::string Scene::TreesOf(const std::string& app) const
{
    return UITestCore::Trees(*m_host, app);
}

std::vector<Desktop::SurfaceId> Scene::SurfacesOf(const Root& root,
                                                  const std::vector<UI::WalkedNode>& walked) const
{
    std::vector<Desktop::SurfaceId> surfaces(walked.size(), root.surface);
    uint32_t popup_role = 0;
    for (size_t at = 1; at < walked.size(); ++at)
    {
        if (walked[at].depth <= 1)
        {
            popup_role = 0;
            if (walked[at].node.relation == UI::Relation::PopupOf)
            {
                popup_role = walked[at].node.role == UI::Role::Tooltip ? Desktop::Wire::RoleTooltip
                                                                       : Desktop::Wire::RolePopup;
            }
        }
        surfaces[at] = popup_role != 0 ? OpenPopupOf(root.surface, popup_role) : root.surface;
    }
    return surfaces;
}

std::vector<Scene::Element> Scene::Search(const std::string& path)
{
    std::vector<Element> found;
    for (const UITestCore::Match& match : UITestCore::Search(*m_host, path))
    {
        for (const Root& root : RootsOf(""))
        {
            if (root.surface != match.window.handle)
            {
                continue;
            }
            Element element;
            element.application = root.application;
            element.window = root.window;
            element.surface = root.surface;
            element.role = match.node.role;
            element.name = match.node.name;
            if (match.whole)
            {
                element.whole = true;
                int32_t x = 0;
                int32_t y = 0;
                element.placed = m_server.SurfaceOrigin(root.surface, &x, &y);
                const UI::Size size = root.application->HostOf(root.window)->GetSize();
                element.screen = {x, y, size.width, size.height};
            }
            else
            {
                element.id = match.node.id;
                element.states = match.node.states;
                element.placed = m_host->ScreenRect(match.node, &element.screen);
            }
            found.push_back(element);
        }
    }
    return found;
}

Scene::Element Scene::Find(const std::string& path)
{
    const std::vector<Element> found = Search(path);
    if (found.size() != 1)
    {
        UITestCore::Match match;
        std::string failure;
        UITestCore::Find(*m_host, path, &match, &failure);
        FAIL(failure);
    }
    return found.front();
}

bool Scene::Exists(const std::string& path)
{
    return UITestCore::Exists(*m_host, path);
}

void Scene::MoveWindow(const Element& element, int32_t x, int32_t y)
{
    m_server.PlaceSurface(element.surface, x, y);
}

std::vector<Scene::Popup> Scene::OpenPopups() const
{
    std::vector<Popup> open;
    for (const Popup& popup : m_popups)
    {
        const uint32_t role = m_server.RoleOf(popup.surface);
        if (m_server.SurfaceExists(popup.surface) && !m_server.PopupEnded(popup.surface) &&
            (role == Desktop::Wire::RolePopup || role == Desktop::Wire::RoleTooltip))
        {
            open.push_back(popup);
        }
    }
    return open;
}

const std::vector<Scene::Mapped>& Scene::Windows() const
{
    return m_windows;
}

const Graphics::Surface& Scene::Screen() const
{
    return m_screen;
}

Desktop::SceneFile Scene::Describe() const
{
    Desktop::SceneFile file;
    m_desk.Describe(&file);
    return file;
}

int64_t Scene::Now() const
{
    return m_server.UiNow();
}

void Scene::WatchArea(const UI::Rectangle& area)
{
    m_watched = area;
    m_watched_hash = HashOfWatched();
    m_area_changes = 0;
}

uint64_t Scene::AreaChanges() const
{
    return m_area_changes;
}

uint64_t Scene::HashOfWatched() const
{
    uint64_t hash = 1469598103934665603ULL;
    for (int32_t y = std::max(m_watched.y, 0);
         y < std::min(m_watched.y + m_watched.height, m_height); ++y)
    {
        for (int32_t x = std::max(m_watched.x, 0);
             x < std::min(m_watched.x + m_watched.width, m_width); ++x)
        {
            hash = (hash ^ m_screen.PixelAt(x, y)) * 1099511628211ULL;
        }
    }
    return hash;
}

void Scene::WindowMapped(Desktop::SurfaceId surface, int32_t x, int32_t y, uint32_t, uint32_t)
{
    m_windows.push_back({surface, x, y});
}

void Scene::WindowUnmapped(Desktop::SurfaceId surface)
{
    std::erase_if(m_windows, [surface](const Mapped& window) { return window.surface == surface; });
}

void Scene::WindowCloseRequested(Desktop::SurfaceId) {}

void Scene::PopupMapped(Desktop::SurfaceId surface, int32_t x, int32_t y, uint32_t width,
                        uint32_t height)
{
    const Popup placed = {surface, x, y, static_cast<int32_t>(width), static_cast<int32_t>(height)};
    for (Popup& popup : m_popups)
    {
        if (popup.surface == surface)
        {
            popup = placed;
            return;
        }
    }
    m_popups.push_back(placed);
}

} // namespace FeatherOS::Testing
