#include <catch2/catch_test_macros.hpp>

#include "user/desktop/session/control.h"
#include "user/desktop/session/directory_source.h"
#include "user/auth/shadow.h"
#include "user/desktop/session/gate.h"
#include "user/desktop/session/greeter_wire.h"
#include "user/desktop/session/launch_plan.h"
#include "user/desktop/session/registry.h"
#include "user/desktop/session/session_server.h"
#include "user/desktop/session/supervisor.h"

#include <fcntl.h>
#include <poll.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <deque>
#include <map>
#include <string>
#include <vector>

using namespace FeatherOS::Desktop::Session;
namespace Wire = FeatherOS::Desktop::Wire;
namespace Session = FeatherOS::Desktop::Session;

namespace
{

using Bytes = std::vector<uint8_t>;
using ReadyBody = FeatherOS::Desktop::Session::Ready;
using StuckBody = FeatherOS::Desktop::Session::Stuck;

LaunchPlan MakePlan(const std::string& id, bool single = false, uint32_t role = 0)
{
    AppEntry entry;
    entry.id = id;
    entry.role = role;
    entry.name = "App " + id;
    entry.command = "/system/" + id + " --flag";
    entry.flags = single ? AppSingle : 0;
    LaunchPlan plan;
    uint32_t status = 0;
    REQUIRE(PlanLaunch(entry, 0, 0, &plan, &status));
    return plan;
}

// A process table, a channel and a clock-less host in one: every call is recorded in `events` in
// the order it happened, which is what the gate's rule (I2) is about.
class FakeHost final : public Host
{
public:
    struct Proc
    {
        uint64_t process = 0;
        SpawnRequest request;
        bool alive = true;
        bool reaped = false;
        bool gate_open = false;
        bool term = false;
        bool killed = false;
    };

    bool Spawn(const SpawnRequest& request, uint64_t* process) override
    {
        events.push_back("spawn " + KindName(request.kind));
        console.push_back("spawn " + KindName(request.kind));
        if (failing_kinds[static_cast<size_t>(request.kind)])
        {
            return false;
        }
        // The kernel's limit on live children of a process; one that ended is a child until it is
        // reaped.
        size_t children = 0;
        for (const Proc& existing : procs)
        {
            children += existing.reaped ? 0 : 1;
        }
        if (children >= MaxChildren)
        {
            ++refused_by_limit;
            return false;
        }
        Proc proc;
        proc.process = next_process++;
        proc.request = request;
        procs.push_back(proc);
        *process = proc.process;
        if (request.kind == Kind::Compositor)
        {
            inbox.clear();
            channel_closed = false;
        }
        if (request.kind == Kind::Greeter)
        {
            greeter_inbox.clear();
            greeter_open = true;
        }
        return true;
    }

    void OpenGate(uint64_t process) override
    {
        Proc* proc = Find(process);
        REQUIRE(proc != nullptr);
        REQUIRE(proc->request.gate);
        if (!proc->gate_open)
        {
            events.push_back("gate " + std::to_string(process));
            // I2: the grant of this process is in what was written before its gate opens.
            if (!proc->reaped)
            {
                gates_without_grant += Granted(process) ? 0 : 1;
            }
        }
        proc->gate_open = true;
    }

    bool Reap(uint64_t* process, uint32_t* status) override
    {
        if (ended.empty())
        {
            return false;
        }
        *process = ended.front().first;
        *status = ended.front().second;
        ended.pop_front();
        Proc* proc = Find(*process);
        REQUIRE(proc != nullptr);
        REQUIRE(!proc->reaped);
        proc->reaped = true;
        return true;
    }

    void Signal(uint64_t process, bool kill) override
    {
        Proc* proc = Find(process);
        if (proc == nullptr)
        {
            // kill() of a process that is not a child: the real host ignores it.
            ++signals_to_strangers;
            return;
        }
        if (proc->reaped || !proc->alive)
        {
            ++signals_after_end;
        }
        events.push_back(std::string(kill ? "kill " : "term ") + std::to_string(process));
        if (kill)
        {
            proc->killed = true;
            End(process, 137);
        }
        else
        {
            proc->term = true;
            if (term_ends)
            {
                End(process, 143);
            }
        }
    }

    int64_t Read(uint8_t* buffer, size_t capacity) override
    {
        // A socket that was closed still has what was written before it: data first, then the end.
        if (channel_closed && inbox.empty())
        {
            return -1;
        }
        const size_t count = std::min(capacity, inbox.size());
        std::memcpy(buffer, inbox.data(), count);
        inbox.erase(inbox.begin(), inbox.begin() + static_cast<std::ptrdiff_t>(count));
        return static_cast<int64_t>(count);
    }

    int64_t Write(const uint8_t* bytes, size_t length) override
    {
        if (write_error)
        {
            return -1;
        }
        const size_t taken = std::min(length, write_limit);
        write_limit -= taken;
        written.insert(written.end(), bytes, bytes + taken);
        if (taken != 0)
        {
            events.push_back("write " + std::to_string(taken));
        }
        return static_cast<int64_t>(taken);
    }

    NameStatus BindName() override
    {
        ++name_calls;
        return name;
    }

    bool IsSessionLeader() override
    {
        return leader;
    }

    void Sync() override
    {
        events.push_back("sync");
    }

    bool LoadIdentity(uint32_t uid, SessionIdentity* identity) override
    {
        *identity = SessionIdentity{};
        if (!identity_readable)
        {
            return false;
        }
        std::strcpy(identity->account.name, "mark");
        std::strcpy(identity->account.home, "/home/mark");
        identity->account.uid = identity_uid != 0 ? identity_uid : uid;
        identity->account.gid = identity_gid;
        return true;
    }

    bool Power(bool restart) override
    {
        events.push_back(restart ? "restart" : "poweroff");
        ++power_calls;
        return power_ok;
    }

    void Log(const char* text) override
    {
        logs.push_back(text);
    }

    bool GrantDrop(uint32_t uid, const DropGrant& drop) override
    {
        drops.emplace_back(uid, drop);
        return portal_up;
    }

    bool IdentifyDocument(int descriptor, const char* path, uint64_t* volume,
                          uint64_t* node) override
    {
        static_cast<void>(path);
        *volume = 7;
        *node = static_cast<uint64_t>(descriptor);
        return document_stale == false;
    }
    bool portal_up = true;
    bool document_stale = false;

    bool LoadGrants(uint32_t, GrantStore* store) override
    {
        store->Parse(grant_text);
        return true;
    }

    bool SaveGrants(const SessionIdentity&, const GrantStore& store) override
    {
        if (!save_works)
        {
            return false;
        }
        grant_text = store.Format();
        ++saves;
        return true;
    }

    bool PathExists(const std::string& path) override
    {
        return std::find(missing.begin(), missing.end(), path) == missing.end();
    }

    GrantFolder CheckGrantFolder(const std::string& path, std::string_view /*home*/) override
    {
        if (std::find(linked.begin(), linked.end(), path) != linked.end())
        {
            return GrantFolder::Link;
        }
        return PathExists(path) ? GrantFolder::Present : GrantFolder::Missing;
    }

    bool ViewHolds(uint64_t /*process*/, const std::vector<std::string>& paths) override
    {
        view_checked.insert(view_checked.end(), paths.begin(), paths.end());
        for (const std::string& path : paths)
        {
            if (std::find(swapped.begin(), swapped.end(), path) != swapped.end())
            {
                return false;
            }
        }
        return true;
    }

    void EndViewHolders(uint64_t origin) override
    {
        view_ended.push_back(origin);
        live_origins.erase(std::remove(live_origins.begin(), live_origins.end(), origin),
                           live_origins.end());
    }

    bool HasViewHolders(uint64_t origin) override
    {
        return std::find(live_origins.begin(), live_origins.end(), origin) != live_origins.end();
    }

    std::string grant_text;
    bool save_works = true;
    int saves = 0;
    std::vector<std::string> missing;
    std::vector<uint64_t> view_ended;
    // Granted folders that are links, and ones a link replaced between the check and the spawn.
    std::vector<std::string> linked;
    std::vector<std::string> swapped;
    std::vector<std::string> view_checked;
    // View origins with a process still alive besides the one desktop launched.
    std::vector<uint64_t> live_origins;

    int64_t ReadGreeter(uint8_t* buffer, size_t capacity) override
    {
        if (greeter_inbox.empty())
        {
            return greeter_open ? 0 : -1;
        }
        const size_t count = std::min(capacity, greeter_inbox.size());
        std::memcpy(buffer, greeter_inbox.data(), count);
        greeter_inbox.erase(greeter_inbox.begin(),
                            greeter_inbox.begin() + static_cast<std::ptrdiff_t>(count));
        return static_cast<int64_t>(count);
    }

    int64_t WriteGreeter(const uint8_t* bytes, size_t length) override
    {
        if (!greeter_open)
        {
            return -1;
        }
        greeter_written.insert(greeter_written.end(), bytes, bytes + length);
        return static_cast<int64_t>(length);
    }

    bool LoadPerson(Person* person, uint32_t) override
    {
        *person = Person{};
        if (!accounts_readable)
        {
            return false;
        }
        std::strcpy(person->account.name, "mark");
        std::strcpy(person->account.full_name, "Mark");
        person->account.uid = 1000;
        person->account.gid = 1000;
        person->password = PersonPassword::Set;
        const uint8_t salt[FeatherOS::User::Auth::SaltSize] = {1, 2, 3, 4, 5, 6, 7, 8,
                                                               9, 1, 2, 3, 4, 5, 6, 7};
        if (check_iterations > 1000)
        {
            // Too long to compute here, and only ever abandoned: a made-up digest parses.
            snprintf(person->hash, sizeof(person->hash), "$fp1$%u$%032x$%064x", check_iterations,
                     1U, 2U);
        }
        else
        {
            FeatherOS::User::Auth::MakeHash("hunter2", 7, salt, check_iterations, person->hash);
        }
        return true;
    }

    int64_t Milliseconds() override
    {
        return clock;
    }

    bool DeafenConsole() override
    {
        console.push_back("deafen");
        return true;
    }

    bool HoldConsoles(bool on) override
    {
        console.push_back(on ? "hold on" : "hold off");
        return true;
    }

    void PrepareLogin() override
    {
        console.push_back("prepare login");
    }

    void CloseGreeter() override
    {
        greeter_open = false;
    }

    void GreeterSays(const Bytes& frame)
    {
        greeter_inbox.insert(greeter_inbox.end(), frame.begin(), frame.end());
    }

    template <typename Body> void GreeterSends(const Body& body)
    {
        uint8_t frame[MaxFrameSize];
        const size_t size = EncodeGreeter(body, frame, sizeof(frame));
        REQUIRE(size != 0);
        GreeterSays(Bytes(frame, frame + size));
    }

    std::vector<GreeterMessage> ToGreeter() const
    {
        GreeterDecoder decoder(GreeterDirection::ToGreeter);
        std::vector<GreeterMessage> out;
        size_t offset = 0;
        while (offset < greeter_written.size())
        {
            const size_t used =
                decoder.Feed(greeter_written.data() + offset, greeter_written.size() - offset);
            REQUIRE(used != 0);
            offset += used;
            GreeterMessage message;
            while (decoder.Next(&message) == Wire::DecodeStatus::Ready)
            {
                out.push_back(message);
            }
        }
        return out;
    }

    Proc* Find(uint64_t process)
    {
        for (Proc& proc : procs)
        {
            if (proc.process == process)
            {
                return &proc;
            }
        }
        return nullptr;
    }

    // The newest process of a kind.
    Proc* Last(Kind kind)
    {
        for (size_t index = procs.size(); index > 0; --index)
        {
            if (procs[index - 1].request.kind == kind)
            {
                return &procs[index - 1];
            }
        }
        return nullptr;
    }

    size_t Spawned(Kind kind) const
    {
        size_t count = 0;
        for (const Proc& proc : procs)
        {
            count += proc.request.kind == kind ? 1 : 0;
        }
        return count;
    }

    void End(uint64_t process, uint32_t status)
    {
        Proc* proc = Find(process);
        REQUIRE(proc != nullptr);
        if (!proc->alive)
        {
            return;
        }
        proc->alive = false;
        ended.emplace_back(process, status);
    }

    void CompositorSays(ControlOp op, const void* body, size_t size)
    {
        uint8_t frame[MaxFrameSize];
        const size_t length = EncodeControl(op, body, size, frame, sizeof(frame));
        REQUIRE(length != 0);
        inbox.insert(inbox.end(), frame, frame + length);
    }

    void Ready()
    {
        CompositorSays(ControlOp::Ready, &ready_body, sizeof(ready_body));
    }

    void Stuck(uint64_t process)
    {
        StuckBody body = {static_cast<uint32_t>(process), static_cast<uint32_t>(process >> 32)};
        CompositorSays(ControlOp::Stuck, &body, sizeof(body));
    }

    // What the compositor has been sent, decoded.
    std::vector<ControlMessage> Sent() const
    {
        std::vector<ControlMessage> messages;
        ControlDecoder decoder(ControlDirection::ToCompositor);
        size_t offset = 0;
        while (offset < written.size())
        {
            offset += decoder.Feed(written.data() + offset, written.size() - offset);
            ControlMessage message;
            while (decoder.Next(&message) == Wire::DecodeStatus::Ready)
            {
                if (message.op != ControlOp::SetSession)
                {
                    messages.push_back(message);
                }
            }
            if (decoder.Failed())
            {
                break;
            }
        }
        return messages;
    }

    bool Granted(uint64_t process) const
    {
        for (const ControlMessage& message : Sent())
        {
            if (message.op == ControlOp::Grant &&
                ProcessOf(message.body.grant.process_low, message.body.grant.process_high) ==
                    process)
            {
                return true;
            }
        }
        return false;
    }

    size_t Count(ControlOp op) const
    {
        size_t count = 0;
        for (const ControlMessage& message : Sent())
        {
            count += message.op == op ? 1 : 0;
        }
        return count;
    }

    void Pong(uint32_t serial)
    {
        Session::Pong body = {serial};
        CompositorSays(ControlOp::Pong, &body, sizeof(body));
    }

    uint32_t LastPingSerial() const
    {
        uint32_t serial = 0;
        for (const ControlMessage& message : Sent())
        {
            serial = message.op == ControlOp::Ping ? message.body.ping.serial : serial;
        }
        return serial;
    }

    static std::string KindName(Kind kind)
    {
        static const char* const Names[] = {"compositor", "shell",     "reader",
                                            "app",        "textshell", "greeter"};
        return Names[static_cast<size_t>(kind)];
    }

    // The console's calls and the spawns, in order.
    std::vector<std::string> console;
    Bytes greeter_inbox;
    Bytes greeter_written;
    bool greeter_open = false;
    bool accounts_readable = true;
    uint32_t check_iterations = 40;
    int64_t clock = 0;
    std::vector<Proc> procs;
    uint64_t next_process = 100;
    std::deque<std::pair<uint64_t, uint32_t>> ended;
    Bytes inbox;
    Bytes written;
    // The bytes the channel takes before it is full; a test refills it.
    size_t write_limit = SIZE_MAX;
    bool write_error = false;
    bool channel_closed = false;
    NameStatus name = NameStatus::Bound;
    int name_calls = 0;
    bool leader = true;
    bool power_ok = true;
    bool identity_readable = true;
    // 0: the uid asked for.
    uint32_t identity_uid = 0;
    uint32_t identity_gid = 1000;
    int power_calls = 0;
    bool term_ends = false;
    bool failing_kinds[6] = {};
    size_t signals_after_end = 0;
    size_t signals_to_strangers = 0;
    size_t refused_by_limit = 0;
    size_t gates_without_grant = 0;
    std::vector<std::string> events;
    std::vector<std::string> logs;
    std::vector<std::pair<uint32_t, DropGrant>> drops;
    ReadyBody ready_body = {1024, 768};
};

Config BasicConfig()
{
    Config config;
    config.compositor = {"/system/compositor", "--session-fd", "3"};
    config.shell = {"/system/shell-ui"};
    config.text_shell = {"/system/shell"};
    return config;
}

struct Rig
{
    explicit Rig(Config config = BasicConfig()) : supervisor(host, std::move(config)) {}

    void Boot(int64_t now = 0)
    {
        host.clock = now;
        supervisor.Start(now);
        supervisor.Step(now);
        host.Ready();
        supervisor.Step(now);
    }

    void At(int64_t now)
    {
        host.clock = now;
        supervisor.Step(now);
    }

    // Steps of 100 ms up to `to`, as the loop runs: a longer gap is `desktop`'s own lateness.
    void Walk(int64_t from, int64_t to)
    {
        for (int64_t now = from; now <= to; now += 100)
        {
            host.clock = now;
            supervisor.Step(now);
        }
        host.clock = to;
        supervisor.Step(to);
    }

    FakeHost host;
    Supervisor supervisor;
};

} // namespace

TEST_CASE("supervisor starts the compositor with the channel, then the shell on Ready",
          "[supervisor]")
{
    Rig rig;
    rig.supervisor.Start(0);
    REQUIRE(rig.host.procs.size() == 1);
    const FakeHost::Proc& compositor = rig.host.procs[0];
    CHECK(compositor.request.kind == Kind::Compositor);
    CHECK(compositor.request.control);
    CHECK(!compositor.request.gate);
    CHECK(!compositor.request.detached);
    CHECK(!rig.supervisor.CompositorRunning());
    rig.At(0);
    CHECK(rig.host.procs.size() == 1);

    rig.host.Ready();
    rig.At(10);
    CHECK(rig.supervisor.CompositorRunning());
    REQUIRE(rig.host.procs.size() == 2);
    const FakeHost::Proc& shell = rig.host.procs[1];
    CHECK(shell.request.kind == Kind::Shell);
    CHECK(shell.request.gate);
    const std::vector<ControlMessage> sent = rig.host.Sent();
    REQUIRE(sent.size() == 1);
    CHECK(sent[0].op == ControlOp::Grant);
    CHECK(ProcessOf(sent[0].body.grant.process_low, sent[0].body.grant.process_high) ==
          shell.process);
    CHECK(sent[0].body.grant.roles == RoleShell);
    CHECK(std::string(sent[0].body.grant.app_id) == "shell");
    CHECK(shell.gate_open);
}

TEST_CASE("supervisor gives only its first compositor the boot veil", "[supervisor]")
{
    Config config = BasicConfig();
    config.boot_veil = true;
    Rig rig(config);
    rig.Boot();
    CHECK(rig.host.procs[0].request.words.back() == "--boot-veil");
    rig.host.End(rig.host.Last(Kind::Compositor)->process, 139);
    rig.Walk(1000, 6000);
    REQUIRE(rig.host.Spawned(Kind::Compositor) == 2);
    CHECK(rig.host.Last(Kind::Compositor)->request.words == config.compositor);
}

TEST_CASE("supervisor writes a grant before the gate of its process opens", "[supervisor]")
{
    Rig rig;
    rig.Boot();
    // Every gate of the run so far opened after its grant (I2).
    CHECK(rig.host.gates_without_grant == 0);
    uint8_t frame[MaxFrameSize];
    SetSession open = {};
    open.phase = static_cast<uint32_t>(SessionPhase::Active);
    open.look = static_cast<uint32_t>(SessionLook::Wallpaper);
    const size_t opening = EncodeControl(open, frame, sizeof(frame));
    const auto grant = std::find(rig.host.events.begin(), rig.host.events.end(),
                                 "write " + std::to_string(96 + opening));
    const auto gate = std::find(rig.host.events.begin(), rig.host.events.end(), "gate 101");
    REQUIRE(grant != rig.host.events.end());
    REQUIRE(gate != rig.host.events.end());
    CHECK(grant < gate);

    SECTION("a channel that takes the grant in pieces keeps the gate shut until it is whole")
    {
        Rig slow;
        slow.host.write_limit = 0;
        slow.supervisor.Start(0);
        slow.host.Ready();
        slow.At(0);
        const uint64_t shell = slow.host.Last(Kind::Shell)->process;
        CHECK(!slow.host.Last(Kind::Shell)->gate_open);
        CHECK(slow.supervisor.WantsWrite());
        slow.host.write_limit = 30;
        slow.At(1);
        slow.host.write_limit = 30;
        slow.At(2);
        CHECK(!slow.host.Find(shell)->gate_open);
        CHECK(slow.host.written.size() == 60);
        slow.host.write_limit = 30;
        slow.At(3);
        CHECK(!slow.host.Find(shell)->gate_open);
        slow.host.write_limit = 30;
        slow.At(4);
        CHECK(slow.host.written.size() == sizeof(Grant) + 8 + opening);
        CHECK(slow.host.Find(shell)->gate_open);
        CHECK(slow.host.gates_without_grant == 0);
        CHECK(!slow.supervisor.WantsWrite());
    }
}

TEST_CASE("supervisor launches an app granted by process, with the user's flag as asked",
          "[supervisor]")
{
    Rig rig;
    rig.Boot();
    const Started first = rig.supervisor.Launch(MakePlan("alpha"), true, 20);
    REQUIRE(first.status == static_cast<uint32_t>(LaunchStatus::Started));
    const Started second = rig.supervisor.Launch(MakePlan("beta"), false, 20);
    REQUIRE(second.status == static_cast<uint32_t>(LaunchStatus::Started));
    const FakeHost::Proc* alpha = rig.host.Find(first.process);
    REQUIRE(alpha != nullptr);
    CHECK(alpha->request.kind == Kind::App);
    CHECK(alpha->request.detached);
    CHECK(alpha->request.gate);
    CHECK(alpha->request.words == std::vector<std::string>{"/system/alpha", "--flag"});
    CHECK(alpha->gate_open);

    std::vector<Grant> grants;
    for (const ControlMessage& message : rig.host.Sent())
    {
        if (message.op == ControlOp::Grant && message.body.grant.roles == 0)
        {
            grants.push_back(message.body.grant);
        }
    }
    REQUIRE(grants.size() == 2);
    CHECK(std::string(grants[0].app_id) == "alpha");
    CHECK(grants[0].flags == GrantByUser);
    CHECK(std::string(grants[1].app_id) == "beta");
    CHECK(grants[1].flags == 0);
    CHECK(rig.supervisor.RunningApp("alpha") == first.process);
    CHECK(rig.supervisor.RunningApp("gamma") == 0);
    CHECK(rig.host.gates_without_grant == 0);
}

TEST_CASE("supervisor refuses a launch while the compositor is not running", "[supervisor]")
{
    Rig rig;
    rig.supervisor.Start(0);
    CHECK(rig.supervisor.Launch(MakePlan("alpha"), true, 1).status ==
          static_cast<uint32_t>(LaunchStatus::CannotStart));
    rig.host.Ready();
    rig.At(2);
    CHECK(rig.supervisor.Launch(MakePlan("alpha"), true, 3).status == 0);
    rig.host.failing_kinds[static_cast<size_t>(Kind::App)] = true;
    CHECK(rig.supervisor.Launch(MakePlan("beta"), true, 4).status ==
          static_cast<uint32_t>(LaunchStatus::CannotStart));
}

TEST_CASE("supervisor counts the compositor, the shell and the reader against the launch limit",
          "[supervisor]")
{
    auto fill = [](Config config, size_t expected)
    {
        Rig rig(std::move(config));
        rig.Boot();
        size_t started = 0;
        for (size_t index = 0; index < MaxChildren + 6; ++index)
        {
            const Started result =
                rig.supervisor.Launch(MakePlan("app" + std::to_string(index)), false, 5);
            if (result.status == 0)
            {
                ++started;
            }
            else
            {
                CHECK(result.status == static_cast<uint32_t>(LaunchStatus::TooManyPrograms));
            }
        }
        CHECK(started == expected);
        // The kernel's limit on live children is never passed: compositor, shell, reader, apps.
        size_t alive = 0;
        for (const FakeHost::Proc& proc : rig.host.procs)
        {
            alive += proc.alive ? 1 : 0;
        }
        CHECK(alive <= MaxChildren);
    };
    fill(BasicConfig(), MaxChildren - 2);
    Config with_reader = BasicConfig();
    with_reader.reader = {"/system/uitest", "--serve"};
    fill(with_reader, MaxChildren - 3);
    Config without_shell = BasicConfig();
    without_shell.shell.clear();
    fill(without_shell, MaxChildren - 1);
}

TEST_CASE("supervisor T31: twenty apps run at once, each with the rights of its entry",
          "[supervisor]")
{
    Rig rig;
    rig.Boot();
    std::vector<uint64_t> processes;
    for (size_t index = 0; index < 20; ++index)
    {
        const Started result =
            rig.supervisor.Launch(MakePlan("app" + std::to_string(index)), false, 5);
        REQUIRE(result.status == static_cast<uint32_t>(LaunchStatus::Started));
        processes.push_back(result.process);
    }
    for (const uint64_t process : processes)
    {
        const FakeHost::Proc* proc = rig.host.Find(process);
        REQUIRE(proc != nullptr);
        CHECK(proc->request.rights == UnconfinedAppRights);
    }
    CHECK(rig.supervisor.ChildCount() >= 22);
}

TEST_CASE("supervisor S7-2: a launch passes the rights of the entry to the host", "[supervisor]")
{
    Rig rig;
    rig.Boot();
    AppEntry entry;
    entry.id = "quiet";
    entry.name = "Quiet";
    entry.command = "/system/quiet";
    entry.rights = FeatherOS::User::RightSignal | FeatherOS::User::RightService;
    LaunchPlan plan;
    uint32_t status = 0;
    REQUIRE(PlanLaunch(entry, 0, 0, &plan, &status));
    const Started result = rig.supervisor.Launch(plan, true, 5);
    REQUIRE(result.status == static_cast<uint32_t>(LaunchStatus::Started));
    const FakeHost::Proc* proc = rig.host.Find(result.process);
    REQUIRE(proc != nullptr);
    CHECK(proc->request.rights == FeatherOS::User::RightSignal);
}

TEST_CASE("supervisor starts the app of --start once, as the user's", "[supervisor]")
{
    Config config = BasicConfig();
    config.start.push_back(MakePlan("first"));
    Rig rig(std::move(config));
    rig.Boot();
    REQUIRE(rig.host.Spawned(Kind::App) == 1);
    const std::vector<ControlMessage> sent = rig.host.Sent();
    REQUIRE(sent.size() == 2);
    CHECK(std::string(sent[1].body.grant.app_id) == "first");
    CHECK(sent[1].body.grant.flags == GrantByUser);

    // The compositor comes back without the apps, and --start does not run again.
    rig.host.End(rig.host.Last(Kind::Compositor)->process, 1);
    rig.At(100);
    rig.At(100);
    rig.At(2200);
    rig.At(4200);
    rig.At(4201);
    REQUIRE(rig.host.Spawned(Kind::Compositor) == 2);
    rig.host.Ready();
    rig.At(4300);
    CHECK(rig.host.Spawned(Kind::App) == 1);
    CHECK(rig.host.Spawned(Kind::Shell) == 2);
}

TEST_CASE("supervisor restarts the shell at once, and from the fifth end in 60 s every 30 s",
          "[supervisor]")
{
    Rig rig;
    rig.Boot();
    int64_t now = 100;
    for (int round = 1; round <= 4; ++round)
    {
        const uint64_t old_shell = rig.host.Last(Kind::Shell)->process;
        rig.host.End(old_shell, 1);
        rig.At(now);
        REQUIRE(rig.host.Spawned(Kind::Shell) == static_cast<size_t>(round + 1));
        CHECK(rig.host.Last(Kind::Shell)->process != old_shell);
        CHECK(rig.host.Last(Kind::Shell)->gate_open);
        now += 1000;
    }
    // The fifth end: nothing for 30 s.
    rig.host.End(rig.host.Last(Kind::Shell)->process, 1);
    const int64_t fifth = now;
    rig.At(fifth);
    CHECK(rig.host.Spawned(Kind::Shell) == 5);
    rig.At(fifth + 29999);
    CHECK(rig.host.Spawned(Kind::Shell) == 5);
    CHECK(rig.supervisor.NextDeadline() == fifth + 30000);
    rig.At(fifth + 30000);
    CHECK(rig.host.Spawned(Kind::Shell) == 6);
    // And the next one, 30 s after the end, not at once.
    rig.host.End(rig.host.Last(Kind::Shell)->process, 1);
    rig.At(fifth + 31000);
    CHECK(rig.host.Spawned(Kind::Shell) == 6);
    rig.At(fifth + 61000);
    CHECK(rig.host.Spawned(Kind::Shell) == 7);

    SECTION("ends older than 60 s do not count")
    {
        Rig quiet;
        quiet.Boot();
        for (int round = 0; round < 8; ++round)
        {
            quiet.host.End(quiet.host.Last(Kind::Shell)->process, 1);
            quiet.At(100 + round * 61000);
            CHECK(quiet.host.Spawned(Kind::Shell) == static_cast<size_t>(round + 2));
        }
    }
}

TEST_CASE("supervisor tells the compositor an app ended badly before it revokes it", "[supervisor]")
{
    Rig rig;
    rig.Boot();
    const uint64_t bad = rig.supervisor.Launch(MakePlan("bad"), false, 10).process;
    const uint64_t good = rig.supervisor.Launch(MakePlan("good"), false, 10).process;
    const size_t before = rig.host.Sent().size();
    rig.host.End(bad, 139);
    rig.host.End(good, 0);
    rig.At(50);
    const std::vector<ControlMessage> sent = rig.host.Sent();
    REQUIRE(sent.size() == before + 3);
    CHECK(sent[before].op == ControlOp::AppEnded);
    CHECK(ProcessOf(sent[before].body.ended.process_low, sent[before].body.ended.process_high) ==
          bad);
    CHECK(sent[before].body.ended.status == 139);
    CHECK(sent[before + 1].op == ControlOp::Revoke);
    CHECK(ProcessOf(sent[before + 1].body.revoke.process_low,
                    sent[before + 1].body.revoke.process_high) == bad);
    CHECK(sent[before + 2].op == ControlOp::Revoke);
    CHECK(ProcessOf(sent[before + 2].body.revoke.process_low,
                    sent[before + 2].body.revoke.process_high) == good);
    CHECK(rig.supervisor.RunningApp("bad") == 0);
}

TEST_CASE("supervisor revokes the shell without an AppEnded, then grants the new one",
          "[supervisor]")
{
    Rig rig;
    rig.Boot();
    const uint64_t old_shell = rig.host.Last(Kind::Shell)->process;
    rig.host.End(old_shell, 139);
    rig.At(50);
    const std::vector<ControlMessage> sent = rig.host.Sent();
    REQUIRE(sent.size() == 3);
    CHECK(sent[1].op == ControlOp::Revoke);
    CHECK(sent[2].op == ControlOp::Grant);
    CHECK(rig.host.Count(ControlOp::AppEnded) == 0);
    CHECK(sent[2].body.grant.roles == RoleShell);
}

TEST_CASE("supervisor kills the shell the compositor calls stuck, and nothing else", "[supervisor]")
{
    SECTION("the living shell")
    {
        Rig rig;
        rig.Boot();
        const uint64_t shell = rig.host.Last(Kind::Shell)->process;
        rig.host.Stuck(shell);
        rig.At(100);
        CHECK(rig.host.Find(shell)->killed);
        CHECK(rig.host.Spawned(Kind::Shell) == 1);
        // It is restarted once the end is reaped.
        rig.At(101);
        CHECK(rig.host.Spawned(Kind::Shell) == 2);
    }
    SECTION("another process, an app, an unknown one")
    {
        Rig rig;
        rig.Boot();
        const uint64_t app = rig.supervisor.Launch(MakePlan("alpha"), true, 10).process;
        rig.host.Stuck(app);
        rig.host.Stuck(9999);
        rig.host.Stuck(rig.host.Last(Kind::Compositor)->process);
        rig.At(100);
        for (const FakeHost::Proc& proc : rig.host.procs)
        {
            CHECK(!proc.killed);
        }
        CHECK(rig.host.signals_to_strangers == 0);
    }
    SECTION("not with the watchdog off")
    {
        Config config = BasicConfig();
        config.watchdog = false;
        Rig rig(std::move(config));
        rig.Boot();
        rig.host.Stuck(rig.host.Last(Kind::Shell)->process);
        rig.At(100);
        CHECK(!rig.host.Last(Kind::Shell)->killed);
    }
    SECTION("a shell that ended already is not signalled")
    {
        Rig rig;
        rig.Boot();
        const uint64_t shell = rig.host.Last(Kind::Shell)->process;
        rig.host.End(shell, 1);
        rig.At(100);
        rig.host.Stuck(shell);
        rig.At(110);
        CHECK(rig.host.signals_after_end == 0);
        CHECK(!rig.host.Find(shell)->killed);
    }
}

TEST_CASE("supervisor kills every program with a role that the compositor calls stuck",
          "[supervisor]")
{
    Config config = BasicConfig();
    config.reader = {"/system/uitest", "--serve"};
    Rig rig(std::move(config));
    rig.Boot();
    const uint64_t reader = rig.host.Last(Kind::Reader)->process;
    const uint64_t settings =
        rig.supervisor.Launch(MakePlan("settings", false, RoleSettings), true, 10).process;
    const uint64_t plain = rig.supervisor.Launch(MakePlan("plain"), true, 10).process;
    rig.host.Stuck(reader);
    rig.host.Stuck(settings);
    rig.host.Stuck(plain);
    rig.At(100);
    CHECK(rig.host.Find(reader)->killed);
    CHECK(rig.host.Find(settings)->killed);
    CHECK(!rig.host.Find(plain)->killed);
    // The reader is started again like the shell; the settings app's end is reported.
    rig.At(101);
    CHECK(rig.host.Spawned(Kind::Reader) == 2);
    CHECK(rig.host.Count(ControlOp::AppEnded) == 1);
    CHECK(rig.host.signals_to_strangers == 0);
}

TEST_CASE("supervisor offers its channel to poll only while it can carry bytes", "[supervisor]")
{
    Config config = BasicConfig();
    config.shell.clear();
    Rig rig(std::move(config));
    rig.host.term_ends = true;
    rig.supervisor.Start(0);
    CHECK(rig.supervisor.ChannelOpen());
    rig.host.Ready();
    rig.At(0);
    CHECK(rig.supervisor.ChannelOpen());
    // The compositor ends and nothing else runs: a new one starts, with a channel of its own.
    rig.host.End(rig.host.Last(Kind::Compositor)->process, 1);
    rig.At(10);
    CHECK(rig.host.Spawned(Kind::Compositor) == 2);
    CHECK(rig.supervisor.ChannelOpen());
    for (int round = 0; round < 2; ++round)
    {
        rig.host.End(rig.host.Last(Kind::Compositor)->process, 1);
        rig.At(20 + round);
    }
    CHECK(rig.supervisor.InTextShell());
    CHECK(!rig.supervisor.ChannelOpen());
    rig.host.End(rig.host.Last(Kind::TextShell)->process, 0);
    rig.At(1000);
    CHECK(!rig.supervisor.ChannelOpen());
    int code = 0;
    CHECK(rig.supervisor.Finished(MinimumLifeMs, &code));
    CHECK(!rig.supervisor.ChannelOpen());
}

TEST_CASE("supervisor does not poll the channel of a compositor that is being cleaned up or ended",
          "[supervisor]")
{
    SECTION("a compositor that does not say Ready is still a process, with no channel")
    {
        Rig rig;
        rig.supervisor.Start(0);
        rig.At(ReadyTimeoutMs);
        CHECK(!rig.supervisor.CompositorRunning());
        CHECK(!rig.supervisor.ChannelOpen());
    }
    SECTION("while the clients of a dead compositor are cleaned up")
    {
        Rig rig;
        rig.Boot();
        rig.host.End(rig.host.Last(Kind::Compositor)->process, 1);
        rig.At(10);
        CHECK(rig.supervisor.ChildCount() == 1);
        CHECK(!rig.supervisor.ChannelOpen());
    }
    SECTION("during an end, until the compositor is reaped")
    {
        Rig rig;
        rig.Boot();
        REQUIRE(rig.supervisor.EndSession(EndKind::LogOut, 100) == EndResult::Started);
        CHECK(rig.supervisor.ChannelOpen());
        rig.host.End(rig.host.Last(Kind::Shell)->process, 0);
        rig.host.End(rig.host.Last(Kind::Compositor)->process, 0);
        rig.At(200);
        CHECK(!rig.supervisor.ChannelOpen());
    }
}

TEST_CASE("supervisor treats a compositor that is not ready in 10 s as ended and waits for its end",
          "[supervisor]")
{
    Rig rig;
    rig.supervisor.Start(0);
    rig.At(0);
    CHECK(rig.supervisor.NextDeadline() == ReadyTimeoutMs);
    rig.At(ReadyTimeoutMs - 1);
    CHECK(!rig.host.Find(100)->term);
    rig.At(ReadyTimeoutMs);
    CHECK(rig.host.Find(100)->term);
    // The process still lives: a new compositor starts only once it is reaped.
    rig.At(ReadyTimeoutMs + 1000);
    CHECK(rig.host.Spawned(Kind::Compositor) == 1);
    rig.At(ReadyTimeoutMs + TermAfterMs);
    CHECK(rig.host.Find(100)->killed);
    rig.At(ReadyTimeoutMs + TermAfterMs + 1);
    CHECK(rig.host.Spawned(Kind::Compositor) == 2);
    CHECK(rig.host.Find(100)->reaped);
    CHECK(rig.host.signals_after_end == 0);
}

TEST_CASE("supervisor lets the clients of a dead compositor end, then terminates and kills them, but not the apps",
          "[supervisor]")
{
    Rig rig;
    rig.Boot();
    const uint64_t app = rig.supervisor.Launch(MakePlan("alpha"), true, 10).process;
    const uint64_t shell = rig.host.Last(Kind::Shell)->process;
    rig.host.End(rig.host.Last(Kind::Compositor)->process, 139);
    rig.At(1000);
    CHECK(!rig.supervisor.CompositorRunning());
    CHECK(!rig.host.Find(app)->term);
    CHECK(!rig.host.Find(shell)->term);
    rig.At(2999);
    CHECK(!rig.host.Find(app)->term);
    rig.At(3000);
    CHECK(!rig.host.Find(app)->term);
    CHECK(rig.host.Find(shell)->term);
    CHECK(!rig.host.Find(app)->killed);
    CHECK(rig.host.Spawned(Kind::Compositor) == 1);
    rig.At(4999);
    CHECK(!rig.host.Find(app)->killed);
    rig.At(5000);
    CHECK(!rig.host.Find(app)->killed);
    CHECK(rig.host.Find(shell)->killed);
    // Reaped by that Step; the compositor and the shell are started again only now.
    rig.At(5001);
    CHECK(rig.host.Spawned(Kind::Compositor) == 2);
    CHECK(rig.host.Spawned(Kind::Shell) == 1);
    rig.host.Ready();
    rig.At(5100);
    CHECK(rig.host.Spawned(Kind::Shell) == 2);
    CHECK(rig.host.signals_after_end == 0);
    // The shell that was killed with the compositor is not a failure of the shell: nothing waits
    // but the next ping.
    CHECK(rig.supervisor.NextDeadline() == 5100 + PingIntervalMs);
}

TEST_CASE("supervisor runs a text shell after three compositor ends in 60 s and exits 1 after it",
          "[supervisor]")
{
    Rig rig;
    rig.host.term_ends = true;
    rig.supervisor.Start(0);
    for (int round = 0; round < 3; ++round)
    {
        REQUIRE(rig.host.Spawned(Kind::Compositor) == static_cast<size_t>(round + 1));
        REQUIRE(!rig.supervisor.InTextShell());
        rig.host.End(rig.host.Last(Kind::Compositor)->process, 1);
        rig.At(round * 100 + 10);
    }
    CHECK(rig.supervisor.InTextShell());
    CHECK(rig.host.Spawned(Kind::Compositor) == 3);
    REQUIRE(rig.host.Spawned(Kind::TextShell) == 1);
    CHECK(!rig.host.Last(Kind::TextShell)->request.gate);
    int code = -1;
    CHECK(!rig.supervisor.Finished(5000, &code));
    rig.host.End(rig.host.Last(Kind::TextShell)->process, 0);
    rig.At(1000);
    // Not before the minimum life, so that init's limit is not reached.
    CHECK(!rig.supervisor.Finished(MinimumLifeMs - 1, &code));
    CHECK(rig.supervisor.NextDeadline() == MinimumLifeMs);
    CHECK(rig.supervisor.Finished(MinimumLifeMs, &code));
    CHECK(code == 1);
}

TEST_CASE("supervisor counts compositor ends in 60 s only", "[supervisor]")
{
    Rig rig;
    rig.host.term_ends = true;
    rig.supervisor.Start(0);
    int64_t now = 0;
    for (int round = 0; round < 6; ++round)
    {
        rig.host.End(rig.host.Last(Kind::Compositor)->process, 1);
        now += 31000;
        rig.At(now);
        CHECK(!rig.supervisor.InTextShell());
    }
    CHECK(rig.host.Spawned(Kind::Compositor) == 7);
}

TEST_CASE("supervisor tries a compositor that cannot start again after a pause that doubles",
          "[supervisor]")
{
    Rig rig;
    rig.host.failing_kinds[static_cast<size_t>(Kind::Compositor)] = true;
    rig.supervisor.Start(0);
    rig.At(0);
    // The first failure, and no second try in the same call or before its time.
    CHECK(rig.host.events.size() == 1);
    CHECK(!rig.supervisor.InTextShell());
    CHECK(rig.supervisor.NextDeadline() == SpawnRetryMs);
    rig.At(SpawnRetryMs - 1);
    CHECK(rig.host.events.size() == 1);
    // 1 s, 2 s, 4 s, then 8 s; the fifth failure gives the text shell.
    const int64_t at[] = {1000, 3000, 7000, 15000};
    for (size_t index = 0; index < 4; ++index)
    {
        CHECK(!rig.supervisor.InTextShell());
        rig.At(at[index] - 1);
        CHECK(rig.host.events.size() == index + 1);
        rig.At(at[index]);
        // The fifth failure is followed by the text shell's start in the same step.
        CHECK(rig.host.events.size() == (index == 3 ? 6 : index + 2));
    }
    CHECK(rig.supervisor.InTextShell());
    CHECK(rig.host.Spawned(Kind::TextShell) == 1);
}

TEST_CASE("supervisor starts the compositor again when a shortage passes, and counts no end for it",
          "[supervisor]")
{
    Config config = BasicConfig();
    config.shell.clear();
    Rig rig(std::move(config));
    rig.host.term_ends = true;
    rig.host.failing_kinds[static_cast<size_t>(Kind::Compositor)] = true;
    rig.supervisor.Start(0);
    rig.At(SpawnRetryMs);
    rig.host.failing_kinds[static_cast<size_t>(Kind::Compositor)] = false;
    rig.At(SpawnRetryMs + 2 * SpawnRetryMs);
    REQUIRE(rig.host.Spawned(Kind::Compositor) == 1);
    rig.host.Ready();
    rig.At(4000);
    CHECK(rig.supervisor.CompositorRunning());
    // Two real ends are still not a third: the failures were no ends.
    rig.host.End(rig.host.Last(Kind::Compositor)->process, 1);
    rig.At(4100);
    rig.host.End(rig.host.Last(Kind::Compositor)->process, 1);
    rig.At(4200);
    CHECK(!rig.supervisor.InTextShell());
    CHECK(rig.host.Spawned(Kind::Compositor) == 3);
}

TEST_CASE("supervisor's pause after a failed start begins again once a compositor started",
          "[supervisor]")
{
    Config config = BasicConfig();
    config.shell.clear();
    Rig rig(std::move(config));
    rig.host.term_ends = true;
    rig.Boot();
    rig.host.failing_kinds[static_cast<size_t>(Kind::Compositor)] = true;
    rig.host.End(rig.host.Last(Kind::Compositor)->process, 1);
    rig.At(100);
    CHECK(!rig.supervisor.InTextShell());
    CHECK(rig.supervisor.NextDeadline() == 100 + SpawnRetryMs);
}

TEST_CASE("supervisor ends a compositor that does not answer pings, or closes the channel",
          "[supervisor]")
{
    SECTION("a ping every few seconds, only while it runs, and 10 s without an answer")
    {
        Rig rig;
        rig.supervisor.Start(0);
        rig.At(0);
        rig.At(PingIntervalMs + 100);
        CHECK(rig.host.Count(ControlOp::Ping) == 0);
        CHECK(rig.supervisor.NextDeadline() == ReadyTimeoutMs);
        rig.host.Ready();
        rig.At(5000);
        CHECK(rig.supervisor.CompositorRunning());
        CHECK(rig.host.Count(ControlOp::Ping) == 0);
        CHECK(rig.supervisor.NextDeadline() == 5000 + PingIntervalMs);
        rig.At(5000 + PingIntervalMs - 1);
        CHECK(rig.host.Count(ControlOp::Ping) == 0);
        rig.At(5000 + PingIntervalMs);
        CHECK(rig.host.Count(ControlOp::Ping) == 1);
        CHECK(rig.supervisor.NextDeadline() == 5000 + PingIntervalMs + PingTimeoutMs);
        // No second ping while one is out.
        rig.Walk(5000 + PingIntervalMs + 100, 5000 + 2 * PingIntervalMs);
        CHECK(rig.host.Count(ControlOp::Ping) == 1);
        rig.Walk(5000 + 2 * PingIntervalMs + 100, 5000 + PingIntervalMs + PingTimeoutMs - 1);
        CHECK(rig.supervisor.CompositorRunning());
        rig.At(5000 + PingIntervalMs + PingTimeoutMs);
        CHECK(!rig.supervisor.CompositorRunning());
        CHECK(rig.host.Find(100)->term);
    }
    SECTION("an answer with the serial asks for the next ping a few seconds later")
    {
        Rig rig;
        rig.Boot();
        rig.At(PingIntervalMs);
        REQUIRE(rig.host.Count(ControlOp::Ping) == 1);
        const uint32_t serial = rig.host.LastPingSerial();
        rig.host.Pong(serial + 1);
        rig.At(PingIntervalMs + 5000);
        // A serial that is not the ping's answers nothing.
        CHECK(rig.host.Count(ControlOp::Ping) == 1);
        rig.host.Pong(serial);
        rig.At(PingIntervalMs + 6000);
        CHECK(rig.supervisor.CompositorRunning());
        CHECK(rig.supervisor.NextDeadline() == PingIntervalMs + 6000 + PingIntervalMs);
        rig.At(PingIntervalMs + 6000 + PingIntervalMs);
        REQUIRE(rig.host.Count(ControlOp::Ping) == 2);
        CHECK(rig.host.LastPingSerial() != serial);
    }
    SECTION("a channel that takes every write is no sign that the compositor runs")
    {
        Rig rig;
        rig.Boot();
        // Grants, revokes and an end of a program all succeed at once on the kernel's 64 KiB.
        for (int index = 0; index < 20; ++index)
        {
            rig.supervisor.Launch(MakePlan("alpha"), false, 100 + index);
            rig.host.End(rig.host.Last(Kind::App)->process, 0);
            rig.At(100 + index);
        }
        CHECK(!rig.supervisor.WantsWrite());
        for (int64_t now = 200; now < 200 + PingIntervalMs + PingTimeoutMs; now += 100)
        {
            rig.At(now);
        }
        CHECK(!rig.supervisor.CompositorRunning());
    }
    SECTION("a desktop that was late itself does not charge it to the compositor")
    {
        Rig rig;
        rig.Boot();
        rig.At(PingIntervalMs);
        REQUIRE(rig.host.Count(ControlOp::Ping) == 1);
        // Nothing ran for 30 s, as under a debugger or on a machine that was stopped.
        rig.At(PingIntervalMs + 30000);
        CHECK(rig.supervisor.CompositorRunning());
        // The ten seconds start again from that step, and are still ten.
        for (int64_t now = PingIntervalMs + 30100; now < PingIntervalMs + 30000 + PingTimeoutMs;
             now += 100)
        {
            rig.At(now);
        }
        CHECK(rig.supervisor.CompositorRunning());
        rig.At(PingIntervalMs + 30000 + PingTimeoutMs);
        CHECK(!rig.supervisor.CompositorRunning());
    }
    SECTION("more than 16 KiB queued")
    {
        Rig rig;
        rig.Boot();
        rig.host.write_limit = 0;
        bool ended = false;
        for (int index = 0; index < 400 && !ended; ++index)
        {
            const uint64_t app = rig.supervisor.Launch(MakePlan("app"), false, 10).process;
            if (app == 0)
            {
                ended = !rig.supervisor.CompositorRunning();
                break;
            }
            rig.host.End(app, 2);
            rig.At(11);
            ended = !rig.supervisor.CompositorRunning();
        }
        CHECK(ended);
        CHECK(rig.host.Find(100)->term);
    }
    SECTION("a write that fails")
    {
        Rig rig;
        rig.Boot();
        rig.host.write_error = true;
        rig.supervisor.Launch(MakePlan("alpha"), false, 10);
        CHECK(!rig.supervisor.CompositorRunning());
    }
    SECTION("a channel that closes")
    {
        Rig rig;
        rig.Boot();
        rig.host.channel_closed = true;
        rig.At(10);
        CHECK(!rig.supervisor.CompositorRunning());
        CHECK(rig.host.Find(100)->term);
    }
    SECTION("a message that is not valid")
    {
        Rig rig;
        rig.Boot();
        rig.host.inbox.assign(12, 0xFF);
        rig.At(10);
        CHECK(!rig.supervisor.CompositorRunning());
    }
}

TEST_CASE("supervisor kills a text shell that does not end after SIGTERM, which may be stopped",
          "[supervisor]")
{
    Rig rig;
    rig.host.term_ends = false;
    rig.supervisor.Start(0);
    rig.host.failing_kinds[static_cast<size_t>(Kind::Compositor)] = false;
    for (int round = 0; round < 3; ++round)
    {
        rig.host.End(rig.host.Last(Kind::Compositor)->process, 1);
        rig.At(round * 100 + 10);
    }
    REQUIRE(rig.supervisor.InTextShell());
    const uint64_t shell = rig.host.Last(Kind::TextShell)->process;
    CHECK(rig.supervisor.NextDeadline() == -1);
    rig.supervisor.RequestExit(1000);
    CHECK(rig.host.Find(shell)->term);
    CHECK(!rig.host.Find(shell)->killed);
    CHECK(rig.supervisor.NextDeadline() == 1000 + EndKillMs);
    rig.At(1000 + EndKillMs - 1);
    CHECK(!rig.host.Find(shell)->killed);
    rig.At(1000 + EndKillMs);
    CHECK(rig.host.Find(shell)->killed);
    CHECK(rig.supervisor.NextDeadline() == -1);
    // Only once.
    rig.At(1000 + EndKillMs + 1);
    CHECK(rig.host.signals_after_end == 0);
    rig.At(1000 + EndKillMs + 100);
    int code = -1;
    CHECK(rig.supervisor.Finished(MinimumLifeMs + 10000, &code));
    CHECK(code == 1);
}

TEST_CASE("supervisor reaps every child once and never signals one that has ended", "[supervisor]")
{
    Rig rig;
    rig.host.term_ends = false;
    rig.Boot();
    std::vector<uint64_t> apps;
    for (int index = 0; index < 6; ++index)
    {
        apps.push_back(
            rig.supervisor.Launch(MakePlan("a" + std::to_string(index)), true, 5).process);
    }
    rig.host.End(apps[0], 0);
    rig.host.End(apps[3], 1);
    rig.host.End(rig.host.Last(Kind::Compositor)->process, 1);
    rig.At(10);
    rig.At(2010);
    rig.At(4010);
    rig.At(4011);
    for (const FakeHost::Proc& proc : rig.host.procs)
    {
        // Each one that is not the new compositor or a living app has been reaped, once (the fake
        // checks twice).
        if (proc.process != rig.host.Last(Kind::Compositor)->process &&
            (proc.request.kind != Kind::App || !proc.alive))
        {
            CHECK(proc.reaped);
        }
    }
    CHECK(rig.host.signals_after_end == 0);
    // The compositor and the four apps still running.
    CHECK(rig.supervisor.ChildCount() == 5);
}

TEST_CASE("supervisor opens the gates of processes whose grant cannot be written", "[supervisor]")
{
    Rig rig;
    rig.Boot();
    rig.host.write_limit = 0;
    const uint64_t app = rig.supervisor.Launch(MakePlan("alpha"), true, 10).process;
    CHECK(!rig.host.Find(app)->gate_open);
    SECTION("the compositor ends: the app waits for the next one's grant")
    {
        rig.host.End(rig.host.Last(Kind::Compositor)->process, 1);
        rig.At(20);
        CHECK_FALSE(rig.host.Find(app)->gate_open);
        rig.host.End(rig.host.Last(Kind::Shell)->process, 0);
        rig.At(25);
        rig.host.write_limit = SIZE_MAX;
        rig.host.Ready();
        rig.At(30);
        CHECK(rig.host.Find(app)->gate_open);
        CHECK(rig.host.gates_without_grant == 0);
    }
    SECTION("the app ends")
    {
        rig.host.End(app, 1);
        rig.At(20);
        CHECK(rig.host.Find(app)->gate_open);
    }
}

TEST_CASE(
    "supervisor ends the session: clients first, no restarts, then the process or the machine",
    "[supervisor]")
{
    Rig rig;
    rig.Boot();
    const uint64_t app = rig.supervisor.Launch(MakePlan("alpha"), true, 10).process;
    const uint64_t shell = rig.host.Last(Kind::Shell)->process;
    const uint64_t compositor = rig.host.Last(Kind::Compositor)->process;

    SECTION("log out")
    {
        CHECK(rig.supervisor.EndSession(EndKind::LogOut, 1000) == EndResult::Started);
        CHECK(rig.host.Count(ControlOp::EndClients) == 1);
        CHECK(rig.supervisor.EndSession(EndKind::LogOut, 1000) == EndResult::Busy);
        // The shell dying now is not restarted.
        rig.host.End(shell, 0);
        rig.At(1100);
        CHECK(rig.host.Spawned(Kind::Shell) == 1);
        CHECK(rig.host.Count(ControlOp::Quit) == 0);
        rig.host.End(app, 0);
        rig.At(1200);
        // Only the compositor is left: it is told to quit, not killed.
        CHECK(rig.host.Count(ControlOp::Quit) == 1);
        CHECK(!rig.host.Find(compositor)->term);
        int code = -1;
        CHECK(!rig.supervisor.Finished(1300, &code));
        rig.host.End(compositor, 0);
        rig.At(1300);
        CHECK(rig.supervisor.Finished(MinimumLifeMs, &code));
        CHECK(code == 0);
        CHECK(rig.host.power_calls == 0);
    }
    SECTION("what does not leave is terminated after 5 s and killed 2 s later")
    {
        REQUIRE(rig.supervisor.EndSession(EndKind::ShutDown, 1000) == EndResult::Started);
        rig.At(5999);
        CHECK(!rig.host.Find(app)->term);
        rig.At(6000);
        CHECK(rig.host.Find(app)->term);
        CHECK(rig.host.Find(shell)->term);
        CHECK(rig.host.Find(compositor)->term);
        CHECK(!rig.host.Find(app)->killed);
        rig.At(7999);
        CHECK(!rig.host.Find(app)->killed);
        rig.At(8000);
        CHECK(rig.host.Find(app)->killed);
        rig.At(8001);
        CHECK(rig.host.power_calls == 1);
        CHECK(rig.host.events.back() == "poweroff");
        int code = -1;
        CHECK(rig.supervisor.Finished(MinimumLifeMs + 8001, &code));
        CHECK(code == 0);
        CHECK(rig.host.signals_after_end == 0);
    }
    SECTION("restart")
    {
        REQUIRE(rig.supervisor.EndSession(EndKind::Restart, 1000) == EndResult::Started);
        rig.host.End(app, 0);
        rig.host.End(shell, 0);
        rig.At(1100);
        rig.host.End(compositor, 0);
        rig.At(1200);
        CHECK(rig.host.events.back() == "restart");
    }
    SECTION("a power-off the kernel refuses starts the desktop again")
    {
        rig.host.power_ok = false;
        REQUIRE(rig.supervisor.EndSession(EndKind::ShutDown, 1000) == EndResult::Started);
        rig.host.End(app, 0);
        rig.host.End(shell, 0);
        rig.host.End(compositor, 0);
        rig.At(1100);
        CHECK(rig.host.power_calls == 1);
        CHECK(rig.host.Spawned(Kind::Compositor) == 2);
        int code = -1;
        CHECK(!rig.supervisor.Finished(100000, &code));
    }
    SECTION("not as a session leader")
    {
        rig.host.leader = false;
        CHECK(rig.supervisor.EndSession(EndKind::ShutDown, 1000) == EndResult::NotLeader);
        CHECK(rig.supervisor.EndSession(EndKind::Restart, 1000) == EndResult::NotLeader);
        CHECK(rig.host.Count(ControlOp::EndClients) == 0);
        CHECK(rig.supervisor.CompositorRunning());
        CHECK(rig.supervisor.EndSession(EndKind::LogOut, 1000) == EndResult::Started);
    }
}

TEST_CASE("supervisor ends the session when the compositor says the user asked to", "[supervisor]")
{
    Rig rig;
    rig.Boot();
    rig.host.CompositorSays(ControlOp::ExitAsked, nullptr, 0);
    rig.At(10);
    CHECK(rig.host.Count(ControlOp::EndClients) == 1);
    CHECK(!rig.supervisor.CompositorRunning());
}

TEST_CASE("supervisor retries a taken name for 10 s and leaves no sooner than 3 s", "[supervisor]")
{
    SECTION("a name that is free after 4 s costs nothing")
    {
        Rig rig;
        rig.host.name = NameStatus::Taken;
        rig.Boot();
        for (int64_t now = 0; now < 4000; now += 100)
        {
            rig.At(now);
        }
        CHECK(rig.supervisor.CompositorRunning());
        CHECK(rig.host.Count(ControlOp::EndClients) == 0);
        const int tried = rig.host.name_calls;
        CHECK(tried >= 15);
        // Not on every call: about every 200 ms.
        CHECK(tried <= 25);
        rig.host.name = NameStatus::Bound;
        rig.At(4100);
        rig.At(4300);
        const int bound = rig.host.name_calls;
        rig.At(9000);
        rig.At(20000);
        CHECK(rig.host.name_calls == bound);
        CHECK(rig.supervisor.CompositorRunning());
    }
    SECTION("a name that stays taken ends the session with 1 after 10 s")
    {
        Rig rig;
        rig.host.name = NameStatus::Taken;
        rig.host.term_ends = true;
        rig.Boot();
        for (int64_t now = 0; now < NameRetryMs; now += 100)
        {
            rig.At(now);
            CHECK(rig.supervisor.CompositorRunning());
        }
        rig.At(NameRetryMs);
        CHECK(!rig.supervisor.CompositorRunning());
        CHECK(rig.host.Count(ControlOp::EndClients) == 1);
        rig.host.End(rig.host.Last(Kind::Shell)->process, 0);
        rig.host.End(rig.host.Last(Kind::Compositor)->process, 0);
        rig.At(NameRetryMs + 100);
        int code = -1;
        CHECK(rig.supervisor.Finished(NameRetryMs + 100, &code));
        CHECK(code == 1);
    }
    SECTION("a failure to bind is retried as a taken name is")
    {
        Rig rig;
        rig.host.name = NameStatus::Failed;
        rig.Boot();
        rig.At(3000);
        CHECK(rig.supervisor.CompositorRunning());
    }
}

TEST_CASE("supervisor does not finish before 3 s whatever ends it", "[supervisor]")
{
    Rig rig;
    rig.host.term_ends = true;
    rig.host.failing_kinds[static_cast<size_t>(Kind::TextShell)] = true;
    rig.supervisor.Start(100);
    for (int round = 0; round < 3; ++round)
    {
        rig.host.End(rig.host.Last(Kind::Compositor)->process, 1);
        rig.At(100 + round);
    }
    int code = -1;
    CHECK(!rig.supervisor.Finished(100, &code));
    CHECK(!rig.supervisor.Finished(3099, &code));
    CHECK(rig.supervisor.Finished(3100, &code));
    CHECK(code == 1);
}

TEST_CASE("supervisor starts a reader like the shell and restarts it", "[supervisor]")
{
    Config config = BasicConfig();
    config.reader = {"/system/uitest", "--serve"};
    Rig rig(std::move(config));
    rig.Boot();
    REQUIRE(rig.host.Spawned(Kind::Reader) == 1);
    bool found = false;
    for (const ControlMessage& message : rig.host.Sent())
    {
        found =
            found || (message.op == ControlOp::Grant && message.body.grant.roles == RoleAssistive);
    }
    CHECK(found);
    rig.host.End(rig.host.Last(Kind::Reader)->process, 1);
    rig.At(100);
    CHECK(rig.host.Spawned(Kind::Reader) == 2);
    CHECK(rig.host.Count(ControlOp::AppEnded) == 0);
}

TEST_CASE("supervisor starts no shell when none is configured", "[supervisor]")
{
    Config config = BasicConfig();
    config.shell.clear();
    Rig rig(std::move(config));
    rig.Boot();
    CHECK(rig.host.Spawned(Kind::Shell) == 0);
    CHECK(rig.supervisor.CompositorRunning());
    CHECK(rig.supervisor.NextDeadline() == PingIntervalMs);
}

// `feather-session`'s requests, from the decoded request to the supervisor.

namespace
{

class OneFolder final : public FileSource
{
public:
    bool List(std::vector<std::string>* names, size_t) override
    {
        for (const auto& file : files)
        {
            names->push_back(file.first);
        }
        return true;
    }
    bool Read(const std::string& name, std::string* bytes, size_t) override
    {
        *bytes = files[name];
        return true;
    }
    std::map<std::string, std::string> files;
};

struct SessionRig : Rig
{
    explicit SessionRig(Config config = BasicConfig()) : Rig(std::move(config))
    {
        OneFolder folder;
        folder.files["alpha.app"] = "name=Alpha\ncommand=/system/alpha --flag\n";
        folder.files["beta.app"] = "name=Beta\ncommand=/system/beta\nflags=single\n";
        folder.files["pages.app"] = "name=Pages\ncommand=/system/pages\nflags=deliver\n";
        folder.files["screen.app"] = "name=Screen\ncommand=/system/screen\nflags=full-screen\n";
        folder.files["gamma.app"] = "name=Gamma\ncommand=/system/gamma\n";
        folder.files["shot.app"] = "name=Shot\ncommand=/system/shot\nrole=capture\n";
        registry.Load(folder);
        Boot();
    }

    Session::Launch Request(const char* id, uint32_t flags = 0, uint32_t documents = 0) const
    {
        Session::Launch request = {};
        request.flags = flags;
        request.documents = documents;
        std::strncpy(request.app_id, id, SessionAppIdLength - 1);
        return request;
    }

    uint32_t GrantRoles(const char* id) const
    {
        uint32_t roles = 0xFFFF;
        for (const ControlMessage& message : host.Sent())
        {
            if (message.op == ControlOp::Grant && std::string(message.body.grant.app_id) == id)
            {
                roles = message.body.grant.roles;
            }
        }
        return roles;
    }

    // What the compositor was told about the newest grant of an app.
    uint32_t GrantFlags(const char* id) const
    {
        uint32_t flags = 99;
        for (const ControlMessage& message : host.Sent())
        {
            if (message.op == ControlOp::Grant && std::string(message.body.grant.app_id) == id)
            {
                flags = message.body.grant.flags;
            }
        }
        return flags;
    }

    Registry registry;
    DesktopBackend backend{registry, supervisor};
};

} // namespace

TEST_CASE("session.launch: only the shell's launches are the user's", "[supervisor][session]")
{
    SessionRig rig;
    const uint64_t shell = rig.host.Last(Kind::Shell)->process;
    CHECK(rig.backend.RolesOf(shell) == RoleShell);
    CHECK(rig.backend.RolesOf(rig.host.Last(Kind::Compositor)->process) == 0);
    CHECK(rig.backend.RolesOf(4242) == 0);

    SessionReply by_shell = rig.backend.Launch(rig.Request("alpha"), rig.backend.RolesOf(shell), 10);
    REQUIRE(by_shell.status == static_cast<uint32_t>(LaunchStatus::Started));
    CHECK(by_shell.process != 0);
    CHECK(rig.GrantFlags("alpha") == GrantByUser);

    // Any other asker, with roles or without, is a program asking.
    for (const uint32_t roles : {uint32_t{0}, RoleAssistive, RoleSettings})
    {
        SessionRig other;
        const SessionReply reply = other.backend.Launch(other.Request("alpha"), roles, 10);
        REQUIRE(reply.status == 0);
        CHECK(other.GrantFlags("alpha") == 0);
    }
    CHECK(rig.host.gates_without_grant == 0);
}

TEST_CASE("session.launch: the grant names the process that asked", "[supervisor][session]")
{
    SessionRig rig;
    LaunchExtras extras;
    extras.asker = 0x100000007ULL;
    REQUIRE(rig.backend.Launch(rig.Request("alpha"), 0, 10, extras).status == 0);
    const ControlMessage* grant = nullptr;
    const auto sent = rig.host.Sent();
    for (const ControlMessage& message : sent)
    {
        if (message.op == ControlOp::Grant &&
            std::string(message.body.grant.app_id) == "alpha")
        {
            grant = &message;
        }
    }
    REQUIRE(grant != nullptr);
    CHECK(ProcessOf(grant->body.grant.asker_low, grant->body.grant.asker_high) == extras.asker);
    CHECK(grant->body.grant.flags == 0);
}

TEST_CASE("session.launch: capture is granted as the user's only for the shell's launch",
          "[supervisor][session]")
{
    for (const uint32_t asker : {RoleShell, uint32_t{0}, RoleAssistive, RoleSettings, RoleCapture})
    {
        SessionRig rig;
        REQUIRE(rig.backend.Launch(rig.Request("shot"), asker, 10).status == 0);
        CHECK(rig.GrantRoles("shot") == RoleCapture);
        CHECK(rig.GrantFlags("shot") == (asker == RoleShell ? GrantByUser : 0));
    }
}

TEST_CASE("session.launch: unknown, documents and a failed start",
          "[supervisor][session]")
{
    SessionRig rig;
    CHECK(rig.backend.Launch(rig.Request("nothing"), 0, 1).status ==
          static_cast<uint32_t>(LaunchStatus::UnknownApp));
    CHECK(rig.backend.Launch(rig.Request("screen"), 0, 1).status == 0);
    CHECK(rig.host.Spawned(Kind::App) == 1);
    CHECK(rig.backend.Launch(rig.Request("alpha", 0, 1), 0, 1).status ==
          static_cast<uint32_t>(LaunchStatus::Refused));
    CHECK(rig.host.Spawned(Kind::App) == 1);
    rig.host.failing_kinds[static_cast<size_t>(Kind::App)] = true;
    CHECK(rig.backend.Launch(rig.Request("alpha"), 0, 1).status ==
          static_cast<uint32_t>(LaunchStatus::CannotStart));
}

TEST_CASE("session.launch: an app that runs is not started again unless a new instance is asked",
          "[supervisor][session]")
{
    SessionRig rig;
    const SessionReply first = rig.backend.Launch(rig.Request("alpha"), 0, 1);
    REQUIRE(first.status == 0);
    const SessionReply again = rig.backend.Launch(rig.Request("alpha"), 0, 2);
    CHECK(again.status == static_cast<uint32_t>(LaunchStatus::AlreadyRunning));
    CHECK(again.process == first.process);
    const SessionReply second = rig.backend.Launch(rig.Request("alpha", LaunchNewInstance), 0, 3);
    CHECK(second.status == 0);
    CHECK(second.process != first.process);

    // A single app never gets a second one.
    const SessionReply single = rig.backend.Launch(rig.Request("beta"), 0, 4);
    REQUIRE(single.status == 0);
    const SessionReply refused = rig.backend.Launch(rig.Request("beta", LaunchNewInstance), 0, 5);
    CHECK(refused.status == static_cast<uint32_t>(LaunchStatus::AlreadyRunning));
    CHECK(refused.process == single.process);
    CHECK(rig.host.Spawned(Kind::App) == 3);

    // Once it has ended it starts again.
    rig.host.End(single.process, 0);
    rig.At(10);
    CHECK(rig.backend.Launch(rig.Request("beta"), 0, 11).status == 0);
}

TEST_CASE("session.launch: 8 a second, then too many programs", "[supervisor][session]")
{
    SessionRig rig;
    for (int index = 0; index < 8; ++index)
    {
        const SessionReply reply =
            rig.backend.Launch(rig.Request("alpha", LaunchNewInstance), 0, 1000 + index * 100);
        CHECK(reply.status == 0);
    }
    // The ninth within a second of the first.
    CHECK(rig.backend.Launch(rig.Request("alpha", LaunchNewInstance), 0, 1999).status ==
          static_cast<uint32_t>(LaunchStatus::TooManyPrograms));
    CHECK(rig.host.Spawned(Kind::App) == 8);
    // Answers that start nothing are not counted.
    CHECK(rig.backend.Launch(rig.Request("nothing"), 0, 1999).status ==
          static_cast<uint32_t>(LaunchStatus::UnknownApp));
    CHECK(rig.backend.Launch(rig.Request("alpha", LaunchNewInstance), 0, 2000).status == 0);
    CHECK(rig.host.Spawned(Kind::App) == 9);
    // The count of programs is the supervisor's: MaxChildren less the compositor and the shell.
    const int room = static_cast<int>(MaxChildren) - 2;
    for (int index = 0; index < room - 9; ++index)
    {
        CHECK(rig.backend.Launch(rig.Request("alpha", LaunchNewInstance), 0, 5000 + index * 1000)
                  .status == 0);
    }
    const int64_t later = 5000 + room * 1000;
    CHECK(rig.host.Spawned(Kind::App) == static_cast<size_t>(room));
    CHECK(rig.backend.Launch(rig.Request("alpha", LaunchNewInstance), 0, later).status ==
          static_cast<uint32_t>(LaunchStatus::TooManyPrograms));
    CHECK(rig.host.Spawned(Kind::App) == static_cast<size_t>(room));
}

TEST_CASE("session.launch: the Shell's 8 a second are its own, whatever others ask",
          "[supervisor][session]")
{
    SessionRig rig;
    for (int index = 0; index < 8; ++index)
    {
        REQUIRE(rig.backend.Launch(rig.Request("alpha", LaunchNewInstance), 0, 2000 + index).status ==
                0);
    }
    CHECK(rig.backend.Launch(rig.Request("alpha", LaunchNewInstance), 0, 2100).status ==
          static_cast<uint32_t>(LaunchStatus::TooManyPrograms));
    // The programs end, so that the count of children is not what answers.
    for (const FakeHost::Proc& proc : std::vector<FakeHost::Proc>(rig.host.procs))
    {
        if (proc.request.kind == Kind::App)
        {
            rig.host.End(proc.process, 0);
        }
    }
    rig.At(2200);
    for (int index = 0; index < 8; ++index)
    {
        CHECK(rig.backend.Launch(rig.Request("alpha", LaunchNewInstance), RoleShell, 2300 + index)
                  .status == 0);
    }
    // Its own ninth is refused as any other's, and a second later both are served again.
    CHECK(rig.backend.Launch(rig.Request("alpha", LaunchNewInstance), RoleShell, 2400).status ==
          static_cast<uint32_t>(LaunchStatus::TooManyPrograms));
    for (const FakeHost::Proc& proc : std::vector<FakeHost::Proc>(rig.host.procs))
    {
        if (proc.request.kind == Kind::App && proc.alive)
        {
            rig.host.End(proc.process, 0);
        }
    }
    rig.At(3200);
    CHECK(rig.backend.Launch(rig.Request("alpha", LaunchNewInstance), RoleShell, 3300).status == 0);
    CHECK(rig.backend.Launch(rig.Request("alpha", LaunchNewInstance), 0, 3300).status == 0);
}

TEST_CASE("session.launch: a place is spent only by a launch that is tried", "[supervisor][session]")
{
    SECTION("nothing while the compositor does not run")
    {
        Rig rig;
        Registry registry;
        OneFolder folder;
        folder.files["alpha.app"] = "name=Alpha\ncommand=/system/alpha\n";
        registry.Load(folder);
        DesktopBackend backend(registry, rig.supervisor);
        rig.supervisor.Start(0);
        Session::Launch request = {};
        std::strcpy(request.app_id, "alpha");
        for (int index = 0; index < 30; ++index)
        {
            CHECK(backend.Launch(request, 0, 10 + index).status ==
                  static_cast<uint32_t>(LaunchStatus::CannotStart));
        }
        rig.host.Ready();
        rig.At(100);
        REQUIRE(rig.supervisor.AcceptsLaunch());
        CHECK(backend.Launch(request, 0, 110).status == 0);
        // The eight of the second are still all there.
        request.flags = LaunchNewInstance;
        for (int index = 0; index < 7; ++index)
        {
            CHECK(backend.Launch(request, 0, 120 + index).status == 0);
        }
        CHECK(backend.Launch(request, 0, 130).status ==
              static_cast<uint32_t>(LaunchStatus::TooManyPrograms));
    }
    SECTION("nothing for an answer decided before the spawn")
    {
        SessionRig rig;
        for (int index = 0; index < 20; ++index)
        {
            rig.backend.Launch(rig.Request("nothing"), 0, 10);
            rig.backend.Launch(rig.Request("alpha", 0, 1), 0, 10);
        }
        for (int index = 0; index < 8; ++index)
        {
            CHECK(rig.backend.Launch(rig.Request("alpha", LaunchNewInstance), 0, 20 + index)
                      .status == 0);
        }
    }
    SECTION("a spawn that fails costs its place")
    {
        SessionRig rig;
        rig.host.failing_kinds[static_cast<size_t>(Kind::App)] = true;
        for (int index = 0; index < 8; ++index)
        {
            CHECK(rig.backend.Launch(rig.Request("alpha"), 0, 10 + index).status ==
                  static_cast<uint32_t>(LaunchStatus::CannotStart));
        }
        CHECK(rig.backend.Launch(rig.Request("alpha"), 0, 30).status ==
              static_cast<uint32_t>(LaunchStatus::TooManyPrograms));
    }
}

TEST_CASE("session.end: the supervisor's answers as statuses", "[supervisor][session]")
{
    SECTION("a log out begins the end of the session, with no restart")
    {
        SessionRig rig;
        const SessionReply reply = rig.backend.EndSession(EndLogOut, 100);
        CHECK(reply.status == 0);
        CHECK(rig.host.Count(ControlOp::EndClients) == 1);
        // Asked again while it ends.
        CHECK(rig.backend.EndSession(EndLogOut, 101).status ==
              static_cast<uint32_t>(LaunchStatus::CannotStart));
        CHECK(rig.host.Count(ControlOp::EndClients) == 1);
        // And no launch while it ends.
        CHECK(rig.backend.Launch(rig.Request("alpha"), 0, 102).status ==
              static_cast<uint32_t>(LaunchStatus::CannotStart));
    }
    SECTION("a restart or shut down needs a session leader")
    {
        SessionRig rig;
        rig.host.leader = false;
        CHECK(rig.backend.EndSession(EndShutDown, 100).status ==
              static_cast<uint32_t>(LaunchStatus::Refused));
        CHECK(rig.backend.EndSession(EndRestart, 100).status ==
              static_cast<uint32_t>(LaunchStatus::Refused));
        CHECK(rig.host.Count(ControlOp::EndClients) == 0);
        CHECK(rig.backend.EndSession(EndLogOut, 100).status == 0);
        CHECK(rig.host.Count(ControlOp::EndClients) == 1);
    }
}

TEST_CASE("session.server: a request from the shell's process, and from a program, end to end",
          "[supervisor][session]")
{
    SessionRig rig;
    SessionServer server(rig.backend);
    const uint64_t shell = rig.host.Last(Kind::Shell)->process;
    const uint64_t app = 9999;
    const auto ask = [&](uint64_t peer, const Bytes& request)
    {
        const int slot = server.Open(peer, 50, 0);
        REQUIRE(slot >= 0);
        server.Received(slot, request.data(), request.size(), 50);
        size_t count = 0;
        const uint8_t* bytes = server.Pending(slot, &count);
        REQUIRE(count == 20);
        SessionDecoder decoder(SessionDirection::Replies);
        decoder.Feed(bytes, count);
        SessionMessage message;
        REQUIRE(decoder.Next(&message) == Wire::DecodeStatus::Ready);
        server.Close(slot);
        return message.body.result.status;
    };
    Bytes launch(MaxFrameSize);
    const Session::Launch request = rig.Request("alpha", LaunchNewInstance);
    launch.resize(EncodeSession(request, launch.data(), launch.size()));
    CHECK(ask(shell, launch) == 0);
    CHECK(rig.GrantFlags("alpha") == GrantByUser);
    CHECK(ask(app, launch) == 0);
    CHECK(rig.host.Spawned(Kind::App) == 2);
    Bytes end(MaxFrameSize);
    const Session::EndSession end_request = {EndLogOut};
    end.resize(EncodeSession(end_request, end.data(), end.size()));
    CHECK(ask(app, end) == static_cast<uint32_t>(LaunchStatus::Refused));
    CHECK(rig.host.Count(ControlOp::EndClients) == 0);
    CHECK(rig.supervisor.CompositorRunning());
    CHECK(ask(shell, end) == 0);
    CHECK(rig.host.Count(ControlOp::EndClients) == 1);
}

// The gate, over real descriptors.

namespace
{

class GateEnvironment
{
public:
    GateEnvironment()
    {
        unsetenv(GateVariable);
    }
    ~GateEnvironment()
    {
        unsetenv(GateVariable);
    }
    void Set(const std::string& value)
    {
        setenv(GateVariable, value.c_str(), 1);
    }
};

bool write_all(int descriptor, const std::string& text)
{
    return write(descriptor, text.data(), text.size()) == static_cast<ssize_t>(text.size());
}

int64_t MonotonicMilliseconds()
{
    timespec now{};
    clock_gettime(CLOCK_MONOTONIC, &now);
    return static_cast<int64_t>(now.tv_sec) * 1000 + now.tv_nsec / 1000000;
}

bool IsOpen(int descriptor)
{
    return fcntl(descriptor, F_GETFD) >= 0;
}

bool CloseOnExec(int descriptor)
{
    const int flags = fcntl(descriptor, F_GETFD);
    return flags >= 0 && (flags & FD_CLOEXEC) != 0;
}

constexpr int KnownGate = 200;

int PlaceAt(int descriptor, int source)
{
    REQUIRE(dup2(source, descriptor) == descriptor);
    close(source);
    return descriptor;
}

// Runs `body` in a child so that it may use descriptors 3 and up, which the test process owns.
template <typename Body> bool InChild(Body body)
{
    const pid_t child = fork();
    REQUIRE(child >= 0);
    if (child == 0)
    {
        _exit(body() ? 0 : 1);
    }
    int status = 0;
    REQUIRE(waitpid(child, &status, 0) == child);
    return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

// Descriptors 3 and up for a child to hold as documents, then the gate with `payload` in it.
bool HoldDocumentsAndGate(int documents, const std::string& payload, bool close_writer,
                          int* gate_out, int* writer_out)
{
    for (int index = 0; index < documents; ++index)
    {
        const int null = open("/dev/null", O_RDONLY);
        if (null < 0 || dup2(null, 3 + index) != 3 + index)
        {
            return false;
        }
        if (null != 3 + index)
        {
            close(null);
        }
    }
    int ends[2];
    if (pipe(ends) != 0)
    {
        return false;
    }
    if (!payload.empty() && write(ends[1], payload.data(), payload.size()) < 0)
    {
        return false;
    }
    const int gate = 3 + documents;
    if (dup2(ends[0], gate) != gate)
    {
        return false;
    }
    if (ends[0] != gate)
    {
        close(ends[0]);
    }
    if (close_writer)
    {
        close(ends[1]);
    }
    *gate_out = gate;
    *writer_out = ends[1];
    return true;
}

} // namespace

TEST_CASE("gate passes when the write end closes, closes its pipe and takes its variable out",
          "[supervisor][gate]")
{
    GateEnvironment environment;
    int ends[2];
    REQUIRE(pipe(ends) == 0);
    const int gate = PlaceAt(KnownGate, ends[0]);
    environment.Set(GateValue(gate, getppid()));
    close(ends[1]);
    const int64_t start = MonotonicMilliseconds();
    CHECK(PassGate(2000) == GateResult::Passed);
    CHECK(MonotonicMilliseconds() - start < 1500);
    CHECK(getenv(GateVariable) == nullptr);
    CHECK(!IsOpen(gate));
}

TEST_CASE("gate waits for a write end that closes later", "[supervisor][gate]")
{
    GateEnvironment environment;
    int ends[2];
    REQUIRE(pipe(ends) == 0);
    const int gate = PlaceAt(KnownGate, ends[0]);
    environment.Set(GateValue(gate, getppid()));
    const pid_t child = fork();
    REQUIRE(child >= 0);
    if (child == 0)
    {
        close(gate);
        usleep(150 * 1000);
        _exit(0);
    }
    close(ends[1]);
    CHECK(PassGate(3000) == GateResult::Passed);
    CHECK(getenv(GateVariable) == nullptr);
    waitpid(child, nullptr, 0);
}

TEST_CASE("gate gives up on a write end that never closes, in the time it was given",
          "[supervisor][gate]")
{
    GateEnvironment environment;
    int ends[2];
    REQUIRE(pipe(ends) == 0);
    const int gate = PlaceAt(KnownGate, ends[0]);
    environment.Set(GateValue(gate, getppid()));
    const int64_t start = MonotonicMilliseconds();
    CHECK(PassGate(300) == GateResult::TimedOut);
    const int64_t took = MonotonicMilliseconds() - start;
    CHECK(took >= 250);
    CHECK(took < 2000);
    CHECK(getenv(GateVariable) == nullptr);
    CHECK(!IsOpen(ends[0]));
    close(ends[1]);
}

TEST_CASE("gate leaves a descriptor that is not a pipe alone, and the variable goes anyway",
          "[supervisor][gate]")
{
    GateEnvironment environment;
    SECTION("a file")
    {
        const int file = open("/dev/null", O_RDONLY);
        REQUIRE(file >= 3);
        environment.Set(GateValue(file, getppid()));
        CHECK(PassGate(300) == GateResult::Invalid);
        CHECK(IsOpen(file));
        close(file);
    }
    SECTION("the write end of a pipe, which reads nothing")
    {
        int ends[2];
        REQUIRE(pipe(ends) == 0);
        environment.Set(GateValue(ends[1], getppid()));
        CHECK(PassGate(300) == GateResult::Invalid);
        CHECK(IsOpen(ends[1]));
        close(ends[0]);
        close(ends[1]);
    }
    SECTION("a socket")
    {
        int pair[2];
        REQUIRE(socketpair(AF_UNIX, SOCK_STREAM, 0, pair) == 0);
        environment.Set(GateValue(pair[0], getppid()));
        const int64_t start = MonotonicMilliseconds();
        CHECK(PassGate(2000) == GateResult::Invalid);
        CHECK(MonotonicMilliseconds() - start < 1000);
        CHECK(IsOpen(pair[0]));
        close(pair[0]);
        close(pair[1]);
    }
    SECTION("a closed descriptor, a bad number, a long one, a low one")
    {
        const std::string parent = std::to_string(getppid());
        const std::vector<std::string> values = {
            "900:" + parent, "x", "", "12345678901234", "-1", "2:" + parent, "3x:" + parent,
            "0", "3", "3:", ":" + parent, "3:0", "3:" + parent + ":1", "4:-1"};
        for (const std::string& value : values)
        {
            environment.Set(value);
            CHECK(PassGate(100) == GateResult::Invalid);
            CHECK(getenv(GateVariable) == nullptr);
        }
    }
    CHECK(getenv(GateVariable) == nullptr);
}

TEST_CASE("gate does nothing without its variable", "[supervisor][gate]")
{
    GateEnvironment environment;
    CHECK(PassGate(100) == GateResult::None);
}

TEST_CASE("directory source lists and reads a folder, one byte past the limit", "[supervisor]")
{
    char name[] = "/tmp/fdsXXXXXX";
    REQUIRE(mkdtemp(name) != nullptr);
    const std::string directory = name;
    const auto write = [&](const std::string& file, const std::string& text)
    {
        const int descriptor = open((directory + "/" + file).c_str(), O_WRONLY | O_CREAT, 0600);
        REQUIRE(descriptor >= 0);
        REQUIRE(write_all(descriptor, text));
        close(descriptor);
    };
    write("one.app", "name=One\n");
    write("two.app", std::string(100, 'x'));
    write(".hidden.app", "x");
    mkdir((directory + "/dir.app").c_str(), 0700);

    DirectorySource source(directory);
    std::vector<std::string> names;
    REQUIRE(source.List(&names, 100));
    std::sort(names.begin(), names.end());
    CHECK(names == std::vector<std::string>{"dir.app", "one.app", "two.app"});
    REQUIRE(source.List(&names, 2));
    CHECK(names.size() == 2);

    std::string bytes;
    CHECK(source.Read("one.app", &bytes, 4096));
    CHECK(bytes == "name=One\n");
    CHECK(source.Read("two.app", &bytes, 50));
    CHECK(bytes.size() == 51);
    CHECK(!source.Read("dir.app", &bytes, 4096));
    CHECK(!source.Read("missing.app", &bytes, 4096));
    CHECK(!source.Read("../one.app", &bytes, 4096));
    CHECK(!source.Read("", &bytes, 4096));
    CHECK(!DirectorySource(directory + "/nowhere").List(&names, 10));

    for (const char* file : {"one.app", "two.app", ".hidden.app"})
    {
        unlink((directory + "/" + file).c_str());
    }
    rmdir((directory + "/dir.app").c_str());
    rmdir(directory.c_str());
}

TEST_CASE("gate ignores a variable that names another parent without reading or closing anything",
          "[supervisor][gate]")
{
    GateEnvironment environment;
    int ends[2];
    REQUIRE(pipe(ends) == 0);
    // A byte waits in the pipe, and its write end stays open: reading it to the end would wait for
    // the whole time, and closing it would take the descriptor from whoever owns it.
    REQUIRE(write(ends[1], "x", 1) == 1);
    environment.Set(GateValue(ends[0], getppid() + 1));
    const int64_t start = MonotonicMilliseconds();
    CHECK(PassGate(2000) == GateResult::Stale);
    CHECK(MonotonicMilliseconds() - start < 500);
    CHECK(getenv(GateVariable) == nullptr);
    CHECK(IsOpen(ends[0]));
    char byte = 0;
    CHECK(read(ends[0], &byte, 1) == 1);
    close(ends[0]);
    close(ends[1]);
}

TEST_CASE("gate value is the descriptor and the process that made it", "[supervisor][gate]")
{
    CHECK(GateValue(3, 1234) == "3:1234");
}

TEST_CASE("environment of a program with a gate: the variables that fit, the gate first",
          "[supervisor][gate]")
{
    const auto make = [](size_t count, size_t length)
    {
        std::vector<std::string> variables;
        for (size_t index = 0; index < count; ++index)
        {
            variables.push_back(std::string(length, 'a'));
            variables.back()[0] = static_cast<char>('A' + index % 26);
            variables.back()[1] = '=';
        }
        return variables;
    };
    SECTION("128 variables fit, 129 do not")
    {
        CHECK(EnvironmentFits(make(128, 4)));
        CHECK(!EnvironmentFits(make(129, 4)));
        std::vector<std::string> variables = make(129, 4);
        size_t dropped = 0;
        CHECK(FitEnvironment(&variables, &dropped));
        CHECK(dropped == 1);
        CHECK(variables.size() == 128);
        CHECK(variables.front() == make(129, 4).front());
    }
    SECTION("16 KiB is the bound: each variable needs its length and 2 bytes more")
    {
        // 112 variables of 144 bytes use 112 * 145 = 16240 of the 16384.
        std::vector<std::string> variables = make(112, 144);
        variables.push_back("A=");
        CHECK(EnvironmentFits(variables));
        variables.back() = "A=" + std::string(140, 'x'); // 16240 + 142 + 2 is exactly 16384
        CHECK(EnvironmentFits(variables));
        variables.back() += "x"; // one more
        CHECK(!EnvironmentFits(variables));
        size_t dropped = 0;
        CHECK(FitEnvironment(&variables, &dropped));
        CHECK(dropped == 1);
        CHECK(variables.size() == 112);
    }
    SECTION("the first one stays, and when it alone does not fit nothing does")
    {
        std::vector<std::string> variables = {std::string(17000, 'x'), "A=b"};
        size_t dropped = 0;
        CHECK(!FitEnvironment(&variables, &dropped));
        CHECK(variables.size() == 1);
        CHECK(dropped == 1);
    }
    SECTION("the real limits, as the C library's block builder has them")
    {
        // A copy of the rule, so that a change of `MaximumEnvironmentSize` shows here.
        CHECK(MaxEnvironmentBytes == 16384);
        CHECK(MaxEnvironmentVariables == 128);
    }
}

TEST_CASE("supervisor opens the screen on Ready, before the shell's grant", "[supervisor]")
{
    Rig rig;
    rig.Boot();
    ControlDecoder decoder(ControlDirection::ToCompositor);
    decoder.Feed(rig.host.written.data(), rig.host.written.size());
    ControlMessage first;
    REQUIRE(decoder.Next(&first) == Wire::DecodeStatus::Ready);
    CHECK(first.op == ControlOp::SetSession);
    CHECK(first.body.session.phase == static_cast<uint32_t>(SessionPhase::Active));
}

TEST_CASE("supervisor tells a restarted compositor the screen again, without a fade",
          "[supervisor]")
{
    Rig rig;
    rig.Boot();
    rig.host.End(rig.host.Last(Kind::Compositor)->process, 1);
    rig.At(100);
    rig.At(100);
    rig.At(2200);
    rig.At(4200);
    rig.At(4201);
    REQUIRE(rig.host.Spawned(Kind::Compositor) == 2);
    rig.host.written.clear();
    rig.host.Ready();
    rig.At(4300);
    ControlDecoder decoder(ControlDirection::ToCompositor);
    decoder.Feed(rig.host.written.data(), rig.host.written.size());
    ControlMessage first;
    REQUIRE(decoder.Next(&first) == Wire::DecodeStatus::Ready);
    CHECK(first.op == ControlOp::SetSession);
    CHECK(first.body.session.phase == static_cast<uint32_t>(SessionPhase::Active));
    CHECK((first.body.session.flags & SetSessionNoFade) != 0);
}

namespace
{

uint32_t GrantRoles(const Rig& rig, uint64_t process)
{
    for (const ControlMessage& message : rig.host.Sent())
    {
        if (message.op == ControlOp::Grant &&
            ProcessOf(message.body.grant.process_low, message.body.grant.process_high) == process)
        {
            return message.body.grant.roles;
        }
    }
    return 0;
}

void Attempt(Rig& rig, uint32_t serial, const std::string& password, int64_t now,
             uint32_t uid = 1000)
{
    GreeterAttempt attempt = {};
    attempt.serial = serial;
    attempt.uid = uid;
    attempt.length = static_cast<uint32_t>(password.size());
    std::memcpy(attempt.password, password.data(), password.size());
    rig.host.GreeterSends(attempt);
    rig.At(now);
}

void Settle(Rig& rig, int64_t now)
{
    for (int round = 0; round < 50; ++round)
    {
        rig.At(now);
    }
}

std::vector<GreeterVerdict> Verdicts(const Rig& rig)
{
    std::vector<GreeterVerdict> out;
    for (const GreeterMessage& message : rig.host.ToGreeter())
    {
        if (message.op == GreeterOp::Verdict)
        {
            out.push_back(message.body.verdict);
        }
    }
    return out;
}

Config LoginConfig()
{
    Config config = BasicConfig();
    config.greeter = {"/system/greeter"};
    config.startup = {0, false, false};
    return config;
}

std::vector<std::string> ConsoleOf(const Rig& rig)
{
    return rig.host.console;
}

uint32_t ScreenOf(const Rig& rig)
{
    ControlDecoder decoder(ControlDirection::ToCompositor);
    uint32_t phase = 0;
    size_t offset = 0;
    while (offset < rig.host.written.size())
    {
        offset += decoder.Feed(rig.host.written.data() + offset, rig.host.written.size() - offset);
        ControlMessage message;
        while (decoder.Next(&message) == Wire::DecodeStatus::Ready)
        {
            phase = message.op == ControlOp::SetSession ? message.body.session.phase : phase;
        }
    }
    return phase;
}

} // namespace

TEST_CASE(
    "supervisor: tty1 is made deaf before the compositor starts, the hold is taken for a login",
    "[supervisor]")
{
    Rig rig(LoginConfig());
    rig.Boot();
    const std::vector<std::string> expected = {"deafen", "hold on", "spawn compositor"};
    const auto console = ConsoleOf(rig);
    CHECK(std::vector<std::string>(console.begin(), console.begin() + 3) == expected);
}

TEST_CASE("supervisor: a start-up login with --user drops the hold and starts the session",
          "[supervisor]")
{
    Rig rig;
    rig.Boot();
    const auto console = ConsoleOf(rig);
    CHECK(console.front() == "deafen");
    CHECK(std::count(console.begin(), console.end(), "hold off") == 1);
    CHECK(std::count(console.begin(), console.end(), "hold on") == 0);
    CHECK(rig.host.Spawned(Kind::Greeter) == 0);
    CHECK(rig.host.Spawned(Kind::Shell) == 1);
    CHECK(ScreenOf(rig) == static_cast<uint32_t>(SessionPhase::Active));
}

TEST_CASE("supervisor: a closed screen shows the greeter, grants it Lock and starts no shell",
          "[supervisor]")
{
    Rig rig(LoginConfig());
    rig.Boot();
    CHECK(ScreenOf(rig) == static_cast<uint32_t>(SessionPhase::Greeting));
    REQUIRE(rig.host.Spawned(Kind::Greeter) == 1);
    CHECK(rig.host.Spawned(Kind::Shell) == 0);
    const auto* greeter = rig.host.Last(Kind::Greeter);
    CHECK(rig.host.Granted(greeter->process));
    CHECK(GrantRoles(rig, greeter->process) == RoleLock);
    CHECK(greeter->request.detached);
    const auto shown = rig.host.ToGreeter();
    REQUIRE(shown.size() == 2);
    CHECK(shown[0].op == GreeterOp::Person);
    CHECK(shown[1].op == GreeterOp::Show);
    CHECK(shown[1].body.show.mode == GreeterModeLogin);
}

TEST_CASE("supervisor: a greeter that dies is started again 1 s later, as often as it dies, "
          "and nothing else opens the screen",
          "[supervisor]")
{
    Rig rig(LoginConfig());
    rig.Boot();
    int64_t now = 0;
    for (size_t death = 1; death <= 8; ++death)
    {
        rig.host.End(rig.host.Last(Kind::Greeter)->process, 1);
        now += 50;
        rig.At(now);
        CHECK(rig.host.Spawned(Kind::Greeter) == death);
        rig.At(now + 900);
        CHECK(rig.host.Spawned(Kind::Greeter) == death);
        rig.At(now + 1000);
        CHECK(rig.host.Spawned(Kind::Greeter) == death + 1);
        now += 1000;
    }
    CHECK(rig.host.Spawned(Kind::TextShell) == 0);
    CHECK(rig.host.Spawned(Kind::Shell) == 0);
    CHECK(ScreenOf(rig) == static_cast<uint32_t>(SessionPhase::Greeting));
    const auto console = ConsoleOf(rig);
    CHECK(std::count(console.begin(), console.end(), "hold off") == 0);
}

TEST_CASE("supervisor: the right password opens the screen, drops the hold, ends the greeter, "
          "starts the shell",
          "[supervisor]")
{
    Rig rig(LoginConfig());
    rig.Boot();
    const uint64_t greeter = rig.host.Last(Kind::Greeter)->process;
    Attempt(rig, 5, "hunter2", 10);
    Settle(rig, 10);
    const auto verdicts = Verdicts(rig);
    REQUIRE(verdicts.size() == 1);
    CHECK(verdicts[0].serial == 5);
    CHECK(verdicts[0].result == VerdictRight);
    CHECK(ScreenOf(rig) == static_cast<uint32_t>(SessionPhase::Active));
    const auto console = ConsoleOf(rig);
    CHECK(std::count(console.begin(), console.end(), "hold off") == 1);
    CHECK(rig.host.Find(greeter)->killed);
    CHECK(rig.host.Spawned(Kind::Shell) == 1);
    CHECK(rig.host.Count(ControlOp::Revoke) == 1);
}

TEST_CASE("supervisor: a wrong password is a Wrong verdict and the screen stays closed",
          "[supervisor]")
{
    Rig rig(LoginConfig());
    rig.Boot();
    Attempt(rig, 1, "nope", 10);
    Settle(rig, 10);
    const auto verdicts = Verdicts(rig);
    REQUIRE(verdicts.size() == 1);
    CHECK(verdicts[0].result == VerdictWrong);
    CHECK(ScreenOf(rig) == static_cast<uint32_t>(SessionPhase::Greeting));
    CHECK(rig.host.Spawned(Kind::Shell) == 0);
}

TEST_CASE("supervisor: the back-off outlives the greeter, and so does the wait", "[supervisor]")
{
    Rig rig(LoginConfig());
    rig.Boot();
    int64_t now = 10;
    for (uint32_t serial = 1; serial <= 3; ++serial)
    {
        Attempt(rig, serial, "nope", now);
        Settle(rig, now);
    }
    now = 1020;
    Attempt(rig, 4, "nope", now);
    Settle(rig, now);
    rig.host.End(rig.host.Last(Kind::Greeter)->process, 1);
    rig.At(now += 50);
    rig.At(now += 1100);
    REQUIRE(rig.host.Spawned(Kind::Greeter) == 2);
    rig.host.greeter_written.clear();
    Attempt(rig, 5, "hunter2", now);
    Settle(rig, now);
    const auto verdicts = Verdicts(rig);
    REQUIRE_FALSE(verdicts.empty());
    CHECK(verdicts.back().result == VerdictWait);
    CHECK(verdicts.back().wait_ms > 0);
    CHECK(ScreenOf(rig) == static_cast<uint32_t>(SessionPhase::Greeting));
}

TEST_CASE("supervisor: a second Attempt during a check is refused, not queued", "[supervisor]")
{
    Rig rig(LoginConfig());
    rig.host.check_iterations = 1000000;
    rig.Boot();
    const uint64_t greeter = rig.host.Last(Kind::Greeter)->process;
    Attempt(rig, 1, "hunter2", 10);
    Attempt(rig, 2, "hunter2", 11);
    CHECK(rig.host.Find(greeter)->killed);
    rig.At(12);
    CHECK(Verdicts(rig).empty());
    CHECK(ScreenOf(rig) == static_cast<uint32_t>(SessionPhase::Greeting));
}

TEST_CASE("supervisor: a greeter that sends what its channel may not carry is killed",
          "[supervisor]")
{
    SECTION("a frame meant for the greeter")
    {
        Rig rig(LoginConfig());
        rig.Boot();
        const uint64_t greeter = rig.host.Last(Kind::Greeter)->process;
        GreeterVerdict verdict = {};
        rig.host.GreeterSends(verdict);
        rig.At(10);
        CHECK(rig.host.Find(greeter)->killed);
        rig.At(11);
        rig.At(1100);
        CHECK(rig.host.Spawned(Kind::Greeter) == 2);
    }
    SECTION("an attempt for a uid it was not shown")
    {
        Rig rig(LoginConfig());
        rig.Boot();
        const uint64_t greeter = rig.host.Last(Kind::Greeter)->process;
        Attempt(rig, 1, "x", 10, 0);
        CHECK(rig.host.Find(greeter)->killed);
        CHECK(Verdicts(rig).empty());
    }
}

TEST_CASE("supervisor: a greeter that cannot be started is tried again, the screen stays closed",
          "[supervisor]")
{
    Rig rig(LoginConfig());
    rig.host.failing_kinds[static_cast<size_t>(Kind::Greeter)] = true;
    rig.Boot();
    const auto tries = [&rig]
    { return std::count(rig.host.events.begin(), rig.host.events.end(), "spawn greeter"); };
    CHECK(tries() == 1);
    rig.At(1000);
    rig.At(1001);
    CHECK(tries() == 2);
    CHECK(rig.host.Spawned(Kind::TextShell) == 0);
    CHECK(ScreenOf(rig) == static_cast<uint32_t>(SessionPhase::Greeting));
}

TEST_CASE("supervisor: a person without a password goes straight in, with no greeter",
          "[supervisor]")
{
    Config config = LoginConfig();
    config.startup = {1000, true, false};
    Rig rig(config);
    rig.Boot();
    CHECK(rig.host.Spawned(Kind::Greeter) == 0);
    CHECK(rig.host.Spawned(Kind::Shell) == 1);
    CHECK(ScreenOf(rig) == static_cast<uint32_t>(SessionPhase::Active));
}

TEST_CASE("supervisor: Super+L locks, holds the consoles and shows the greeter; the compositor "
          "that dies while locked is replaced by one that is told Locked",
          "[supervisor]")
{
    Config config = BasicConfig();
    config.greeter = {"/system/greeter"};
    config.can_unlock = true;
    Rig rig(config);
    rig.Boot();
    rig.host.CompositorSays(ControlOp::LockAsked, nullptr, 0);
    rig.At(10);
    CHECK(ScreenOf(rig) == static_cast<uint32_t>(SessionPhase::Locked));
    const auto console = ConsoleOf(rig);
    CHECK(std::count(console.begin(), console.end(), "hold on") == 1);
    REQUIRE(rig.host.Spawned(Kind::Greeter) == 1);
    CHECK(rig.host.ToGreeter().back().body.show.mode == GreeterModeLock);
    rig.host.End(rig.host.Last(Kind::Compositor)->process, 1);
    rig.host.End(rig.host.Last(Kind::Greeter)->process, 1);
    rig.At(100);
    rig.At(100);
    rig.At(2200);
    rig.At(4200);
    rig.At(4201);
    REQUIRE(rig.host.Spawned(Kind::Compositor) == 2);
    rig.host.written.clear();
    rig.host.Ready();
    rig.At(4300);
    CHECK(ScreenOf(rig) == static_cast<uint32_t>(SessionPhase::Locked));
    CHECK(rig.host.Spawned(Kind::Greeter) == 2);
    CHECK(rig.host.Spawned(Kind::TextShell) == 0);
}

TEST_CASE("supervisor: a LockAsked that was sent just before the compositor died still locks",
          "[supervisor]")
{
    Config config = BasicConfig();
    config.greeter = {"/system/greeter"};
    config.can_unlock = true;
    Rig rig(config);
    rig.Boot();
    rig.host.CompositorSays(ControlOp::LockAsked, nullptr, 0);
    rig.host.End(rig.host.Last(Kind::Compositor)->process, 1);
    rig.At(10);
    rig.At(10);
    rig.At(2200);
    rig.At(4200);
    rig.At(4201);
    rig.host.written.clear();
    rig.host.Ready();
    rig.At(4300);
    CHECK(ScreenOf(rig) == static_cast<uint32_t>(SessionPhase::Locked));
}

TEST_CASE("supervisor: a --user run with a passwordless account is not locked", "[supervisor]")
{
    Rig rig;
    rig.Boot();
    rig.host.CompositorSays(ControlOp::LockAsked, nullptr, 0);
    rig.At(10);
    CHECK(ScreenOf(rig) == static_cast<uint32_t>(SessionPhase::Active));
    CHECK(rig.host.Spawned(Kind::Greeter) == 0);
    const auto console = ConsoleOf(rig);
    CHECK(std::count(console.begin(), console.end(), "hold on") == 0);
}

TEST_CASE("supervisor: the text shell fallback gets the saved mode and an empty input first",
          "[supervisor]")
{
    Rig rig;
    rig.Boot();
    for (int64_t now = 100, round = 0; round < 3; ++round, now += 3000)
    {
        rig.host.End(rig.host.Last(Kind::Compositor)->process, 1);
        rig.At(now);
        rig.At(now);
        rig.At(now + 2100);
        rig.At(now + 4100);
        rig.At(now + 4101);
        if (rig.host.Spawned(Kind::TextShell) != 0)
        {
            break;
        }
        rig.host.Ready();
        rig.At(now + 4200);
    }
    REQUIRE(rig.host.Spawned(Kind::TextShell) == 1);
    const auto console = ConsoleOf(rig);
    const auto at = std::find(console.begin(), console.end(), "prepare login");
    REQUIRE(at != console.end());
    CHECK(std::find(at, console.end(), "spawn textshell") != console.end());
}

namespace
{

Config PersonConfig()
{
    Config config = LoginConfig();
    config.startup = {1000, true, false};
    config.reader = {"/system/reader"};
    return config;
}

uint32_t GrantedSession(const Rig& rig, uint64_t process)
{
    for (const ControlMessage& message : rig.host.Sent())
    {
        if (message.op == ControlOp::Grant &&
            ProcessOf(message.body.grant.process_low, message.body.grant.process_high) == process)
        {
            return (message.body.grant.flags & GrantSessionMask) >> GrantSessionShift;
        }
    }
    return 0;
}

size_t SentCount(const Rig& rig, ControlOp op)
{
    const std::vector<ControlMessage> sent = rig.host.Sent();
    return static_cast<size_t>(std::count_if(
        sent.begin(), sent.end(), [op](const ControlMessage& m) { return m.op == op; }));
}

ptrdiff_t EventAt(const Rig& rig, const std::string& name)
{
    const auto& events = rig.host.events;
    const auto found = std::find(events.begin(), events.end(), name);
    return found == events.end() ? -1 : found - events.begin();
}

} // namespace

TEST_CASE("supervisor: every program of a session runs as its user, detached and numbered (I17)",
          "[supervisor]")
{
    Rig rig(PersonConfig());
    rig.Boot();
    CHECK_FALSE(rig.host.Last(Kind::Compositor)->request.as_user);
    CHECK(rig.supervisor.Launch(MakePlan("alpha"), true, 5).status == 0);
    for (const Kind kind : {Kind::Shell, Kind::Reader, Kind::App})
    {
        const auto* proc = rig.host.Last(kind);
        REQUIRE(proc != nullptr);
        CHECK(proc->request.as_user);
        CHECK(proc->request.detached);
        CHECK(proc->request.identity.account.uid == 1000);
        CHECK(GrantedSession(rig, proc->process) == 1);
    }
    CHECK(rig.supervisor.AdmitsUser(0));
    CHECK(rig.supervisor.AdmitsUser(1000));
    CHECK_FALSE(rig.supervisor.AdmitsUser(1001));
    CHECK_FALSE(rig.supervisor.AdmitsUser(FeatherOS::User::KeepId));
}

TEST_CASE("supervisor: without an identity to trust nothing of a session starts", "[supervisor]")
{
    Config config = PersonConfig();
    config.start = {MakePlan("alpha")};
    Rig rig(config);
    SECTION("the account files cannot be read")
    {
        rig.host.identity_readable = false;
    }
    SECTION("another uid comes back")
    {
        rig.host.identity_uid = 1001;
    }
    SECTION("the primary group is 0")
    {
        rig.host.identity_gid = 0;
    }
    rig.Boot();
    rig.Walk(100, 1000);
    CHECK(rig.host.Spawned(Kind::Shell) == 0);
    CHECK(rig.host.Spawned(Kind::Reader) == 0);
    CHECK(rig.host.Spawned(Kind::App) == 0);
    CHECK(rig.supervisor.Launch(MakePlan("beta"), true, 1001).status != 0);
    CHECK(rig.host.Spawned(Kind::App) == 0);
    CHECK(rig.host.Spawned(Kind::Greeter) == 1);
    CHECK(ScreenOf(rig) == static_cast<uint32_t>(SessionPhase::Greeting));
    CHECK_FALSE(rig.supervisor.AdmitsUser(1000));
}

TEST_CASE("supervisor: log out ends what hangs, then shows the greeter; the next session is new",
          "[supervisor]")
{
    Config config = PersonConfig();
    config.start = {MakePlan("alpha")};
    Rig rig(config);
    rig.Boot();
    const uint64_t app = rig.host.Last(Kind::App)->process;
    const uint64_t shell = rig.host.Last(Kind::Shell)->process;
    CHECK(rig.supervisor.EndSession(EndKind::LogOut, 100) == EndResult::Started);
    CHECK(rig.supervisor.EndSession(EndKind::LogOut, 101) == EndResult::Busy);
    rig.At(102);
    CHECK(SentCount(rig, ControlOp::EndClients) == 1);
    CHECK(rig.supervisor.Launch(MakePlan("beta"), true, 101).status != 0);
    rig.Walk(200, 5000);
    CHECK_FALSE(rig.host.Find(app)->term);
    rig.Walk(5100, 5200);
    CHECK(rig.host.Find(app)->term);
    CHECK_FALSE(rig.host.Find(app)->killed);
    CHECK_FALSE(rig.host.Find(shell)->term);
    CHECK(rig.host.Spawned(Kind::Greeter) == 0);
    rig.Walk(5300, 7300);
    CHECK(rig.host.Find(app)->killed);
    CHECK(rig.host.Find(shell)->term);
    CHECK_FALSE(rig.host.Find(shell)->killed);
    rig.Walk(7400, 9500);
    CHECK(rig.host.Find(shell)->killed);
    CHECK(rig.host.Spawned(Kind::Greeter) == 1);
    CHECK(ScreenOf(rig) == static_cast<uint32_t>(SessionPhase::Greeting));
    CHECK(rig.host.Spawned(Kind::Compositor) == 1);
    CHECK_FALSE(rig.supervisor.AdmitsUser(1000));
    rig.Walk(9600, 12000);
    CHECK(rig.host.Spawned(Kind::Shell) == 1);
    CHECK(EventAt(rig, "sync") < 0);

    Attempt(rig, 1, "hunter2", 12100);
    Settle(rig, 12200);
    REQUIRE(rig.host.Spawned(Kind::Shell) == 2);
    CHECK(GrantedSession(rig, rig.host.Last(Kind::Shell)->process) == 2);
    CHECK(rig.host.Spawned(Kind::App) == 1);
}

TEST_CASE("supervisor: restart syncs and restarts only after the session is gone (I19)",
          "[supervisor]")
{
    Rig rig(PersonConfig());
    rig.Boot();
    const uint64_t shell = rig.host.Last(Kind::Shell)->process;
    const uint64_t reader = rig.host.Last(Kind::Reader)->process;
    CHECK(rig.supervisor.EndSession(EndKind::Restart, 100) == EndResult::Started);
    rig.At(200);
    CHECK(EventAt(rig, "restart") < 0);
    rig.host.End(reader, 0);
    rig.At(300);
    CHECK(EventAt(rig, "restart") < 0);
    rig.host.End(shell, 0);
    rig.At(400);
    REQUIRE(EventAt(rig, "restart") >= 0);
    CHECK(EventAt(rig, "sync") >= 0);
    CHECK(EventAt(rig, "sync") < EventAt(rig, "restart"));
    CHECK(rig.host.power_calls == 1);
}

TEST_CASE("supervisor: a refused power off goes back to the greeter", "[supervisor]")
{
    Rig rig(PersonConfig());
    rig.host.power_ok = false;
    rig.Boot();
    const uint64_t shell = rig.host.Last(Kind::Shell)->process;
    const uint64_t reader = rig.host.Last(Kind::Reader)->process;
    CHECK(rig.supervisor.EndSession(EndKind::ShutDown, 100) == EndResult::Started);
    rig.host.End(reader, 0);
    rig.host.End(shell, 0);
    rig.Walk(200, 1000);
    CHECK(rig.host.power_calls == 1);
    CHECK(ScreenOf(rig) == static_cast<uint32_t>(SessionPhase::Greeting));
    REQUIRE(rig.host.Spawned(Kind::Greeter) >= 1);
    CHECK(rig.host.ToGreeter().back().body.show.mode == GreeterModeLogin);

    rig.host.power_ok = true;
    GreeterPower power = {};
    power.kind = EndShutDown;
    rig.host.GreeterSends(power);
    rig.Walk(1100, 2000);
    CHECK(rig.host.power_calls == 2);
}

TEST_CASE("session.launch: a note and documents go to the child's gate and descriptors",
          "[supervisor][session][descriptor]")
{
    SessionRig rig;
    LaunchExtras extras;
    extras.note = "ls -l";
    extras.documents = {"/home/a.txt", "/home/b.txt"};
    extras.descriptors = {-1, -1};
    const SessionReply reply =
        rig.backend.Launch(rig.Request("alpha", LaunchHasNote, 2), RoleShell, 1, extras);
    REQUIRE(reply.status == 0);
    const SpawnRequest& spawned = rig.host.Last(Kind::App)->request;
    GateLaunch parsed;
    REQUIRE(ParseGatePayload(spawned.gate_payload.data(), spawned.gate_payload.size(), &parsed));
    CHECK(parsed.note == "ls -l");
    CHECK(parsed.documents == extras.documents);
    CHECK(spawned.documents.size() == 2);

    // A count that differs from what the request says is refused before anything starts.
    const size_t before = rig.host.Spawned(Kind::App);
    CHECK(rig.backend.Launch(rig.Request("gamma", 0, 2), 0, 2).status ==
          static_cast<uint32_t>(LaunchStatus::Refused));
    CHECK(rig.host.Spawned(Kind::App) == before);
}

TEST_CASE("session.launch S8-3: a confined app gets its documents with their last component only",
          "[supervisor][session][descriptor]")
{
    SessionRig rig;
    AppEntry entry;
    entry.id = "boxed";
    entry.command = "/system/boxed";
    entry.confined = true;
    LaunchPlan boxed;
    uint32_t status = 0;
    REQUIRE(PlanLaunch(entry, 2, 0, &boxed, &status));
    LaunchExtras extras;
    extras.documents = {"/home/deep/a.txt", "/home/b.txt"};
    extras.descriptors = {-1, -1};
    const Started started = rig.supervisor.Launch(boxed, true, 5, &extras);
    REQUIRE(started.status == static_cast<uint32_t>(LaunchStatus::Started));
    const FakeHost::Proc* proc = rig.host.Find(started.process);
    REQUIRE(proc != nullptr);
    CHECK(proc->request.documents.size() == 2);
    GateLaunch parsed;
    REQUIRE(ParseGatePayload(proc->request.gate_payload.data(), proc->request.gate_payload.size(),
                             &parsed));
    CHECK(parsed.documents == std::vector<std::string>{"/a.txt", "/b.txt"});

    LaunchExtras open_extras;
    open_extras.documents = {"/home/a.txt"};
    open_extras.descriptors = {-1};
    const Started plain = rig.supervisor.Launch(MakePlan("alpha"), true, 6, &open_extras);
    REQUIRE(plain.status == static_cast<uint32_t>(LaunchStatus::Started));
    const FakeHost::Proc* open = rig.host.Find(plain.process);
    REQUIRE(open != nullptr);
    REQUIRE(ParseGatePayload(open->request.gate_payload.data(), open->request.gate_payload.size(),
                             &parsed));
    CHECK(parsed.documents == std::vector<std::string>{"/home/a.txt"});
}

TEST_CASE("gate payload: a note and names round-trip and a bad one is refused", "[gate]")
{
    GateLaunch launch;
    launch.note = "cd /home";
    launch.documents = {"/a", std::string(255, 'x')};
    launch.documents[1][0] = '/';
    const std::string bytes = EncodeGatePayload(launch);
    GateLaunch back;
    REQUIRE(ParseGatePayload(bytes.data(), bytes.size(), &back));
    CHECK(back.note == launch.note);
    CHECK(back.documents == launch.documents);
    GateLaunch empty;
    const std::string none = EncodeGatePayload(empty);
    REQUIRE(ParseGatePayload(none.data(), none.size(), &back));
    CHECK(back.note.empty());
    CHECK(back.documents.empty());
    CHECK(bytes.size() <= MaxGatePayloadBytes);
    GateLaunch partial;
    CHECK(!ParseGatePayload(bytes.data(), 1, &partial));
    CHECK(!ParseGatePayload(bytes.data(), bytes.size() - 1, &partial));
    const std::string relative = std::string("\x01\0\0", 3) + std::string("\x02\0xy", 4);
    CHECK(!ParseGatePayload(relative.data(), relative.size(), &partial));
    const std::string trailing = bytes + "x";
    CHECK(!ParseGatePayload(trailing.data(), trailing.size(), &partial));
    const std::string too_many = std::string(1, static_cast<char>(MaxDocuments + 1)) + std::string("\0\0", 2);
    CHECK(!ParseGatePayload(too_many.data(), too_many.size(), &partial));
    std::string fewer = bytes;
    fewer[0] = 1;
    CHECK(!ParseGatePayload(fewer.data(), fewer.size(), &partial));
    CHECK(ParseGatePayload("", 0, &back));
    GateLaunch blanked;
    blanked.documents = {""};
    const std::string blank = EncodeGatePayload(blanked);
    REQUIRE(ParseGatePayload(blank.data(), blank.size(), &back));
    CHECK(back.documents == blanked.documents);
}

TEST_CASE("gate reads the payload the write end left and keeps the descriptors", "[supervisor][gate]")
{
    CHECK(InChild([] {
        GateEnvironment environment;
        GateLaunch launch;
        launch.note = "hello";
        int gate = 0;
        int writer = 0;
        if (!HoldDocumentsAndGate(0, EncodeGatePayload(launch), true, &gate, &writer))
        {
            return false;
        }
        environment.Set(GateValue(gate, getppid()));
        return gate == 3 && PassGate(2000) == GateResult::Passed &&
               LaunchedWith().note == "hello" && LaunchedWith().documents.empty() && !IsOpen(gate);
    }));
}

TEST_CASE("gate with no documents in its payload closes no descriptor but its own",
          "[supervisor][gate]")
{
    CHECK(InChild([] {
        GateEnvironment environment;
        int gate = 0;
        int writer = 0;
        if (!HoldDocumentsAndGate(3, std::string(), true, &gate, &writer))
        {
            return false;
        }
        environment.Set(GateValue(gate, getppid()));
        return PassGate(2000) == GateResult::Passed && IsOpen(3) && IsOpen(4) && IsOpen(5) &&
               !IsOpen(gate) && LaunchedWith().documents.empty();
    }));
}

TEST_CASE("gate keeps its documents out of the program's children and hands them over",
          "[supervisor][gate]")
{
    CHECK(InChild([] {
        GateEnvironment environment;
        GateLaunch launch;
        launch.documents = {"/home/a.txt", "/home/b.txt"};
        int gate = 0;
        int writer = 0;
        if (!HoldDocumentsAndGate(2, EncodeGatePayload(launch), true, &gate, &writer))
        {
            return false;
        }
        environment.Set(GateValue(gate, getppid()));
        return PassGate(2000) == GateResult::Passed && LaunchedWith().documents == launch.documents &&
               IsOpen(3) && IsOpen(4) && CloseOnExec(3) && CloseOnExec(4) && !IsOpen(gate);
    }));
}

TEST_CASE("gate marks its documents close-on-exec when it times out, is stale or is not a pipe",
          "[supervisor][gate]")
{
    CHECK(InChild([] {
        GateEnvironment environment;
        int gate = 0;
        int writer = 0;
        if (!HoldDocumentsAndGate(2, std::string(), false, &gate, &writer))
        {
            return false;
        }
        environment.Set(GateValue(gate, getppid()));
        return PassGate(100) == GateResult::TimedOut && CloseOnExec(3) && CloseOnExec(4) &&
               IsOpen(3) && IsOpen(4);
    }));
    CHECK(InChild([] {
        GateEnvironment environment;
        int gate = 0;
        int writer = 0;
        if (!HoldDocumentsAndGate(2, std::string(), true, &gate, &writer))
        {
            return false;
        }
        environment.Set(GateValue(gate, getppid() + 1));
        return PassGate(100) == GateResult::Stale && CloseOnExec(3) && CloseOnExec(4) &&
               IsOpen(gate);
    }));
    CHECK(InChild([] {
        GateEnvironment environment;
        int gate = 0;
        int writer = 0;
        if (!HoldDocumentsAndGate(2, std::string(), true, &gate, &writer))
        {
            return false;
        }
        const int plain = open("/dev/null", O_RDONLY);
        if (plain < 0 || dup2(plain, gate) != gate)
        {
            return false;
        }
        environment.Set(GateValue(gate, getppid()));
        return PassGate(100) == GateResult::Invalid && CloseOnExec(3) && CloseOnExec(4);
    }));
}

TEST_CASE("gate whose payload counts fewer documents than its number closes only those",
          "[supervisor][gate]")
{
    CHECK(InChild([] {
        GateEnvironment environment;
        GateLaunch launch;
        launch.documents = {"/home/a.txt"};
        int gate = 0;
        int writer = 0;
        if (!HoldDocumentsAndGate(3, EncodeGatePayload(launch), true, &gate, &writer))
        {
            return false;
        }
        environment.Set(GateValue(gate, getppid()));
        return PassGate(2000) == GateResult::Passed && !IsOpen(3) && IsOpen(4) && IsOpen(5) &&
               LaunchedWith().documents.empty();
    }));
}

TEST_CASE("supervisor S8-0: the compositor and the greeter start with their views", "[supervisor]")
{
    Rig rig(LoginConfig());
    rig.Boot();
    const auto* compositor = rig.host.Last(Kind::Compositor);
    const auto* greeter = rig.host.Last(Kind::Greeter);
    REQUIRE(compositor != nullptr);
    REQUIRE(greeter != nullptr);
    REQUIRE(compositor->request.view.size() == 4);
    CHECK(compositor->request.view[1].path == "/proc");
    CHECK(compositor->request.view[2].path == "/dev/fb0");
    CHECK(compositor->request.view[3].path == "/dev/mouse");
    REQUIRE(greeter->request.view.size() == 1);
    CHECK(greeter->request.view[0].path == "/system");
    CHECK(greeter->request.view[0].access ==
          (FeatherOS::User::ViewRead | FeatherOS::User::ViewExecute));
}

TEST_CASE("supervisor S8-2: only a compositor that starts a tester reads /tmp", "[supervisor]")
{
    Config config = LoginConfig();
    config.compositor = {"/system/compositor", "--start-role", "tester", "uitest --script /tmp/t"};
    Rig tester(config);
    tester.Boot();
    const auto* started = tester.host.Last(Kind::Compositor);
    REQUIRE(started != nullptr);
    REQUIRE(started->request.view.size() == 5);
    CHECK(started->request.view[4].path == "/tmp");
    CHECK(started->request.view[4].access == FeatherOS::User::ViewRead);

    Rig normal(LoginConfig());
    normal.Boot();
    for (const auto& grant : normal.host.Last(Kind::Compositor)->request.view)
    {
        CHECK(grant.path != "/tmp");
    }
}

TEST_CASE("supervisor S8-0: an app with a view gets its folder, one without gets neither",
          "[supervisor]")
{
    Rig rig(PersonConfig());
    rig.Boot();
    AppEntry entry;
    entry.id = "boxed";
    entry.command = "/system/boxed";
    entry.view = "/etc:r";
    entry.confined = true;
    LaunchPlan boxed;
    uint32_t status = 0;
    REQUIRE(PlanLaunch(entry, 0, 0, &boxed, &status));

    const Started open = rig.supervisor.Launch(MakePlan("open"), true, 5);
    REQUIRE(open.status == static_cast<uint32_t>(LaunchStatus::Started));
    const FakeHost::Proc* plain = rig.host.Find(open.process);
    REQUIRE(plain != nullptr);
    CHECK(plain->request.view.empty());
    CHECK(plain->request.folders.empty());

    const Started closed = rig.supervisor.Launch(boxed, true, 6);
    REQUIRE(closed.status == static_cast<uint32_t>(LaunchStatus::Started));
    const FakeHost::Proc* proc = rig.host.Find(closed.process);
    REQUIRE(proc != nullptr);
    REQUIRE(proc->request.view.size() == 4);
    CHECK(proc->request.view[0].path == "/system");
    CHECK(proc->request.view[1].path == "/home/mark/Library/boxed");
    CHECK(proc->request.view[1].access == (FeatherOS::User::ViewRead | FeatherOS::User::ViewWrite |
                                           FeatherOS::User::ViewLift));
    CHECK(proc->request.view[2].path == "/home/mark/Library");
    CHECK(proc->request.view[2].access == FeatherOS::User::ViewHide);
    CHECK(proc->request.view[3].path == "/etc");
    CHECK(proc->request.folders ==
          std::vector<std::string>{"/home/mark/Library", "/home/mark/Library/boxed",
                                   "/home/mark/Library/boxed/tmp"});
}

TEST_CASE("supervisor keeps the apps over a compositor end and names them to the next one",
          "[supervisor]")
{
    Rig rig;
    rig.Boot();
    const uint64_t app = rig.supervisor.Launch(MakePlan("alpha"), true, 10).process;
    const uint64_t shell = rig.host.Last(Kind::Shell)->process;
    rig.At(20);
    const size_t grants = rig.host.Count(ControlOp::Grant);

    rig.host.End(rig.host.Last(Kind::Compositor)->process, 1);
    rig.At(30);
    CHECK_FALSE(rig.host.Find(app)->term);
    rig.host.End(shell, 0);
    rig.At(40);
    REQUIRE(rig.host.Spawned(Kind::Compositor) == 2);
    CHECK(rig.host.Count(ControlOp::Grant) == 0 + grants);

    rig.host.Ready();
    rig.At(50);
    CHECK_FALSE(rig.host.Find(app)->term);
    CHECK(rig.host.Granted(app));

    SECTION("a third end gives the text shell and ends the app")
    {
        for (int round = 0; round < 2; ++round)
        {
            rig.host.End(rig.host.Last(Kind::Compositor)->process, 1);
            rig.At(100 + round * 100);
            rig.host.End(rig.host.Last(Kind::Shell)->process, 0);
            rig.At(150 + round * 100);
        }
        CHECK(rig.supervisor.InTextShell());
        CHECK(rig.host.Find(app)->term);
    }
}

namespace
{

DropGrant DropFor(uint64_t process, const char* path = "/home/user/a.txt")
{
    DropGrant drop = {};
    drop.process_low = static_cast<uint32_t>(process);
    drop.process_high = static_cast<uint32_t>(process >> 32);
    drop.drag = 3;
    drop.volume_low = 1;
    drop.node_low = 10;
    std::strncpy(drop.path, path, sizeof(drop.path) - 1);
    return drop;
}

LaunchPlan ConfinedPlan(const std::string& id)
{
    AppEntry entry;
    entry.id = id;
    entry.name = "App " + id;
    entry.command = "/system/" + id;
    entry.confined = true;
    LaunchPlan plan;
    uint32_t status = 0;
    REQUIRE(PlanLaunch(entry, 0, 0, &plan, &status));
    return plan;
}

} // namespace

std::vector<Session::Deliver> Delivered(FakeHost& host)
{
    std::vector<Session::Deliver> found;
    for (const ControlMessage& message : host.Sent())
    {
        if (message.op == ControlOp::Deliver)
        {
            found.push_back(message.body.deliver);
        }
    }
    return found;
}

TEST_CASE("session.launch: a running app that takes documents is handed them",
          "[supervisor][session]")
{
    SessionRig rig;
    LaunchExtras extras;
    extras.documents = {"/home/user/a.txt"};
    extras.descriptors = {9};
    extras.asker = 77;
    const Session::Launch request = rig.Request("pages", LaunchNewInstance, 1);
    const SessionReply first = rig.backend.Launch(request, 0, 10, extras);
    REQUIRE(first.status == static_cast<uint32_t>(LaunchStatus::Started));
    CHECK(Delivered(rig.host).empty());

    const SessionReply second = rig.backend.Launch(request, 0, 20, extras);
    CHECK(second.status == static_cast<uint32_t>(LaunchStatus::Started));
    CHECK(second.process == first.process);
    const auto frames = Delivered(rig.host);
    REQUIRE(frames.size() == 1);
    CHECK(frames[0].grant == 0);
    CHECK(frames[0].flags == 0);
    CHECK(ProcessOf(frames[0].asker_low, frames[0].asker_high) == 77);
    CHECK(std::string(frames[0].text) == "/home/user/a.txt");
    CHECK(rig.host.drops.empty());

    // A confined asker is answered as if nothing took documents, stale path or not.
    LaunchExtras confined = extras;
    confined.asker_confined = true;
    CHECK(rig.backend.Launch(request, 0, 25, confined).process != first.process);
    CHECK(Delivered(rig.host).size() == 1);

    // The path no longer names the descriptor's file: a new process, as before.
    rig.host.document_stale = true;
    const SessionReply stale = rig.backend.Launch(request, 0, 30, extras);
    CHECK(stale.status == static_cast<uint32_t>(LaunchStatus::Started));
    CHECK(stale.process != first.process);
}

TEST_CASE("session.launch: a delivery that falls back costs one launch", "[supervisor][session]")
{
    SessionRig rig;
    LaunchExtras extras;
    extras.documents = {"/home/user/a.txt"};
    extras.descriptors = {9};
    rig.host.document_stale = true;
    const Session::Launch request = rig.Request("pages", LaunchNewInstance, 1);
    for (size_t index = 0; index < LaunchesPerWindow; ++index)
    {
        CHECK(rig.backend.Launch(request, 0, 10, extras).status ==
              static_cast<uint32_t>(LaunchStatus::Started));
    }
}

TEST_CASE("supervisor hands a confined app a grant number, never a path", "[supervisor]")
{
    Config config = BasicConfig();
    config.greeter = {"/system/greeter"};
    config.can_unlock = true;
    Rig rig(config);
    rig.Boot();
    const uint64_t confined = rig.supervisor.Launch(ConfinedPlan("notes"), true, 10).process;
    REQUIRE(confined != 0);

    LaunchExtras note;
    note.note = "/home/user/a.txt";
    CHECK_FALSE(rig.supervisor.Deliver(confined, note, true));
    LaunchExtras extras;
    extras.documents = {"/home/user/a.txt"};
    extras.descriptors = {9};
    rig.host.portal_up = false;
    CHECK_FALSE(rig.supervisor.Deliver(confined, extras, true));
    CHECK(Delivered(rig.host).empty());

    rig.host.portal_up = true;
    rig.host.drops.clear();
    REQUIRE(rig.supervisor.Deliver(confined, extras, true));
    REQUIRE(rig.host.drops.size() == 1);
    CHECK(std::string(rig.host.drops[0].second.path) == "/home/user/a.txt");
    const auto frames = Delivered(rig.host);
    REQUIRE(frames.size() == 1);
    CHECK((frames[0].grant & 0x80000000U) != 0);
    CHECK(frames[0].grant == rig.host.drops[0].second.drag);
    CHECK(frames[0].flags == GrantByUser);
    CHECK(frames[0].text[0] == '\0');
}

TEST_CASE("supervisor passes a drop grant only for its own confined app", "[supervisor]")
{
    Config config = BasicConfig();
    config.greeter = {"/system/greeter"};
    config.can_unlock = true;
    Rig rig(config);
    rig.Boot();
    const uint64_t confined = rig.supervisor.Launch(ConfinedPlan("notes"), true, 10).process;
    const uint64_t plain = rig.supervisor.Launch(MakePlan("files"), true, 10).process;
    REQUIRE(confined != 0);
    REQUIRE(plain != 0);

    DropGrant drop = DropFor(confined);
    rig.host.CompositorSays(ControlOp::DropGrant, &drop, sizeof(drop));
    rig.At(20);
    REQUIRE(rig.host.drops.size() == 1);
    CHECK(rig.host.drops[0].second.drag == 3);
    CHECK(std::string(rig.host.drops[0].second.path) == "/home/user/a.txt");

    // An unconfined app has no use for one, and a process desktop did not start gets none.
    drop = DropFor(plain);
    rig.host.CompositorSays(ControlOp::DropGrant, &drop, sizeof(drop));
    drop = DropFor(confined + 1000);
    rig.host.CompositorSays(ControlOp::DropGrant, &drop, sizeof(drop));
    drop = DropFor(rig.host.Last(Kind::Shell)->process);
    rig.host.CompositorSays(ControlOp::DropGrant, &drop, sizeof(drop));
    rig.At(30);
    CHECK(rig.host.drops.size() == 1);

    // Nothing while the screen is locked.
    rig.host.CompositorSays(ControlOp::LockAsked, nullptr, 0);
    rig.At(40);
    drop = DropFor(confined);
    rig.host.CompositorSays(ControlOp::DropGrant, &drop, sizeof(drop));
    rig.At(50);
    CHECK(rig.host.drops.size() == 1);
}

TEST_CASE("control drop grants carry a normal path and a process", "[supervisor]")
{
    uint8_t frame[MaxFrameSize];
    DropGrant drop = DropFor(7);
    CHECK(ValidDropGrant(drop));
    CHECK(EncodeControl(ControlOp::DropGrant, &drop, sizeof(drop), frame, sizeof(frame)) != 0);
    for (const char* path : {"relative/a.txt", "/home/../etc/x", "/home/u/", "", "/a\tb"})
    {
        drop = DropFor(7, path);
        CHECK_FALSE(ValidDropGrant(drop));
    }
    drop = DropFor(0);
    CHECK_FALSE(ValidDropGrant(drop));
    drop = DropFor(7);
    drop.drag = 0;
    CHECK_FALSE(ValidDropGrant(drop));
    drop = DropFor(7);
    drop.reserved = 1;
    CHECK_FALSE(ValidDropGrant(drop));
    drop = DropFor(7);
    std::memset(drop.path, 'a', sizeof(drop.path));
    drop.path[0] = '/';
    CHECK_FALSE(ValidDropGrant(drop));
    // Only the compositor sends one.
    CHECK(EncodeControl(ControlOp::DropGrant, &drop, sizeof(drop), frame, sizeof(frame)) == 0);
    ControlDecoder to_compositor(ControlDirection::ToCompositor);
    drop = DropFor(7);
    const size_t length =
        EncodeControl(ControlOp::DropGrant, &drop, sizeof(drop), frame, sizeof(frame));
    to_compositor.Feed(frame, length);
    ControlMessage message;
    CHECK(to_compositor.Next(&message) == FeatherOS::Desktop::Wire::DecodeStatus::Bad);
}

namespace
{

GrantChange Change(GrantChangeKind kind, const char* app_id, const char* path = "",
                   uint64_t process = 0, uint32_t changes = 0)
{
    GrantChange change = {};
    change.kind = static_cast<uint32_t>(kind);
    change.changes = changes;
    change.process_low = static_cast<uint32_t>(process);
    change.process_high = static_cast<uint32_t>(process >> 32);
    std::strncpy(change.app_id, app_id, sizeof(change.app_id) - 1);
    std::strncpy(change.path, path, sizeof(change.path) - 1);
    return change;
}

uint64_t PortalOf(Rig& rig)
{
    for (const auto& proc : rig.host.procs)
    {
        if (proc.alive && !proc.request.words.empty() && proc.request.words[0] == "/system/portal")
        {
            return proc.process;
        }
    }
    return 0;
}

} // namespace

TEST_CASE("supervisor: only Settings changes folder grants, and a narrowing ends the app",
          "[supervisor][grants]")
{
    Rig rig(PersonConfig());
    rig.Boot();
    const uint64_t settings =
        rig.supervisor.Launch(MakePlan("settings", false, RoleSettings), true, 5).process;
    const uint64_t notes = rig.supervisor.Launch(ConfinedPlan("notes"), true, 6).process;
    REQUIRE(settings != 0);
    REQUIRE(notes != 0);
    const uint32_t roles = rig.supervisor.RolesOf(settings);
    REQUIRE((roles & RoleSettings) != 0);

    // No role, or a path D3 refuses: nothing is stored.
    CHECK_FALSE(rig.supervisor.ChangeGrant(
        Change(GrantChangeKind::AddFolder, "notes", "/home/mark/Projects"), 0, notes, false));
    CHECK_FALSE(rig.supervisor.ChangeGrant(
        Change(GrantChangeKind::AddFolder, "notes", "/home/mark/Library/other"), roles, settings,
        false));
    CHECK_FALSE(rig.supervisor.ChangeGrant(
        Change(GrantChangeKind::FullAccessAsked, "notes", "", notes), roles, settings, false));
    CHECK(rig.host.saves == 0);

    // Widening is stored and applies at the next launch: the app keeps running.
    REQUIRE(rig.supervisor.ChangeGrant(
        Change(GrantChangeKind::AddFolder, "notes", "/home/mark/Projects"), roles, settings,
        false));
    CHECK(rig.supervisor.ChangeGrant(
        Change(GrantChangeKind::SetChanges, "notes", "/home/mark/Projects", 0, 1), roles,
        settings, false));
    CHECK(rig.host.saves == 2);
    CHECK(rig.host.view_ended.empty());
    GrantStore store;
    store = {};
    store.Parse(rig.host.grant_text);
    const std::vector<GrantEntry> folders = store.FoldersOf("notes", false, "/home/mark");
    REQUIRE(folders.size() == 1);
    CHECK(folders[0].path == "/home/mark/Projects");

    // A write that fails changes nothing and ends nothing.
    rig.host.save_works = false;
    CHECK_FALSE(rig.supervisor.ChangeGrant(
        Change(GrantChangeKind::RemoveFolder, "notes", "/home/mark/Projects"), roles, settings,
        false));
    CHECK(rig.host.view_ended.empty());
    rig.host.save_works = true;

    // Narrowing (switch off, then remove) ends every running instance, and only it.
    const uint64_t other = rig.supervisor.Launch(ConfinedPlan("viewer"), true, 7).process;
    REQUIRE(rig.supervisor.ChangeGrant(
        Change(GrantChangeKind::SetChanges, "notes", "/home/mark/Projects", 0, 0), roles,
        settings, false));
    CHECK(rig.host.view_ended == std::vector<uint64_t>{notes});
    REQUIRE(rig.supervisor.ChangeGrant(
        Change(GrantChangeKind::RemoveFolder, "notes", "/home/mark/Projects"), roles, settings,
        false));
    store = {};
    store.Parse(rig.host.grant_text);
    CHECK(store.FoldersOf("notes", false, "/home/mark").empty());
    CHECK(std::find(rig.host.view_ended.begin(), rig.host.view_ended.end(), other) ==
          rig.host.view_ended.end());
    CHECK(std::find(rig.host.view_ended.begin(), rig.host.view_ended.end(), settings) ==
          rig.host.view_ended.end());
}

TEST_CASE("supervisor: Full Disk Access from Settings, and read-only from the portal for the "
          "app that asked",
          "[supervisor][grants]")
{
    Config config = PersonConfig();
    config.portal = {"/system/portal"};
    Rig rig(config);
    rig.Boot();
    rig.At(10);
    const uint64_t portal = PortalOf(rig);
    REQUIRE(portal != 0);
    const uint32_t portal_roles = rig.supervisor.RolesOf(portal);
    CHECK(portal_roles == RolePortal);
    const uint64_t notes = rig.supervisor.Launch(ConfinedPlan("notes"), true, 11).process;
    const uint64_t plain = rig.supervisor.Launch(MakePlan("files"), true, 12).process;
    REQUIRE(notes != 0);

    // The check names the asking process; another id, an unconfined app or another asker fail.
    CHECK(rig.supervisor.ChangeGrant(Change(GrantChangeKind::FullAccessAsked, "notes", "", notes),
                                     portal_roles, portal, false));
    CHECK_FALSE(rig.supervisor.ChangeGrant(
        Change(GrantChangeKind::FullAccessAsked, "viewer", "", notes), portal_roles, portal,
        false));
    CHECK_FALSE(rig.supervisor.ChangeGrant(
        Change(GrantChangeKind::FullAccessAsked, "files", "", plain), portal_roles, portal, false));
    CHECK_FALSE(rig.supervisor.ChangeGrant(
        Change(GrantChangeKind::FullAccessAsked, "notes", "", notes), RolePortal, notes, false));
    CHECK(rig.host.saves == 0);

    // The portal may not ask for changes, nor change folders.
    CHECK_FALSE(rig.supervisor.ChangeGrant(
        Change(GrantChangeKind::SetFullAccess, "notes", "", notes, 1), portal_roles, portal,
        false));
    CHECK_FALSE(rig.supervisor.ChangeGrant(
        Change(GrantChangeKind::AddFolder, "notes", "/home/mark/Projects", notes), portal_roles,
        portal, false));
    CHECK_FALSE(rig.supervisor.ChangeGrant(
        Change(GrantChangeKind::ClearFullAccess, "notes", "", notes), portal_roles, portal,
        false));
    REQUIRE(rig.supervisor.ChangeGrant(
        Change(GrantChangeKind::SetFullAccess, "notes", "", notes, 0), portal_roles, portal,
        false));
    GrantStore store;
    store = {};
    store.Parse(rig.host.grant_text);
    bool changes = true;
    CHECK(store.FullAccessOf("notes", &changes));
    CHECK_FALSE(changes);
    CHECK(rig.host.view_ended.empty());
    // Asked again once granted: no second dialog.
    CHECK_FALSE(rig.supervisor.ChangeGrant(
        Change(GrantChangeKind::FullAccessAsked, "notes", "", notes), portal_roles, portal,
        false));

    // Settings raises it, then revokes it, which ends the app.
    const uint64_t settings =
        rig.supervisor.Launch(MakePlan("settings", false, RoleSettings), true, 13).process;
    const uint32_t roles = rig.supervisor.RolesOf(settings);
    REQUIRE(rig.supervisor.ChangeGrant(Change(GrantChangeKind::SetFullAccess, "notes", "", 0, 1),
                                       roles, settings, false));
    // The portal never lowers what Settings set.
    REQUIRE(rig.supervisor.ChangeGrant(
        Change(GrantChangeKind::SetFullAccess, "notes", "", notes, 0), portal_roles, portal,
        false));
    store = {};
    store.Parse(rig.host.grant_text);
    CHECK(store.FullAccessOf("notes", &changes));
    CHECK(changes);
    CHECK(rig.host.view_ended.empty());
    REQUIRE(rig.supervisor.ChangeGrant(Change(GrantChangeKind::ClearFullAccess, "notes"), roles,
                                       settings, false));
    CHECK(rig.host.view_ended == std::vector<uint64_t>{notes});
    store = {};
    store.Parse(rig.host.grant_text);
    CHECK_FALSE(store.FullAccessOf("notes", &changes));

    // An ended app is never asked for again.
    CHECK_FALSE(rig.supervisor.ChangeGrant(
        Change(GrantChangeKind::FullAccessAsked, "notes", "", notes), portal_roles, portal,
        false));
}

TEST_CASE("supervisor: a narrowing ends the helpers of an instance that already ended",
          "[supervisor][grants]")
{
    Rig rig(PersonConfig());
    rig.Boot();
    const uint64_t settings =
        rig.supervisor.Launch(MakePlan("settings", false, RoleSettings), true, 5).process;
    const uint32_t roles = rig.supervisor.RolesOf(settings);
    REQUIRE(rig.supervisor.ChangeGrant(
        Change(GrantChangeKind::AddFolder, "notes", "/home/mark/Projects"), roles, settings,
        false));
    const uint64_t first = rig.supervisor.Launch(ConfinedPlan("notes"), true, 6).process;
    const uint64_t second = rig.supervisor.Launch(ConfinedPlan("notes"), true, 7).process;
    REQUIRE(first != 0);
    REQUIRE(second != 0);
    // The first left a helper behind; the second left nothing.
    rig.host.live_origins.push_back(first);
    rig.host.End(first, 0);
    rig.host.End(second, 0);
    rig.At(10);

    REQUIRE(rig.supervisor.ChangeGrant(
        Change(GrantChangeKind::RemoveFolder, "notes", "/home/mark/Projects"), roles, settings,
        false));
    CHECK(rig.host.view_ended == std::vector<uint64_t>{first});

    // Once ended, an origin is not ended again.
    REQUIRE(rig.supervisor.ChangeGrant(
        Change(GrantChangeKind::AddFolder, "notes", "/home/mark/Projects"), roles, settings,
        false));
    REQUIRE(rig.supervisor.ChangeGrant(
        Change(GrantChangeKind::RemoveFolder, "notes", "/home/mark/Projects"), roles, settings,
        false));
    CHECK(rig.host.view_ended == std::vector<uint64_t>{first});
}

TEST_CASE("supervisor: a granted folder reached through a link is not granted",
          "[supervisor][grants]")
{
    Rig rig(PersonConfig());
    rig.Boot();
    const uint64_t settings =
        rig.supervisor.Launch(MakePlan("settings", false, RoleSettings), true, 5).process;
    const uint32_t roles = rig.supervisor.RolesOf(settings);
    for (const char* path : {"/home/mark/Projects", "/home/mark/Projects/sub", "/home/mark/Music"})
    {
        REQUIRE(rig.supervisor.ChangeGrant(Change(GrantChangeKind::AddFolder, "notes", path),
                                           roles, settings, false));
    }
    rig.host.linked = {"/home/mark/Projects/sub"};
    const uint64_t notes = rig.supervisor.Launch(ConfinedPlan("notes"), true, 6).process;
    REQUIRE(notes != 0);
    const FakeHost::Proc* proc = rig.host.Find(notes);
    REQUIRE(proc != nullptr);
    std::vector<std::string> paths;
    for (const ViewGrant& entry : proc->request.view)
    {
        paths.push_back(entry.path);
    }
    CHECK(std::find(paths.begin(), paths.end(), "/home/mark/Projects/sub") == paths.end());
    CHECK(std::find(paths.begin(), paths.end(), "/home/mark/Projects") != paths.end());
    CHECK(std::find(rig.host.logs.begin(), rig.host.logs.end(),
                    "desktop: a granted folder is a link or below one; left out") !=
          rig.host.logs.end());
    CHECK(rig.host.view_checked ==
          std::vector<std::string>{"/home/mark/Projects", "/home/mark/Music"});

    // A link swapped in after the check: the kernel's resolution differs, the app never runs.
    rig.host.linked.clear();
    rig.host.swapped = {"/home/mark/Music"};
    const Started swapped = rig.supervisor.Launch(ConfinedPlan("notes"), true, 7);
    CHECK(swapped.status == static_cast<uint32_t>(LaunchStatus::CannotStart));
    const FakeHost::Proc* last = rig.host.Last(Kind::App);
    REQUIRE(last != nullptr);
    CHECK(last->killed);
}
