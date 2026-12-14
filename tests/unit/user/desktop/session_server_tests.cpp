#include <catch2/catch_test_macros.hpp>

#include "user/desktop/session/session_client.h"
#include "user/desktop/session/session_server.h"

#include <fcntl.h>
#include <signal.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <functional>
#include <map>
#include <random>
#include <string>
#include <thread>
#include <vector>

using namespace FeatherOS::Desktop::Session;
namespace Wire = FeatherOS::Desktop::Wire;
namespace Session = FeatherOS::Desktop::Session;

namespace
{

using Bytes = std::vector<uint8_t>;

class FakeBackend final : public SessionBackend
{
public:
    bool AdmitsUser(uint32_t uid) override
    {
        asked_uid = uid;
        return admits;
    }

    bool admits = true;
    uint32_t asked_uid = 0;

    uint32_t RolesOf(uint64_t process) override
    {
        const auto found = roles.find(process);
        return found == roles.end() ? 0 : found->second;
    }

    SessionReply Launch(const Session::Launch& request, uint32_t asker_roles, int64_t now,
                        const LaunchExtras& extras) override
    {
        notes.push_back(extras.note);
        askers.push_back(extras.asker);
        documents.push_back(extras.documents);
        descriptors.push_back(extras.descriptors);
        launches.push_back(std::string(request.app_id) + (request.flags != 0 ? "+" : ""));
        asker.push_back(asker_roles);
        times.push_back(now);
        SessionReply reply;
        reply.status = launch_status;
        reply.process = 0x1'0000'0007ULL;
        return reply;
    }

    SessionReply EndSession(uint32_t kind, int64_t) override
    {
        ends.push_back(kind);
        SessionReply reply;
        reply.status = 0;
        return reply;
    }

    SessionReply ChangeGrant(const GrantChange& change, uint32_t asker_roles,
                             uint64_t asker) override
    {
        grant_changes.push_back({change.app_id, asker_roles, asker});
        SessionReply reply;
        reply.status = 0;
        return reply;
    }

    struct GrantAsk
    {
        std::string app_id;
        uint32_t roles;
        uint64_t asker;
    };
    std::vector<GrantAsk> grant_changes;

    SessionReply Removable(const Session::Removable& request, const RemovablePeer& peer) override
    {
        removables.push_back(std::string(request.disk) + ":" + std::to_string(request.action));
        peers.push_back(peer);
        SessionReply reply;
        reply.status = static_cast<uint32_t>(LaunchStatus::Failed);
        reply.process = 16;
        reply.disconnect = peer.set_id;
        return reply;
    }

    std::vector<std::string> removables;
    std::vector<RemovablePeer> peers;
    std::map<uint64_t, uint32_t> roles;
    uint32_t launch_status = 0;
    std::vector<std::string> launches;
    std::vector<std::string> notes;
    std::vector<uint64_t> askers;
    std::vector<std::vector<std::string>> documents;
    std::vector<std::vector<int>> descriptors;
    std::vector<uint32_t> asker;
    std::vector<int64_t> times;
    std::vector<uint32_t> ends;
};

Bytes LaunchBytes(const char* id, uint32_t flags = 0, uint32_t documents = 0)
{
    Session::Launch request = {};
    request.flags = flags;
    request.documents = documents;
    std::strncpy(request.app_id, id, SessionAppIdLength - 1);
    Bytes out(MaxFrameSize);
    out.resize(EncodeSession(request, out.data(), out.size()));
    REQUIRE(!out.empty());
    return out;
}

Bytes EndBytes(uint32_t kind)
{
    Session::EndSession request = {};
    request.kind = kind;
    Bytes out(MaxFrameSize);
    out.resize(EncodeSession(request, out.data(), out.size()));
    REQUIRE(!out.empty());
    return out;
}

Bytes RemovableBytes(uint32_t action, const char* disk)
{
    Session::Removable request = {};
    request.action = action;
    std::strncpy(request.disk, disk, RemovableDiskLength);
    Bytes out(MaxFrameSize);
    out.resize(EncodeSession(request, out.data(), out.size()));
    return out;
}

Bytes DocumentBytes(uint32_t index)
{
    LaunchDocument document = {};
    document.index = index;
    std::strcpy(document.name, "/a.txt");
    Bytes out(MaxFrameSize);
    out.resize(EncodeSession(document, out.data(), out.size()));
    REQUIRE(!out.empty());
    return out;
}

// The one Result a connection's reply holds.
bool TakeResult(SessionServer& server, int slot, Result* result)
{
    size_t count = 0;
    const uint8_t* bytes = server.Pending(slot, &count);
    if (count == 0)
    {
        return false;
    }
    SessionDecoder decoder(SessionDirection::Replies);
    decoder.Feed(bytes, count);
    SessionMessage message;
    if (decoder.Next(&message) != Wire::DecodeStatus::Ready)
    {
        return false;
    }
    *result = message.body.result;
    server.Written(slot, count);
    return true;
}

constexpr uint64_t Shell = 500;
constexpr uint64_t Stranger = 700;

} // namespace

TEST_CASE("session.server: a launch is answered once and the connection ends", "[session]")
{
    FakeBackend backend;
    SessionServer server(backend);
    const int slot = server.Open(Stranger, 100);
    REQUIRE(slot >= 0);
    CHECK(server.WantsRead(slot));
    CHECK(!server.WantsWrite(slot));
    const Bytes request = LaunchBytes("files", LaunchNewInstance);
    server.Received(slot, request.data(), request.size(), 120);
    REQUIRE(backend.launches.size() == 1);
    CHECK(backend.launches[0] == "files+");
    CHECK(backend.asker[0] == 0);
    CHECK(backend.times[0] == 120);
    CHECK(!server.WantsRead(slot));
    CHECK(server.WantsWrite(slot));
    CHECK(!server.Finished(slot));
    Result result;
    REQUIRE(TakeResult(server, slot, &result));
    CHECK(result.status == 0);
    CHECK(result.process_low == 7);
    CHECK(result.process_high == 1);
    CHECK(server.Finished(slot));
    server.Close(slot);
    CHECK(server.Count() == 0);
}

TEST_CASE("session.server: a request sent a byte at a time, and the asker's roles", "[session]")
{
    FakeBackend backend;
    backend.roles[Shell] = RoleShell;
    SessionServer server(backend);
    const int slot = server.Open(Shell, 0);
    const Bytes request = LaunchBytes("files");
    for (size_t at = 0; at + 1 < request.size(); ++at)
    {
        server.Received(slot, &request[at], 1, 10);
        CHECK(backend.launches.empty());
        CHECK(server.WantsRead(slot));
    }
    server.Received(slot, &request.back(), 1, 10);
    REQUIRE(backend.launches.size() == 1);
    CHECK(backend.asker[0] == RoleShell);
    CHECK(backend.askers == std::vector<uint64_t>{Shell});
    CHECK(server.NextDeadline() == 10 + SessionReplyMs);
}

TEST_CASE("session.server: the deadline is 2 s from the connection, not from the last byte",
          "[session]")
{
    FakeBackend backend;
    SessionServer server(backend);
    const int slot = server.Open(Stranger, 1000);
    CHECK(server.NextDeadline() == 1000 + SessionRequestMs);
    const Bytes request = LaunchBytes("files");
    server.Received(slot, request.data(), 5, 2900);
    CHECK(server.NextDeadline() == 1000 + SessionRequestMs);
    server.Expire(2999);
    CHECK(!server.Finished(slot));
    server.Expire(3000);
    CHECK(server.Finished(slot));
    CHECK(server.NextDeadline() == -1);
    CHECK(backend.launches.empty());
    server.Received(slot, request.data() + 5, request.size() - 5, 3001);
    CHECK(backend.launches.empty());
    server.Close(slot);
}

TEST_CASE("session.server: a peer that does not read its answer ends in 2 s", "[session]")
{
    FakeBackend backend;
    SessionServer server(backend);
    const int slot = server.Open(Stranger, 0);
    const Bytes request = LaunchBytes("files");
    server.Received(slot, request.data(), request.size(), 1500);
    CHECK(server.NextDeadline() == 1500 + SessionReplyMs);
    server.Expire(3499);
    CHECK(server.WantsWrite(slot));
    server.Expire(3500);
    CHECK(server.Finished(slot));
    CHECK(!server.WantsWrite(slot));
}

TEST_CASE("session.server: an answer taken in pieces", "[session]")
{
    FakeBackend backend;
    SessionServer server(backend);
    const int slot = server.Open(Stranger, 0);
    const Bytes request = LaunchBytes("files");
    server.Received(slot, request.data(), request.size(), 0);
    size_t count = 0;
    const uint8_t* bytes = server.Pending(slot, &count);
    REQUIRE(count == 20);
    const Bytes whole(bytes, bytes + count);
    server.Written(slot, 7);
    bytes = server.Pending(slot, &count);
    REQUIRE(count == 13);
    CHECK(std::memcmp(bytes, whole.data() + 7, 13) == 0);
    CHECK(!server.Finished(slot));
    server.Written(slot, 13);
    CHECK(server.Finished(slot));
    // More than is pending, or after the end: nothing changes.
    server.Written(slot, 5);
    CHECK(server.Finished(slot));
}

TEST_CASE("session.server: EndSession is the Shell's alone", "[session]")
{
    FakeBackend backend;
    backend.roles[Shell] = RoleShell;
    backend.roles[600] = RoleAssistive | RoleSettings;
    SessionServer server(backend);
    for (const uint64_t peer : {Stranger, uint64_t{600}})
    {
        const int slot = server.Open(peer, 0);
        const Bytes request = EndBytes(EndLogOut);
        server.Received(slot, request.data(), request.size(), 0);
        Result result;
        REQUIRE(TakeResult(server, slot, &result));
        CHECK(result.status == static_cast<uint32_t>(LaunchStatus::Refused));
        server.Close(slot);
    }
    CHECK(backend.ends.empty());
    const int slot = server.Open(Shell, 0);
    const Bytes request = EndBytes(EndShutDown);
    server.Received(slot, request.data(), request.size(), 0);
    REQUIRE(backend.ends.size() == 1);
    CHECK(backend.ends[0] == EndShutDown);
    Result result;
    REQUIRE(TakeResult(server, slot, &result));
    CHECK(result.status == 0);
}

TEST_CASE("session.server: the roles are asked again at the request, not kept from the connection",
          "[session]")
{
    FakeBackend backend;
    backend.roles[Shell] = RoleShell;
    SessionServer server(backend);
    const int slot = server.Open(Shell, 0);
    backend.roles.erase(Shell);
    const Bytes request = EndBytes(EndLogOut);
    server.Received(slot, request.data(), request.size(), 0);
    CHECK(backend.ends.empty());
    Result result;
    REQUIRE(TakeResult(server, slot, &result));
    CHECK(result.status == static_cast<uint32_t>(LaunchStatus::Refused));
}

namespace
{

Bytes NoteBytes(const std::string& text)
{
    LaunchNote note = {};
    std::memcpy(note.text, text.data(), std::min(text.size(), sizeof(note.text) - 1));
    Bytes out(MaxFrameSize);
    out.resize(EncodeSession(note, out.data(), out.size()));
    REQUIRE(!out.empty());
    return out;
}

Bytes NamedDocumentBytes(uint32_t index, const std::string& name)
{
    LaunchDocument document = {};
    document.index = index;
    std::memcpy(document.name, name.data(), std::min(name.size(), sizeof(document.name) - 1));
    Bytes out(MaxFrameSize);
    out.resize(EncodeSession(document, out.data(), out.size()));
    REQUIRE(!out.empty());
    return out;
}

bool IsOpenDescriptor(int descriptor)
{
    return fcntl(descriptor, F_GETFD) >= 0;
}

// A descriptor for a test to hand over; the other end is closed here.
int MakeDescriptor()
{
    int ends[2];
    REQUIRE(pipe(ends) == 0);
    close(ends[1]);
    return ends[0];
}

} // namespace

TEST_CASE("session.server: a note is the Shell's alone and is cleaned", "[session][note]")
{
    for (const bool shell : {false, true})
    {
        FakeBackend backend;
        backend.roles[Shell] = RoleShell;
        SessionServer server(backend);
        const int slot = server.Open(shell ? Shell : Stranger, 0);
        Bytes bytes = LaunchBytes("terminal", LaunchHasNote);
        const Bytes note = NoteBytes(std::string("ls\x01 -l\n") + "\xC2\x85" + "done");
        bytes.insert(bytes.end(), note.begin(), note.end());
        server.Received(slot, bytes.data(), bytes.size(), 0);
        if (shell)
        {
            Result result;
            REQUIRE(TakeResult(server, slot, &result));
            REQUIRE(backend.notes.size() == 1);
            CHECK(backend.notes[0] == "ls -ldone");
            CHECK(result.status == 0);
        }
        else
        {
            CHECK(backend.launches.empty());
            CHECK(!server.WantsRead(slot));
            CHECK(!server.WantsWrite(slot));
            CHECK(server.Finished(slot));
        }
    }
}

TEST_CASE("session.server: a note from a peer that may not send one ends the connection at the "
          "Launch, before any descriptor is taken",
          "[session][note][descriptor]")
{
    FakeBackend backend;
    backend.roles[Shell] = RoleShell;
    SessionServer server(backend);
    const int slot = server.Open(Stranger, 0);
    const Bytes launch = LaunchBytes("editor", LaunchHasNote, 1);
    server.Received(slot, launch.data(), launch.size(), 0);
    CHECK(server.Finished(slot));
    CHECK(!server.WantsRead(slot));
    const int document = MakeDescriptor();
    const Bytes note = NoteBytes("x");
    server.Received(slot, note.data(), note.size(), 0);
    const Bytes one = NamedDocumentBytes(0, "/home/a.txt");
    server.Received(slot, one.data(), one.size(), 0, &document, 1);
    CHECK(!IsOpenDescriptor(document));
    CHECK(backend.launches.empty());
    size_t pending = 0;
    CHECK(server.Pending(slot, &pending) == nullptr);
}

TEST_CASE("session.server: a note frame is needed when the flag says so, and only then",
          "[session][note]")
{
    FakeBackend backend;
    backend.roles[Shell] = RoleShell;
    SessionServer server(backend);
    const int missing = server.Open(Shell, 0);
    const Bytes alone = LaunchBytes("terminal", LaunchHasNote);
    server.Received(missing, alone.data(), alone.size(), 0);
    CHECK(backend.launches.empty());
    CHECK(server.WantsRead(missing));
    const int stray = server.Open(Shell, 0);
    Bytes bytes = LaunchBytes("terminal");
    const Bytes note = NoteBytes("x");
    bytes.insert(bytes.end(), note.begin(), note.end());
    server.Received(stray, bytes.data(), bytes.size(), 0);
    REQUIRE(backend.launches.size() == 1);
    CHECK(backend.notes[0].empty());
}

TEST_CASE("session.server: documents come each with a descriptor, in frames of their own",
          "[session][descriptor]")
{
    for (const uint64_t peer : {Shell, Stranger})
    {
        FakeBackend backend;
        backend.roles[Shell] = RoleShell;
        SessionServer server(backend);
        const int slot = server.Open(peer, 0);
        const Bytes launch = LaunchBytes("editor", 0, 2);
        server.Received(slot, launch.data(), launch.size(), 0);
        CHECK(backend.launches.empty());
        const int first = MakeDescriptor();
        const int second = MakeDescriptor();
        const Bytes one = NamedDocumentBytes(0, "/home/a.txt");
        const Bytes two = NamedDocumentBytes(1, "/home/b.txt");
        server.Received(slot, one.data(), one.size(), 0, &first, 1);
        CHECK(backend.launches.empty());
        CHECK(IsOpenDescriptor(first));
        server.Received(slot, two.data(), two.size(), 0, &second, 1);
        REQUIRE(backend.launches.size() == 1);
        CHECK(backend.documents[0] == std::vector<std::string>{"/home/a.txt", "/home/b.txt"});
        CHECK(backend.descriptors[0] == std::vector<int>{first, second});
        CHECK(!IsOpenDescriptor(first));
        CHECK(!IsOpenDescriptor(second));
        Result result;
        REQUIRE(TakeResult(server, slot, &result));
    }
}

TEST_CASE("session.server: a descriptor anywhere else ends the connection and is closed",
          "[session][descriptor]")
{
    const auto run = [](const std::function<void(SessionServer&, int)>& act)
    {
        FakeBackend backend;
        SessionServer server(backend);
        const int slot = server.Open(Stranger, 0);
        act(server, slot);
        CHECK(server.Finished(slot));
        size_t count = 0;
        server.Pending(slot, &count);
        CHECK(count == 0);
        CHECK(backend.launches.empty());
    };
    int stray = MakeDescriptor();
    run(
        [&](SessionServer& server, int slot)
        {
            const Bytes launch = LaunchBytes("editor");
            server.Received(slot, launch.data(), launch.size(), 0, &stray, 1);
        });
    CHECK(!IsOpenDescriptor(stray));
    stray = MakeDescriptor();
    run(
        [&](SessionServer& server, int slot)
        {
            const Bytes launch = LaunchBytes("editor", 0, 1);
            server.Received(slot, launch.data(), launch.size(), 0);
            const Bytes document = NamedDocumentBytes(0, "/home/a");
            server.Received(slot, document.data(), 3, 0);
            server.Received(slot, document.data() + 3, document.size() - 3, 0, &stray, 1);
        });
    CHECK(!IsOpenDescriptor(stray));
    int pair[2] = {MakeDescriptor(), MakeDescriptor()};
    run(
        [&](SessionServer& server, int slot)
        {
            const Bytes launch = LaunchBytes("editor", 0, 1);
            server.Received(slot, launch.data(), launch.size(), 0);
            const Bytes document = NamedDocumentBytes(0, "/home/a");
            server.Received(slot, document.data(), document.size(), 0, pair, 2);
        });
    CHECK(!IsOpenDescriptor(pair[0]));
    CHECK(!IsOpenDescriptor(pair[1]));
    run(
        [&](SessionServer& server, int slot)
        {
            const Bytes launch = LaunchBytes("editor", 0, 1);
            server.Received(slot, launch.data(), launch.size(), 0);
            const Bytes document = NamedDocumentBytes(0, "/home/a");
            server.Received(slot, document.data(), document.size(), 0);
        });
    stray = MakeDescriptor();
    run(
        [&](SessionServer& server, int slot)
        {
            const Bytes launch = LaunchBytes("editor", 0, 1);
            server.Received(slot, launch.data(), launch.size(), 0);
            Bytes document = NamedDocumentBytes(0, "/relative");
            document[12] = 'r';
            server.Received(slot, document.data(), document.size(), 0, &stray, 1);
        });
    CHECK(!IsOpenDescriptor(stray));
}

TEST_CASE("session.server: a connection closed with a descriptor held closes it", "[session][descriptor]")
{
    FakeBackend backend;
    SessionServer server(backend);
    const int slot = server.Open(Stranger, 0);
    const Bytes launch = LaunchBytes("editor", 0, 2);
    server.Received(slot, launch.data(), launch.size(), 0);
    const int held = MakeDescriptor();
    const Bytes one = NamedDocumentBytes(0, "/home/a.txt");
    server.Received(slot, one.data(), one.size(), 0, &held, 1);
    CHECK(IsOpenDescriptor(held));
    server.Close(slot);
    CHECK(!IsOpenDescriptor(held));
}

TEST_CASE("session.server: what is not a request ends the connection without an answer",
          "[session]")
{
    FakeBackend backend;
    SessionServer server(backend);
    const auto fed = [&](const Bytes& bytes)
    {
        const int slot = server.Open(Stranger, 0);
        REQUIRE(slot >= 0);
        server.Received(slot, bytes.data(), bytes.size(), 0);
        const bool finished = server.Finished(slot);
        size_t count = 0;
        server.Pending(slot, &count);
        CHECK(count == 0);
        server.Close(slot);
        return finished;
    };
    CHECK(fed(Bytes(40, 0)));
    CHECK(fed(Bytes(40, 0xFF)));
    CHECK(fed(DocumentBytes(0)));
    Result reply = {};
    Bytes answer(MaxFrameSize);
    answer.resize(EncodeSession(reply, answer.data(), answer.size()));
    CHECK(fed(answer));
    Bytes bad_id = LaunchBytes("files");
    bad_id[16] = '/';
    CHECK(fed(bad_id));
    Bytes bad_flags = LaunchBytes("files");
    bad_flags[8] = 4;
    CHECK(fed(bad_flags));
    Bytes bad_kind = EndBytes(1);
    bad_kind[8] = 4;
    CHECK(fed(bad_kind));
    // More than a request can be before it is whole.
    Bytes long_stream;
    for (int copy = 0; copy < 4; ++copy)
    {
        const Bytes part = DocumentBytes(0);
        long_stream.insert(long_stream.end(), part.begin(), part.end());
    }
    CHECK(fed(long_stream));
    CHECK(backend.launches.empty());
    CHECK(backend.ends.empty());
}

TEST_CASE("session.server: bytes after a whole request are dropped, and it is answered once",
          "[session]")
{
    FakeBackend backend;
    SessionServer server(backend);
    const int slot = server.Open(Stranger, 0);
    Bytes bytes = LaunchBytes("one");
    const Bytes second = LaunchBytes("two");
    bytes.insert(bytes.end(), second.begin(), second.end());
    server.Received(slot, bytes.data(), bytes.size(), 0);
    REQUIRE(backend.launches.size() == 1);
    CHECK(backend.launches[0] == "one");
    server.Received(slot, second.data(), second.size(), 0);
    CHECK(backend.launches.size() == 1);
    size_t count = 0;
    server.Pending(slot, &count);
    CHECK(count == 20);
}

TEST_CASE("session.server: a peer that closes half way ends the connection", "[session]")
{
    FakeBackend backend;
    SessionServer server(backend);
    const int slot = server.Open(Stranger, 0);
    const Bytes request = LaunchBytes("files");
    server.Received(slot, request.data(), 30, 0);
    server.Fail(slot);
    CHECK(server.Finished(slot));
    CHECK(!server.WantsRead(slot));
    server.Received(slot, request.data() + 30, request.size() - 30, 0);
    CHECK(backend.launches.empty());
    server.Close(slot);
    server.Fail(slot);
    server.Fail(-1);
    server.Fail(99);
    CHECK(server.Count() == 0);
}

TEST_CASE("session.server: 16 connections, 2 kept for the Shell", "[session]")
{
    FakeBackend backend;
    backend.roles[Shell] = RoleShell;
    backend.roles[Shell + 1] = RoleShell;
    SessionServer server(backend);
    std::vector<int> slots;
    for (size_t index = 0; index < MaxSessionConnections - ShellReservedConnections; ++index)
    {
        const int slot = server.Open(Stranger + index, 0);
        REQUIRE(slot >= 0);
        slots.push_back(slot);
    }
    // 14 ordinary ones are all there are; a 15th is refused whoever sends it but the Shell.
    CHECK(server.Open(Stranger + 100, 0) < 0);
    CHECK(server.Open(0, 0) < 0);
    const int first = server.Open(Shell, 0);
    const int second = server.Open(Shell + 1, 0);
    CHECK(first >= 0);
    CHECK(second >= 0);
    CHECK(server.Count() == MaxSessionConnections);
    CHECK(server.Open(Shell, 0) < 0);
    // A slot that is freed is a slot again, for either kind.
    server.Close(slots[3]);
    CHECK(server.Open(Stranger + 200, 0) >= 0);
    CHECK(server.Open(Stranger + 201, 0) < 0);
    // The Shell's connections do not count against the ordinary ones.
    server.Close(first);
    server.Close(second);
    CHECK(server.Open(Stranger + 202, 0) < 0);
    CHECK(server.Open(Shell, 0) >= 0);
}

TEST_CASE("session.server: hostile connections that wait cannot starve the Shell for long",
          "[session]")
{
    FakeBackend backend;
    backend.roles[Shell] = RoleShell;
    SessionServer server(backend);
    for (size_t index = 0; index < 40; ++index)
    {
        server.Open(Stranger + index, 0);
    }
    CHECK(server.Count() == MaxSessionConnections - ShellReservedConnections);
    const int slot = server.Open(Shell, 10);
    REQUIRE(slot >= 0);
    const Bytes request = LaunchBytes("files");
    server.Received(slot, request.data(), request.size(), 10);
    CHECK(backend.launches.size() == 1);
    server.Expire(SessionRequestMs);
    // All the hostile ones are finished at 2 s, the Shell's answer has 2 s more.
    size_t finished = 0;
    for (int index = 0; index < static_cast<int>(MaxSessionConnections); ++index)
    {
        finished += server.Finished(index) ? 1 : 0;
    }
    CHECK(finished == MaxSessionConnections - ShellReservedConnections);
    CHECK(!server.Finished(slot));
}

TEST_CASE("session.server: random streams in random pieces never answer more than once or overflow",
          "[session]")
{
    std::mt19937 random(7);
    FakeBackend backend;
    backend.roles[Shell] = RoleShell;
    SessionServer server(backend);
    const std::vector<Bytes> seeds = {LaunchBytes("files"), LaunchBytes("a", 1, 3), EndBytes(2),
                                      DocumentBytes(0)};
    for (int round = 0; round < 20000; ++round)
    {
        Bytes stream = seeds[random() % seeds.size()];
        for (unsigned edit = random() % 4; edit > 0; --edit)
        {
            switch (random() % 3)
            {
            case 0:
                if (!stream.empty())
                {
                    stream[random() % stream.size()] = static_cast<uint8_t>(random());
                }
                break;
            case 1:
                stream.resize(random() % (stream.size() + 1));
                break;
            default:
                stream.insert(stream.end(), static_cast<size_t>(random() % 200),
                              static_cast<uint8_t>(random()));
                break;
            }
        }
        const int slot = server.Open(random() % 2 != 0 ? Shell : Stranger, 0);
        REQUIRE(slot >= 0);
        size_t at = 0;
        while (at < stream.size() && server.WantsRead(slot))
        {
            const size_t piece = std::min<size_t>(1 + random() % 90, stream.size() - at);
            server.Received(slot, stream.data() + at, piece, 5);
            at += piece;
        }
        size_t pending = 0;
        server.Pending(slot, &pending);
        REQUIRE(pending <= 20);
        REQUIRE(server.Count() == 1);
        server.Close(slot);
    }
}

namespace
{

// Runs the server's side of one connection on a socket, as `desktop` does, in a thread.
void Serve(int descriptor, SessionServer* server, int slot)
{
    for (;;)
    {
        uint8_t buffer[64];
        const ssize_t count = recv(descriptor, buffer, sizeof(buffer), 0);
        if (count <= 0)
        {
            server->Fail(slot);
            return;
        }
        server->Received(slot, buffer, static_cast<size_t>(count), 0);
        size_t pending = 0;
        const uint8_t* bytes = server->Pending(slot, &pending);
        if (pending != 0)
        {
            send(descriptor, bytes, pending, 0);
            server->Written(slot, pending);
            return;
        }
        if (server->Finished(slot))
        {
            return;
        }
    }
}

} // namespace

TEST_CASE("session.client: asks over a connected descriptor and reads the answer", "[session]")
{
    FakeBackend backend;
    backend.launch_status = static_cast<uint32_t>(LaunchStatus::AlreadyRunning);
    SessionServer server(backend);
    int pair[2];
    REQUIRE(socketpair(AF_UNIX, SOCK_STREAM, 0, pair) == 0);
    const int slot = server.Open(Stranger, 0);
    std::thread thread(Serve, pair[1], &server, slot);
    Session::Launch request = {};
    std::strcpy(request.app_id, "files");
    Answer answer;
    CHECK(AskOn(pair[0], SessionOp::Launch, &request, sizeof(request), 2000, &answer) ==
          AskError::None);
    CHECK(answer.status == LaunchStatus::AlreadyRunning);
    CHECK(answer.process == 0x1'0000'0007ULL);
    thread.join();
    close(pair[0]);
    close(pair[1]);
    CHECK(backend.launches == std::vector<std::string>{"files"});
}

TEST_CASE("session.client: a server that closes, stays silent or sends garbage", "[session]")
{
    signal(SIGPIPE, SIG_IGN);
    Session::Launch request = {};
    std::strcpy(request.app_id, "files");
    Answer answer;
    {
        int pair[2];
        REQUIRE(socketpair(AF_UNIX, SOCK_STREAM, 0, pair) == 0);
        close(pair[1]);
        CHECK(AskOn(pair[0], SessionOp::Launch, &request, sizeof(request), 500, &answer) ==
              AskError::Failed);
        close(pair[0]);
    }
    {
        int pair[2];
        REQUIRE(socketpair(AF_UNIX, SOCK_STREAM, 0, pair) == 0);
        fcntl(pair[0], F_SETFL, fcntl(pair[0], F_GETFL) | O_NONBLOCK);
        CHECK(AskOn(pair[0], SessionOp::Launch, &request, sizeof(request), 200, &answer) ==
              AskError::TimedOut);
        close(pair[0]);
        close(pair[1]);
    }
    {
        int pair[2];
        REQUIRE(socketpair(AF_UNIX, SOCK_STREAM, 0, pair) == 0);
        const Bytes garbage(40, 0xEE);
        REQUIRE(send(pair[1], garbage.data(), garbage.size(), 0) == 40);
        CHECK(AskOn(pair[0], SessionOp::Launch, &request, sizeof(request), 500, &answer) ==
              AskError::Failed);
        close(pair[0]);
        close(pair[1]);
    }
    // A body that is not a request is refused before anything is sent.
    int pair[2];
    REQUIRE(socketpair(AF_UNIX, SOCK_STREAM, 0, pair) == 0);
    Session::Launch bad = {};
    bad.flags = 4;
    CHECK(AskOn(pair[0], SessionOp::Launch, &bad, sizeof(bad), 100, &answer) == AskError::Failed);
    close(pair[0]);
    close(pair[1]);
}

TEST_CASE("session.client: status words", "[session]")
{
    CHECK(std::string(LaunchStatusText(LaunchStatus::Started)) == "started");
    CHECK(std::string(LaunchStatusText(LaunchStatus::UnknownApp)) == "unknown app");
    CHECK(std::string(LaunchStatusText(LaunchStatus::NoScreen)) == "needs the screen");
    CHECK(std::string(LaunchStatusText(static_cast<LaunchStatus>(99))) == "unknown status");
}

TEST_CASE("session.server: a launch is refused to a user the session is not", "[session]")
{
    FakeBackend backend;
    SessionServer server(backend);
    // The session ended between the connection and the request.
    const int slot = server.Open(Stranger, 100, 1001);
    REQUIRE(slot >= 0);
    backend.admits = false;
    const Bytes request = LaunchBytes("files");
    server.Received(slot, request.data(), request.size(), 120);
    CHECK(backend.asked_uid == 1001);
    CHECK(backend.launches.empty());
    Result result;
    REQUIRE(TakeResult(server, slot, &result));
    CHECK(result.status == static_cast<uint32_t>(LaunchStatus::Refused));
    server.Close(slot);

    backend.admits = true;
    const int unknown = server.Open(Stranger, 200);
    backend.admits = false;
    server.Received(unknown, request.data(), request.size(), 220);
    CHECK(backend.asked_uid == FeatherOS::User::KeepId);
}

TEST_CASE("session.server: a user the session is not holds no connection", "[session]")
{
    FakeBackend backend;
    backend.roles[Shell] = RoleShell;
    SessionServer server(backend);
    backend.admits = false;
    for (int index = 0; index < 20; ++index)
    {
        CHECK(server.Open(Stranger, 0, 1001) < 0);
    }
    CHECK(server.Count() == 0);
    CHECK(server.Open(Stranger, 0) < 0);
    CHECK(server.Open(Stranger, 0, 0) >= 0);
    CHECK(server.Open(Shell, 0, 1001) >= 0);
    backend.admits = true;
    CHECK(server.Open(Stranger, 0, 1000) >= 0);
}

TEST_CASE("session.server: a grant change reaches the backend only from Settings or the portal",
          "[session][grants]")
{
    GrantChange change = {};
    change.kind = 1;
    std::strcpy(change.app_id, "notes");
    std::strcpy(change.path, "/home/mark/A");
    Bytes bytes(MaxFrameSize);
    bytes.resize(EncodeSession(change, bytes.data(), bytes.size()));
    REQUIRE(!bytes.empty());

    FakeBackend backend;
    backend.roles[11] = RoleSettings;
    backend.roles[12] = RolePortal;
    backend.roles[13] = RoleShell;
    SessionServer server(backend);
    for (const uint64_t peer : {uint64_t{11}, uint64_t{12}, uint64_t{13}, Stranger})
    {
        const int slot = server.Open(peer, 100);
        REQUIRE(slot >= 0);
        server.Received(slot, bytes.data(), bytes.size(), 110);
        Result result;
        REQUIRE(TakeResult(server, slot, &result));
        CHECK(result.status ==
              (peer == 11 || peer == 12 ? 0U : static_cast<uint32_t>(LaunchStatus::Refused)));
        server.Close(slot);
    }
    REQUIRE(backend.grant_changes.size() == 2);
    CHECK(backend.grant_changes[0].roles == RoleSettings);
    CHECK(backend.grant_changes[0].asker == 11);
    CHECK(backend.grant_changes[1].roles == RolePortal);
}

TEST_CASE("session.server: a removable request is judged by the credentials taken at accept",
          "[session][removable][t30]")
{
    FakeBackend backend;
    SessionServer server(backend);
    RemovablePeer peer;
    peer.valid = true;
    peer.real_user = 1000;
    peer.rights = FeatherOS::User::RightPower;
    const int slot = server.Open(Stranger, 0, 1000, peer);
    REQUIRE(slot >= 0);
    const Bytes request = RemovableBytes(RemovableMount, "sda1");
    REQUIRE(!request.empty());
    server.Received(slot, request.data(), request.size(), 0);
    REQUIRE(backend.removables == std::vector<std::string>{"sda1:1"});
    CHECK(backend.peers[0].valid);
    CHECK(backend.peers[0].real_user == 1000);
    CHECK(backend.peers[0].rights == FeatherOS::User::RightPower);
    Result result;
    REQUIRE(TakeResult(server, slot, &result));
    CHECK(result.status == static_cast<uint32_t>(LaunchStatus::Failed));
    CHECK(result.process_low == 16);
    server.Close(slot);

    // A set-id start loses the connection with no answer.
    peer.set_id = true;
    const int second = server.Open(Stranger, 0, 1000, peer);
    server.Received(second, request.data(), request.size(), 0);
    CHECK(server.Finished(second));
    CHECK(!server.WantsWrite(second));
    server.Close(second);

    // Without credentials given at Open the backend sees an unattested peer.
    const int third = server.Open(Stranger, 0, 1000);
    server.Received(third, request.data(), request.size(), 0);
    CHECK_FALSE(backend.peers.back().valid);
}

TEST_CASE("session.server: a removable request with a path or a bad action is not one",
          "[session][removable]")
{
    CHECK(RemovableBytes(RemovableMount, "../etc").empty());
    CHECK(RemovableBytes(RemovableMount, "/media/sda1").empty());
    CHECK(RemovableBytes(0, "sda1").empty());
    CHECK(RemovableBytes(RemovableEject + 1, "sda1").empty());
    FakeBackend backend;
    SessionServer server(backend);
    const int slot = server.Open(Stranger, 0);
    Bytes request = RemovableBytes(RemovableUnmount, "sda1");
    // Forged on the wire: the disk becomes a path.
    const size_t at = request.size() - RemovableDiskLength;
    std::memcpy(request.data() + at, "../etc", 7);
    server.Received(slot, request.data(), request.size(), 0);
    CHECK(backend.removables.empty());
    CHECK(server.Finished(slot));
    CHECK(!server.WantsWrite(slot));
}
