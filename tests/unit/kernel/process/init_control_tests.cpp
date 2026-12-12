#include <catch2/catch_test_macros.hpp>

#include "user/init_config.h"
#include "user/init_control.h"

#include <algorithm>
#include <cstring>
#include <deque>
#include <string>
#include <vector>

namespace
{

using namespace FeatherOS::User::Init;

constexpr char BuiltIns[] = "once echo starting\n"
                            "respawn user=_dhcp dhcp\n"
                            "respawn /system/webd\n"
                            "respawn restart=keep guard\n"
                            "console /dev/tty1 shell\n"
                            "login /dev/tty2 login\n";

struct Link
{
    std::string incoming;
    std::vector<uint8_t> outgoing;
    bool root = false;
    bool closed = false;
    int reads_this_round = 0;
    int most_reads = 0;
};

struct Rig
{
    Configuration configuration{};
    Table table{&configuration, {}, 0};
    Control control{};
    uint64_t now = 1000;

    std::string disabled;
    bool disabled_exists = false;
    std::string temporary;
    bool temporary_exists = false;
    // 1 reading the file, 2 writing the temporary one, 3 the rename.
    int fail_step = 0;
    int discards = 0;
    std::vector<std::pair<uint64_t, bool>> signals;
    std::vector<std::string> started;
    uint64_t next_process = 100;

    std::vector<Link> connections;
    std::deque<int> waiting;
    int accepts_this_round = 0;
    int open = 0;
    int most_open = 0;
    int most_accepts = 0;

    Host host{this,
              [](void* context, Service* service) {
                  auto* rig = static_cast<Rig*>(context);
                  service->running = true;
                  service->process_id = rig->next_process++;
                  rig->started.emplace_back(service->command);
                  return true;
              },
              [](void* context, uint64_t process, bool force) {
                  static_cast<Rig*>(context)->signals.emplace_back(process, force);
              },
              [](void* context, char* text, uint64_t capacity, uint64_t* length) {
                  auto* rig = static_cast<Rig*>(context);
                  if (rig->fail_step == 1)
                  {
                      return false;
                  }
                  REQUIRE(rig->disabled.size() <= capacity);
                  std::memcpy(text, rig->disabled.data(), rig->disabled.size());
                  *length = rig->disabled.size();
                  return true;
              },
              [](void* context, const char* text, uint64_t length) {
                  auto* rig = static_cast<Rig*>(context);
                  if (rig->fail_step == 2)
                  {
                      return false;
                  }
                  rig->temporary.assign(text, length);
                  rig->temporary_exists = true;
                  return true;
              },
              [](void* context) {
                  auto* rig = static_cast<Rig*>(context);
                  if (rig->fail_step == 3)
                  {
                      return false;
                  }
                  rig->disabled = rig->temporary;
                  rig->disabled_exists = true;
                  rig->temporary_exists = false;
                  return true;
              },
              [](void* context) {
                  auto* rig = static_cast<Rig*>(context);
                  rig->temporary_exists = false;
                  ++rig->discards;
              }};

    Transport transport{
        this,
        [](void* context, bool* root) {
            auto* rig = static_cast<Rig*>(context);
            if (rig->waiting.empty())
            {
                return -1;
            }
            const int handle = rig->waiting.front();
            rig->waiting.pop_front();
            *root = rig->connections[static_cast<size_t>(handle)].root;
            ++rig->accepts_this_round;
            ++rig->open;
            rig->most_open = std::max(rig->most_open, rig->open);
            return handle;
        },
        [](void* context, int handle, uint8_t* buffer, uint64_t capacity) -> int64_t {
            auto* connection = &static_cast<Rig*>(context)->connections[static_cast<size_t>(handle)];
            REQUIRE_FALSE(connection->closed);
            connection->most_reads = std::max(connection->most_reads, ++connection->reads_this_round);
            // A server that waits here would never return: stop the test's loop instead.
            if (connection->reads_this_round > 100)
            {
                return -2;
            }
            if (connection->incoming.empty())
            {
                return -1;
            }
            const uint64_t count = std::min<uint64_t>(capacity, connection->incoming.size());
            std::memcpy(buffer, connection->incoming.data(), count);
            connection->incoming.erase(0, count);
            return static_cast<int64_t>(count);
        },
        [](void* context, int handle, const uint8_t* reply, uint64_t length) {
            auto& connection = static_cast<Rig*>(context)->connections[static_cast<size_t>(handle)];
            connection.outgoing.assign(reply, reply + length);
        },
        [](void* context, int handle) {
            auto* rig = static_cast<Rig*>(context);
            rig->connections[static_cast<size_t>(handle)].closed = true;
            --rig->open;
        }};

    Rig()
    {
        const Reporter reporter{nullptr, nullptr, nullptr};
        AddBuiltIn(&configuration, BuiltIns, sizeof(BuiltIns) - 1, reporter);
        for (uint32_t index = 0; index < configuration.service_count; ++index)
        {
            Service& service = configuration.services[index];
            if (service.policy != Policy::Once)
            {
                service.running = true;
                service.process_id = 10 + index;
            }
        }
    }

    // One round of the loop with the clock at `time`.
    void Round(uint64_t time)
    {
        now = time;
        accepts_this_round = 0;
        for (Link& connection : connections)
        {
            connection.reads_this_round = 0;
        }
        Pump(&control, &table, host, transport, now);
        most_accepts = std::max(most_accepts, accepts_this_round);
    }

    int Connect(const std::string& bytes, bool root)
    {
        Link connection;
        connection.incoming = bytes;
        connection.root = root;
        connections.push_back(connection);
        const int handle = static_cast<int>(connections.size() - 1);
        waiting.push_back(handle);
        return handle;
    }

    Status Change(uint16_t opcode, const std::string& name, bool root = true)
    {
        uint8_t request[RequestSize];
        const uint64_t size = BuildRequest(opcode, name.c_str(), request);
        const int handle = Connect(std::string(reinterpret_cast<char*>(request), size), root);
        Round(now);
        const Link& connection = connections[static_cast<size_t>(handle)];
        REQUIRE(connection.closed);
        REQUIRE(connection.outgoing.size() == HeaderSize);
        REQUIRE(ReplyTotal(connection.outgoing.data(), connection.outgoing.size()) == HeaderSize);
        return static_cast<Status>(ReplyObject(connection.outgoing.data()));
    }

    std::vector<Entry> List(bool root = false)
    {
        uint8_t request[RequestSize];
        const uint64_t size = BuildRequest(OpList, "", request);
        const int handle = Connect(std::string(reinterpret_cast<char*>(request), size), root);
        Round(now);
        const Link& connection = connections[static_cast<size_t>(handle)];
        REQUIRE(connection.closed);
        const auto total = ReplyTotal(connection.outgoing.data(), connection.outgoing.size());
        REQUIRE(total == connection.outgoing.size());
        std::vector<Entry> entries;
        for (uint32_t index = 0; index < ReplyObject(connection.outgoing.data()); ++index)
        {
            Entry entry{};
            REQUIRE(DecodeEntry(connection.outgoing.data(), connection.outgoing.size(), index,
                                &entry));
            entries.push_back(entry);
        }
        return entries;
    }

    Service& Named(const std::string& name)
    {
        for (uint32_t index = 0; index < configuration.service_count; ++index)
        {
            char own[NameSize];
            ServiceName(configuration.services[index], own, sizeof(own));
            if (name == own)
            {
                return configuration.services[index];
            }
        }
        FAIL("no service " << name);
        return configuration.services[0];
    }
};

const Entry* FindEntry(const std::vector<Entry>& entries, const std::string& name)
{
    for (const Entry& entry : entries)
    {
        if (name == entry.name)
        {
            return &entry;
        }
    }
    return nullptr;
}

} // namespace

TEST_CASE("init control: a list shows each service with its state, process and flags", "[init-control]")
{
    Rig rig;
    const std::vector<Entry> entries = rig.List();
    REQUIRE(entries.size() == 6);
    const Entry* dhcp = FindEntry(entries, "dhcp");
    REQUIRE(dhcp != nullptr);
    REQUIRE(dhcp->state == State::Running);
    REQUIRE(dhcp->process == rig.Named("dhcp").process_id);
    REQUIRE(dhcp->flags == FlagEnabledAtBoot);
    REQUIRE(FindEntry(entries, "guard")->flags == (FlagEnabledAtBoot | FlagCore));
    REQUIRE(FindEntry(entries, "/dev/tty1")->flags == (FlagEnabledAtBoot | FlagCore));
    REQUIRE(FindEntry(entries, "/dev/tty2")->flags == (FlagEnabledAtBoot | FlagCore));
    const Entry* once = FindEntry(entries, "echo");
    REQUIRE(once->state == State::Finished);
    REQUIRE(once->process == 0);
    REQUIRE(FindEntry(entries, "webd") != nullptr);
}

TEST_CASE("init control: a list from any user is answered, a change from a user is not done",
          "[init-control]")
{
    Rig rig;
    REQUIRE(rig.List(false).size() == 6);
    for (const uint16_t opcode : {OpStart, OpStop, OpRestart, OpEnable, OpDisable})
    {
        for (const char* name : {"dhcp", "guard", "nothing"})
        {
            REQUIRE(rig.Change(opcode, name, false) == Status::NotPermitted);
        }
    }
    REQUIRE(rig.signals.empty());
    REQUIRE(rig.started.empty());
    REQUIRE_FALSE(rig.disabled_exists);
    REQUIRE(rig.Named("dhcp").running);
}

TEST_CASE("init control: stop is SIGTERM, then SIGKILL after 2 s, and the service stays stopped",
          "[init-control]")
{
    Rig rig;
    Service& dhcp = rig.Named("dhcp");
    REQUIRE(rig.Change(OpStop, "dhcp") == Status::Done);
    REQUIRE(rig.signals == std::vector<std::pair<uint64_t, bool>>{{dhcp.process_id, false}});
    REQUIRE(dhcp.running);
    REQUIRE(rig.Change(OpStop, "dhcp") == Status::Already);
    SweepStops(&rig.table, rig.now + StopGraceMilliseconds - 1, rig.host);
    REQUIRE(rig.signals.size() == 1);
    SweepStops(&rig.table, rig.now + StopGraceMilliseconds, rig.host);
    REQUIRE(rig.signals.size() == 2);
    REQUIRE(rig.signals[1].second);
    SweepStops(&rig.table, rig.now + 5000, rig.host);
    REQUIRE(rig.signals.size() == 2);

    dhcp.running = false;
    REQUIRE(AfterExitOrStop(&dhcp, rig.now + 2100) == Exit::Stopped);
    REQUIRE(dhcp.restarts == 0);
    REQUIRE(FindEntry(rig.List(), "dhcp")->state == State::Stopped);
    REQUIRE(rig.Change(OpStop, "dhcp") == Status::Already);
    REQUIRE(rig.Change(OpStart, "dhcp") == Status::Done);
    REQUIRE(dhcp.running);
    REQUIRE(FindEntry(rig.List(), "dhcp")->state == State::Running);
    REQUIRE(rig.Change(OpStart, "dhcp") == Status::Already);
}

TEST_CASE("init control: restart stops, then starts when the service has ended", "[init-control]")
{
    Rig rig;
    Service& dhcp = rig.Named("dhcp");
    REQUIRE(rig.Change(OpRestart, "dhcp") == Status::Done);
    REQUIRE(rig.signals.size() == 1);
    REQUIRE(rig.started.empty());
    REQUIRE(rig.Change(OpRestart, "dhcp") == Status::Done);
    REQUIRE(rig.signals.size() == 1);
    dhcp.running = false;
    REQUIRE(AfterExitOrStop(&dhcp, rig.now) == Exit::Now);
    REQUIRE_FALSE(dhcp.stopped);
    // A stopped one is started by restart too.
    Service& web = rig.Named("webd");
    REQUIRE(rig.Change(OpStop, "webd") == Status::Done);
    web.running = false;
    REQUIRE(AfterExitOrStop(&web, rig.now) == Exit::Stopped);
    REQUIRE(rig.Change(OpRestart, "webd") == Status::Done);
    REQUIRE(web.running);
    REQUIRE(rig.started.size() == 1);
}

TEST_CASE("init control: a service that waits to restart is stopped by cancelling the wait",
          "[init-control]")
{
    Rig rig;
    Service& web = rig.Named("webd");
    web.running = false;
    web.restart_at = rig.now + 5000;
    REQUIRE(FindEntry(rig.List(), "webd")->state == State::Failed);
    REQUIRE(rig.Change(OpStop, "webd") == Status::Done);
    REQUIRE(web.restart_at == 0);
    REQUIRE_FALSE(TakeDueRestart(&web, rig.now + 6000));
    REQUIRE(rig.signals.empty());
}

TEST_CASE("init control: a service that ends on its own is restarted or not as before",
          "[init-control]")
{
    Rig rig;
    Service& web = rig.Named("webd");
    web.running = false;
    REQUIRE(AfterExitOrStop(&web, rig.now) == Exit::Now);
    Service& echo = rig.Named("echo");
    REQUIRE(AfterExitOrStop(&echo, rig.now) == Exit::Stopped);
    REQUIRE_FALSE(echo.stopped);
    REQUIRE(rig.Change(OpStart, "echo") == Status::Done);
    REQUIRE(rig.started.back() == "echo starting");
}

TEST_CASE("init control: a core service is never stopped, restarted, enabled or disabled",
          "[init-control]")
{
    Rig rig;
    for (const char* name : {"guard", "/dev/tty1", "/dev/tty2"})
    {
        for (const uint16_t opcode : {OpStop, OpRestart, OpEnable, OpDisable})
        {
            REQUIRE(rig.Change(opcode, name) == Status::Core);
        }
        REQUIRE(rig.Change(OpStart, name) == Status::Already);
    }
    REQUIRE(rig.signals.empty());
    REQUIRE_FALSE(rig.disabled_exists);
    REQUIRE(rig.Named("guard").running);
    REQUIRE_FALSE(rig.Named("guard").stopping);
}

TEST_CASE("init control: an unknown or unterminated name is refused", "[init-control]")
{
    Rig rig;
    for (const uint16_t opcode : {OpStart, OpStop, OpRestart, OpEnable, OpDisable})
    {
        REQUIRE(rig.Change(opcode, "nothing") == Status::Unknown);
        REQUIRE(rig.Change(opcode, "") == Status::Unknown);
        REQUIRE(rig.Change(opcode, "dhc") == Status::Unknown);
    }
    std::string frame(RequestSize, 'd');
    frame[0] = static_cast<char>(OpStop);
    frame[1] = 0;
    frame[2] = static_cast<char>(RequestSize);
    frame[3] = 0;
    frame[4] = frame[5] = frame[6] = frame[7] = 0;
    const int handle = rig.Connect(frame, true);
    rig.Round(rig.now);
    REQUIRE(ReplyObject(rig.connections[static_cast<size_t>(handle)].outgoing.data()) ==
            static_cast<uint32_t>(Status::Unknown));
    REQUIRE(rig.signals.empty());
}

TEST_CASE("init control: disable and enable edit /etc/init.disabled and keep its other lines",
          "[init-control]")
{
    Rig rig;
    rig.disabled = "# mine\nsomething\n";
    rig.disabled_exists = true;
    REQUIRE(rig.Change(OpDisable, "dhcp") == Status::Done);
    REQUIRE(rig.disabled == "# mine\nsomething\ndhcp\n");
    REQUIRE_FALSE(rig.temporary_exists);
    REQUIRE(rig.Named("dhcp").boot_disabled);
    REQUIRE(rig.Named("dhcp").running);
    REQUIRE(FindEntry(rig.List(), "dhcp")->flags == 0);
    REQUIRE(rig.Change(OpDisable, "dhcp") == Status::Already);
    REQUIRE(rig.Change(OpEnable, "dhcp") == Status::Done);
    REQUIRE(rig.disabled == "# mine\nsomething\n");
    REQUIRE(rig.Change(OpEnable, "dhcp") == Status::Already);
    REQUIRE(rig.signals.empty());
}

TEST_CASE("init control: a service that init.disabled removed at boot is listed and can be enabled "
          "and started",
          "[init-control]")
{
    Rig rig;
    Service removed = rig.Named("webd");
    REQUIRE(KeepDormant(&rig.table, removed));
    // The boot removed it from the live table.
    for (uint32_t index = 0; index < rig.configuration.service_count; ++index)
    {
        if (&rig.configuration.services[index] == &rig.Named("webd"))
        {
            for (uint32_t next = index + 1; next < rig.configuration.service_count; ++next)
            {
                rig.configuration.services[next - 1] = rig.configuration.services[next];
            }
            --rig.configuration.service_count;
            break;
        }
    }
    rig.disabled = "webd\n";
    rig.disabled_exists = true;
    const std::vector<Entry> entries = rig.List();
    REQUIRE(entries.size() == 6);
    REQUIRE(FindEntry(entries, "webd")->state == State::Disabled);
    REQUIRE(FindEntry(entries, "webd")->flags == 0);
    REQUIRE(rig.Change(OpStop, "webd") == Status::Already);
    REQUIRE(rig.Change(OpDisable, "webd") == Status::Already);
    REQUIRE(rig.Change(OpEnable, "webd") == Status::Done);
    REQUIRE(rig.disabled.empty());
    REQUIRE(rig.table.dormant_count == 0);
    REQUIRE(FindEntry(rig.List(), "webd")->state == State::Stopped);
    REQUIRE(FindEntry(rig.List(), "webd")->flags == FlagEnabledAtBoot);
    REQUIRE(rig.started.empty());
    REQUIRE(rig.Change(OpStart, "webd") == Status::Done);
    REQUIRE(FindEntry(rig.List(), "webd")->state == State::Running);
}

TEST_CASE("init control: only built-in services can be switched at boot", "[init-control]")
{
    Rig rig;
    const std::string file = "respawn /sbin/extra\n";
    const Reporter reporter{nullptr, nullptr, nullptr};
    REQUIRE(AddServiceFile(&rig.configuration, file.data(), file.size(), reporter) ==
            FileResult::Merged);
    REQUIRE(rig.Change(OpDisable, "extra") == Status::NotPermitted);
    REQUIRE(rig.Change(OpEnable, "extra") == Status::NotPermitted);
    REQUIRE_FALSE(rig.disabled_exists);
    REQUIRE(rig.Change(OpStart, "extra") == Status::Done);
}

TEST_CASE("init control: a rewrite that fails at any step leaves the file as it was",
          "[init-control]")
{
    for (int step = 1; step <= 3; ++step)
    {
        Rig rig;
        rig.disabled = "keep\n";
        rig.disabled_exists = true;
        rig.fail_step = step;
        REQUIRE(rig.Change(OpDisable, "dhcp") == Status::Failed);
        REQUIRE(rig.disabled == "keep\n");
        REQUIRE_FALSE(rig.temporary_exists);
        REQUIRE_FALSE(rig.Named("dhcp").boot_disabled);
        REQUIRE(rig.discards == (step == 1 ? 0 : 1));
        rig.fail_step = 0;
        REQUIRE(rig.Change(OpDisable, "dhcp") == Status::Done);
        REQUIRE(rig.disabled == "keep\ndhcp\n");
    }
}

TEST_CASE("init control: a file too large to rewrite is refused", "[init-control]")
{
    Rig rig;
    for (int line = 0; line < 300; ++line)
    {
        rig.disabled += "# a line that keeps the file full\n";
    }
    rig.disabled.resize(2045);
    rig.disabled_exists = true;
    REQUIRE(rig.Change(OpDisable, "dhcp") == Status::Failed);
    REQUIRE(rig.disabled.size() == 2045);
}

TEST_CASE("init control: the edit adds a missing final newline and keeps foreign lines",
          "[init-control]")
{
    char result[64];
    uint64_t length = 0;
    const std::string text = "a\n  b \t\n# c\nb";
    REQUIRE(EditDisabled(text.data(), text.size(), "b", false, result, sizeof(result), &length) ==
            Edit::Done);
    REQUIRE(std::string(result, length) == "a\n# c\n");
    REQUIRE(EditDisabled(text.data(), text.size(), "b", true, result, sizeof(result), &length) ==
            Edit::Done);
    REQUIRE(std::string(result, length) == text + "\n");
    REQUIRE(EditDisabled("", 0, "x", true, result, sizeof(result), &length) == Edit::Done);
    REQUIRE(std::string(result, length) == "x\n");
    REQUIRE(EditDisabled("a\n", 2, "x", true, result, 3, &length) == Edit::NoRoom);
    REQUIRE(EditDisabled("a\n", 2, "x", true, result, 4, &length) == Edit::Done);
}

TEST_CASE("init control: a frame of any wrong size or opcode gets no answer and no action",
          "[init-control]")
{
    Rig rig;
    uint8_t good[RequestSize];
    for (const uint16_t opcode : {OpList, OpStart, OpStop, OpRestart, OpEnable, OpDisable})
    {
        const uint64_t expected = BuildRequest(opcode, "dhcp", good);
        REQUIRE(expected != 0);
        for (uint64_t size = 0; size <= RequestSize + 8; ++size)
        {
            if (size == expected)
            {
                continue;
            }
            std::string frame(size, '\0');
            std::memcpy(frame.data(), good, std::min<uint64_t>(size, expected));
            // Either the bytes are fewer or more than the header says, or the header lies.
            const int handle = rig.Connect(frame, true);
            rig.Round(rig.now);
            rig.Round(rig.now + RequestWaitMilliseconds);
            const Link& connection = rig.connections[static_cast<size_t>(handle)];
            REQUIRE(connection.closed);
            REQUIRE(connection.outgoing.empty());
        }
        for (uint16_t claimed = 0; claimed <= 64; ++claimed)
        {
            if (claimed == expected)
            {
                continue;
            }
            std::string frame(reinterpret_cast<char*>(good), expected);
            frame[2] = static_cast<char>(claimed);
            const int handle = rig.Connect(frame, true);
            rig.Round(rig.now);
            REQUIRE(rig.connections[static_cast<size_t>(handle)].closed);
            REQUIRE(rig.connections[static_cast<size_t>(handle)].outgoing.empty());
        }
    }
    for (uint16_t opcode : {0, 7, 8, 255, 0x100, 0xFFFF})
    {
        std::string frame(RequestSize, '\0');
        std::memcpy(frame.data(), &opcode, sizeof(opcode));
        frame[2] = static_cast<char>(RequestSize);
        const int handle = rig.Connect(frame, true);
        rig.Round(rig.now);
        REQUIRE(rig.connections[static_cast<size_t>(handle)].closed);
        REQUIRE(rig.connections[static_cast<size_t>(handle)].outgoing.empty());
    }
    REQUIRE(rig.signals.empty());
    REQUIRE(rig.started.empty());
    REQUIRE_FALSE(rig.disabled_exists);
}

TEST_CASE("init control: a request that comes in two pieces is answered when whole",
          "[init-control]")
{
    Rig rig;
    uint8_t request[RequestSize];
    BuildRequest(OpStop, "dhcp", request);
    const std::string bytes(reinterpret_cast<char*>(request), RequestSize);
    const int handle = rig.Connect(bytes.substr(0, 5), true);
    rig.Round(rig.now);
    REQUIRE_FALSE(rig.connections[static_cast<size_t>(handle)].closed);
    rig.connections[static_cast<size_t>(handle)].incoming = bytes.substr(5, 10);
    rig.Round(rig.now + 100);
    REQUIRE_FALSE(rig.connections[static_cast<size_t>(handle)].closed);
    rig.connections[static_cast<size_t>(handle)].incoming = bytes.substr(15);
    rig.Round(rig.now + 100);
    REQUIRE(rig.connections[static_cast<size_t>(handle)].closed);
    REQUIRE(ReplyObject(rig.connections[static_cast<size_t>(handle)].outgoing.data()) == 0);
    REQUIRE(rig.signals.size() == 1);
}

TEST_CASE("init control: a connection that sends nothing is closed after 2 s and never waited for",
          "[init-control]")
{
    Rig rig;
    const int silent = rig.Connect("", true);
    rig.Round(5000);
    REQUIRE_FALSE(rig.connections[static_cast<size_t>(silent)].closed);
    // Other requests are answered while it is open.
    REQUIRE(rig.Change(OpStop, "dhcp") == Status::Done);
    rig.Round(5000 + RequestWaitMilliseconds - 1);
    REQUIRE_FALSE(rig.connections[static_cast<size_t>(silent)].closed);
    rig.Round(5000 + RequestWaitMilliseconds);
    REQUIRE(rig.connections[static_cast<size_t>(silent)].closed);
    REQUIRE(rig.connections[static_cast<size_t>(silent)].outgoing.empty());
    REQUIRE(rig.connections[static_cast<size_t>(silent)].most_reads == 1);
}

TEST_CASE("init control: 1000 connections are taken a few at a time, each read once a round",
          "[init-control]")
{
    Rig rig;
    for (int index = 0; index < 1000; ++index)
    {
        rig.Connect("", index % 2 == 0);
    }
    uint64_t time = 10000;
    for (int round = 0; round < 2000 && (!rig.waiting.empty() || rig.open > 0); ++round)
    {
        rig.Round(time);
        time += 200;
        REQUIRE(rig.open <= static_cast<int>(MaximumPending));
    }
    REQUIRE(rig.waiting.empty());
    REQUIRE(rig.open == 0);
    REQUIRE(rig.most_accepts <= static_cast<int>(AcceptsPerRound));
    REQUIRE(rig.most_open <= static_cast<int>(MaximumPending));
    for (const Link& connection : rig.connections)
    {
        REQUIRE(connection.most_reads == 1);
        REQUIRE(connection.closed);
        REQUIRE(connection.outgoing.empty());
    }
    REQUIRE(rig.signals.empty());
    // Then a real one gets through at once.
    REQUIRE(rig.Change(OpStop, "dhcp") == Status::Done);
}

TEST_CASE("init control: the wire helpers agree", "[init-control]")
{
    uint8_t request[RequestSize];
    REQUIRE(BuildRequest(OpList, "x", request) == HeaderSize);
    REQUIRE(BuildRequest(OpStop, "dhcp", request) == RequestSize);
    REQUIRE(std::string(reinterpret_cast<char*>(request) + HeaderSize) == "dhcp");
    REQUIRE(BuildRequest(OpStop, std::string(40, 'n').c_str(), request) == RequestSize);
    REQUIRE(request[RequestSize - 1] == 0);
    REQUIRE(BuildRequest(99, "x", request) == 0);

    uint8_t reply[ReplyCapacity] = {};
    REQUIRE(ReplyTotal(reply, 7) == 0);
    REQUIRE(ReplyTotal(reply, 8) == 0);
    uint8_t header[HeaderSize] = {OpStart, 0, HeaderSize, 0, 3, 0, 0, 0};
    REQUIRE(ReplyTotal(header, HeaderSize) == HeaderSize);
    REQUIRE(ReplyObject(header) == 3);
    Entry entry{};
    REQUIRE_FALSE(DecodeEntry(header, HeaderSize, 0, &entry));
}

TEST_CASE("init config: a service is named by its terminal or its program", "[init-config]")
{
    Configuration configuration{};
    const Reporter reporter{nullptr, nullptr, nullptr};
    AddBuiltIn(&configuration, BuiltIns, sizeof(BuiltIns) - 1, reporter);
    std::vector<std::string> names;
    for (uint32_t index = 0; index < configuration.service_count; ++index)
    {
        char name[NameSize];
        ServiceName(configuration.services[index], name, sizeof(name));
        names.emplace_back(name);
    }
    REQUIRE(names == std::vector<std::string>{"echo", "dhcp", "webd", "guard", "/dev/tty1",
                                              "/dev/tty2"});
    char shortened[4];
    ServiceName(configuration.services[1], shortened, sizeof(shortened));
    REQUIRE(std::string(shortened) == "dhc");
    ServiceName(configuration.services[4], shortened, sizeof(shortened));
    REQUIRE(std::string(shortened) == "/de");
}

namespace
{

// A scripted peer: `steps` are bytes that arrive when the clock reaches their time; a closing step
// is a closed peer. wait advances the clock to the next step or by what was asked, as poll does.
struct Answering
{
    struct Step
    {
        uint64_t at;
        std::string bytes;
        bool close = false;
    };

    std::vector<Step> steps;
    uint64_t clock = 0;
    uint64_t waits = 0;
    bool closed = false;
    std::string pending;

    void Deliver()
    {
        for (auto it = steps.begin(); it != steps.end();)
        {
            if (it->at <= clock)
            {
                if (it->close)
                {
                    closed = true;
                }
                pending += it->bytes;
                it = steps.erase(it);
            }
            else
            {
                ++it;
            }
        }
    }

    ClientIo Io()
    {
        return {this,
                [](void* context, uint8_t* buffer, uint64_t capacity) -> int64_t {
                    auto* peer = static_cast<Answering*>(context);
                    peer->Deliver();
                    if (peer->pending.empty())
                    {
                        return peer->closed ? 0 : -1;
                    }
                    const uint64_t count = std::min<uint64_t>(capacity, peer->pending.size());
                    std::memcpy(buffer, peer->pending.data(), count);
                    peer->pending.erase(0, count);
                    return static_cast<int64_t>(count);
                },
                [](void* context, uint64_t milliseconds) {
                    auto* peer = static_cast<Answering*>(context);
                    // A loop that never ends is a failure of the test, not a hang.
                    if (++peer->waits > 100)
                    {
                        peer->closed = true;
                    }
                    uint64_t until = peer->clock + milliseconds;
                    for (const Step& step : peer->steps)
                    {
                        if (step.at > peer->clock && step.at < until)
                        {
                            until = step.at;
                        }
                    }
                    peer->clock = until;
                },
                [](void* context) { return static_cast<Answering*>(context)->clock; }};
    }
};

std::string DoneReply()
{
    uint8_t reply[HeaderSize] = {OpStart, 0, HeaderSize, 0, 0, 0, 0, 0};
    return {reinterpret_cast<const char*>(reply), sizeof(reply)};
}

} // namespace

TEST_CASE("init control client: an answer in time is taken", "[init-control]")
{
    Answering peer;
    peer.steps = {{1200, DoneReply()}};
    uint8_t reply[ReplyCapacity];
    uint64_t size = 0;
    REQUIRE(ReceiveReply(peer.Io(), reply, &size, ClientTimeoutMilliseconds) == Receive::Answered);
    REQUIRE(size == HeaderSize);
    REQUIRE(ReplyObject(reply) == 0);
    REQUIRE(peer.clock == 1200);
}

TEST_CASE("init control client: no answer is a timeout at the deadline", "[init-control]")
{
    Answering peer;
    uint8_t reply[ReplyCapacity];
    uint64_t size = 0;
    REQUIRE(ReceiveReply(peer.Io(), reply, &size, ClientTimeoutMilliseconds) == Receive::TimedOut);
    REQUIRE(peer.clock == ClientTimeoutMilliseconds);
}

TEST_CASE("init control client: a peer that closes is an error, not a timeout", "[init-control]")
{
    uint8_t reply[ReplyCapacity];
    uint64_t size = 0;
    Answering early;
    early.steps = {{300, "", true}};
    REQUIRE(ReceiveReply(early.Io(), reply, &size, ClientTimeoutMilliseconds) == Receive::Closed);
    REQUIRE(early.clock < ClientTimeoutMilliseconds);
    Answering half;
    half.steps = {{100, DoneReply().substr(0, 3)}, {200, "", true}};
    REQUIRE(ReceiveReply(half.Io(), reply, &size, ClientTimeoutMilliseconds) == Receive::Closed);
}

TEST_CASE("init control client: part of a frame and then silence is a timeout", "[init-control]")
{
    uint8_t reply[ReplyCapacity];
    uint64_t size = 0;
    Answering header;
    header.steps = {{100, DoneReply().substr(0, 5)}};
    REQUIRE(ReceiveReply(header.Io(), reply, &size, ClientTimeoutMilliseconds) ==
            Receive::TimedOut);
    REQUIRE(header.clock == ClientTimeoutMilliseconds);
    // The deadline counts from the start, not from the last byte: a trickle does not extend it.
    Answering trickle;
    for (uint64_t at = 1000; at < 4000; at += 1000)
    {
        trickle.steps.push_back({at, DoneReply().substr(at / 1000 - 1, 1)});
    }
    REQUIRE(ReceiveReply(trickle.Io(), reply, &size, ClientTimeoutMilliseconds) ==
            Receive::TimedOut);
    REQUIRE(trickle.clock == ClientTimeoutMilliseconds);
}

TEST_CASE("init control client: a header no reply has is malformed", "[init-control]")
{
    Answering peer;
    peer.steps = {{0, std::string(HeaderSize, 'x')}};
    uint8_t reply[ReplyCapacity];
    uint64_t size = 0;
    REQUIRE(ReceiveReply(peer.Io(), reply, &size, ClientTimeoutMilliseconds) ==
            Receive::Malformed);
}
