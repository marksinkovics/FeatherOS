#include <catch2/catch_test_macros.hpp>

#include "user/auth/shadow.h"
#include "user/desktop/session/greeter_link.h"

#include <algorithm>
#include <cstring>
#include <iterator>
#include <new>
#include <string>
#include <vector>

namespace
{

using namespace FeatherOS::Desktop::Session;
namespace Auth = FeatherOS::User::Auth;
namespace Wire = FeatherOS::Desktop::Wire;

constexpr uint32_t PersonUid = 1000;
constexpr uint32_t CheapIterations = 40;
const uint8_t Salt[Auth::SaltSize] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};

class FakeChannel final : public GreeterChannel
{
public:
    int64_t ReadGreeter(uint8_t* buffer, size_t capacity) override
    {
        if (closed)
        {
            return -1;
        }
        const size_t count = std::min({capacity, inbox.size(), max_read});
        std::memcpy(buffer, inbox.data(), count);
        inbox.erase(inbox.begin(), inbox.begin() + static_cast<std::ptrdiff_t>(count));
        return static_cast<int64_t>(count);
    }

    int64_t WriteGreeter(const uint8_t* bytes, size_t length) override
    {
        if (broken)
        {
            return -1;
        }
        const size_t count = std::min(length, room);
        written.insert(written.end(), bytes, bytes + count);
        room -= count;
        return static_cast<int64_t>(count);
    }

    template <typename Body> void Send(const Body& body)
    {
        uint8_t frame[MaxFrameSize];
        const size_t size = EncodeGreeter(body, frame, sizeof(frame));
        REQUIRE(size != 0);
        inbox.insert(inbox.end(), frame, frame + size);
    }

    void SendReady()
    {
        uint8_t frame[MaxFrameSize];
        const size_t size = EncodeGreeterReady(frame, sizeof(frame));
        REQUIRE(size != 0);
        inbox.insert(inbox.end(), frame, frame + size);
    }

    std::vector<GreeterMessage> Messages()
    {
        GreeterDecoder decoder(GreeterDirection::ToGreeter);
        std::vector<GreeterMessage> out;
        size_t offset = 0;
        while (offset < written.size())
        {
            const size_t used = decoder.Feed(written.data() + offset, written.size() - offset);
            REQUIRE(used != 0);
            offset += used;
            GreeterMessage message;
            while (decoder.Next(&message) == Wire::DecodeStatus::Ready)
            {
                out.push_back(message);
            }
        }
        REQUIRE(!decoder.Failed());
        return out;
    }

    std::vector<uint8_t> inbox;
    std::vector<uint8_t> written;
    size_t max_read = 4096;
    size_t room = 1 << 20;
    bool closed = false;
    bool broken = false;
};

class FakeAccounts final : public AccountSource
{
public:
    FakeAccounts()
    {
        Auth::MakeHash("hunter2", 7, Salt, CheapIterations, hash);
    }

    bool LoadPerson(Person* person, uint32_t uid) override
    {
        ++loads;
        *person = Person{};
        if (!readable)
        {
            return false;
        }
        if (lower_account && (uid == FeatherOS::User::KeepId || uid == PersonUid - 1))
        {
            std::strcpy(person->account.name, "new");
            person->account.uid = PersonUid - 1;
            person->account.gid = PersonUid - 1;
            person->password = PersonPassword::Set;
            Auth::MakeHash("other", 5, Salt, CheapIterations, person->hash);
            return true;
        }
        if (uid != FeatherOS::User::KeepId && uid != PersonUid)
        {
            return false;
        }
        std::strcpy(person->account.name, "mark");
        std::strcpy(person->account.full_name, "Mark");
        person->account.uid = PersonUid;
        person->account.gid = PersonUid;
        person->administrator = true;
        person->password = PersonPassword::Set;
        std::strcpy(person->hash, hash);
        return true;
    }

    char hash[Auth::MaximumHashTextLength + 1] = {};
    bool readable = true;
    bool lower_account = false;
    int loads = 0;
};

GreeterAttempt AttemptOf(uint32_t serial, const std::string& password, uint32_t uid = PersonUid)
{
    GreeterAttempt attempt = {};
    attempt.serial = serial;
    attempt.uid = uid;
    attempt.length = static_cast<uint32_t>(password.size());
    std::memcpy(attempt.password, password.data(), password.size());
    return attempt;
}

struct Rig
{
    Rig() : link(channel, accounts)
    {
        link.Attach();
    }

    // Runs the check to its verdict, one slice per call, as the loop does.
    CheckResult Finish(int64_t* now)
    {
        CheckResult result;
        for (int round = 0; round < 100000 && link.Checking(); ++round)
        {
            if (link.Step([now] { return (*now)++; }, &result))
            {
                return result;
            }
        }
        FAIL("the check did not end");
        return result;
    }

    CheckResult Check(const std::string& password, int64_t now)
    {
        channel.Send(AttemptOf(1, password));
        LinkInput input;
        REQUIRE(link.Next(&input));
        REQUIRE(input.event == LinkEvent::Attempt);
        CheckResult result;
        if (link.BeginCheck(input.uid, now, &result))
        {
            return result;
        }
        return Finish(&now);
    }

    FakeChannel channel;
    FakeAccounts accounts;
    GreeterLink link;
};

} // namespace

TEST_CASE("greeter link reads Ready, Attempt and Power, a byte at a time", "[greeter link]")
{
    Rig rig;
    rig.channel.max_read = 1;
    rig.channel.SendReady();
    rig.channel.Send(AttemptOf(7, "pw"));
    GreeterPower power = {};
    power.kind = 2;
    rig.channel.Send(power);
    LinkInput input;
    REQUIRE(rig.link.Next(&input));
    CHECK(input.event == LinkEvent::Ready);
    REQUIRE(rig.link.Next(&input));
    CHECK(input.event == LinkEvent::Attempt);
    CHECK(input.serial == 7);
    CHECK(input.uid == PersonUid);
    REQUIRE(rig.link.Next(&input));
    CHECK(input.event == LinkEvent::Power);
    CHECK(input.kind == 2);
    CHECK_FALSE(rig.link.Next(&input));
}

TEST_CASE("greeter link: a frame the greeter may not send is a violation", "[greeter link]")
{
    SECTION("a frame that goes to the greeter")
    {
        Rig rig;
        GreeterVerdict verdict = {};
        rig.channel.Send(verdict);
        LinkInput input;
        REQUIRE(rig.link.Next(&input));
        CHECK(input.event == LinkEvent::Violation);
    }
    SECTION("bytes that are no frame")
    {
        Rig rig;
        rig.channel.inbox.assign(32, 0xff);
        LinkInput input;
        REQUIRE(rig.link.Next(&input));
        CHECK(input.event == LinkEvent::Violation);
    }
    SECTION("an unsent backlog past the bound, which a greeter that does not read causes")
    {
        Rig rig;
        rig.channel.room = 0;
        std::vector<uint32_t> persons;
        bool queued = true;
        for (int round = 0; round < 200 && queued; ++round)
        {
            queued = rig.link.Show(GreeterModeLogin, 0, false, 0, 0, &persons);
        }
        CHECK_FALSE(queued);
        LinkInput input;
        REQUIRE(rig.link.Next(&input));
        CHECK(input.event == LinkEvent::Violation);
    }
    SECTION("a closed channel for a write")
    {
        Rig rig;
        std::vector<uint32_t> persons;
        rig.link.Show(GreeterModeLogin, 0, false, 0, 0, &persons);
        rig.channel.broken = true;
        CHECK_FALSE(rig.link.Flush());
    }
}

TEST_CASE("greeter link shows the one person with the mode and the wait", "[greeter link]")
{
    Rig rig;
    std::vector<uint32_t> persons;
    REQUIRE(rig.link.Show(GreeterModeLogin, 0, true, PersonUid, 0, &persons));
    REQUIRE(rig.link.Flush());
    CHECK(persons == std::vector<uint32_t>{PersonUid});
    const auto messages = rig.channel.Messages();
    REQUIRE(messages.size() == 2);
    CHECK(messages[0].op == GreeterOp::Person);
    CHECK(std::string(messages[0].body.person.name) == "mark");
    CHECK((messages[0].body.person.flags & PersonOfSession) != 0);
    CHECK((messages[0].body.person.flags & PersonHasPassword) != 0);
    CHECK(messages[1].op == GreeterOp::Show);
    CHECK(messages[1].body.show.mode == GreeterModeLogin);
    CHECK((messages[1].body.show.flags & ShowSessionExists) != 0);
    CHECK((messages[1].body.show.flags & ShowAccountsUnreadable) == 0);
}

TEST_CASE("greeter link with unreadable accounts shows nobody and says so", "[greeter link]")
{
    Rig rig;
    rig.accounts.readable = false;
    std::vector<uint32_t> persons = {5};
    REQUIRE(rig.link.Show(GreeterModeLogin, 0, false, 0, 0, &persons));
    REQUIRE(rig.link.Flush());
    CHECK(persons.empty());
    const auto messages = rig.channel.Messages();
    REQUIRE(messages.size() == 1);
    CHECK(messages[0].op == GreeterOp::Show);
    CHECK((messages[0].body.show.flags & ShowAccountsUnreadable) != 0);
    CheckResult result;
    CHECK(rig.link.BeginCheck(PersonUid, 0, &result));
    CHECK(result.result == VerdictUnavailable);
}

TEST_CASE("greeter link checks the password in slices, and the right one is Right",
          "[greeter link]")
{
    Rig rig;
    CHECK(rig.Check("hunter2", 0).result == VerdictRight);
    CHECK(rig.Check("hunter3", 10).result == VerdictWrong);
}

TEST_CASE("greeter link: a check is not over in its first slice", "[greeter link]")
{
    Rig rig;
    rig.channel.Send(AttemptOf(1, "hunter2"));
    LinkInput input;
    REQUIRE(rig.link.Next(&input));
    CheckResult result;
    REQUIRE_FALSE(rig.link.BeginCheck(input.uid, 0, &result));
    CHECK(rig.link.Checking());
    rig.link.AbortCheck();
    CHECK_FALSE(rig.link.Checking());
}

TEST_CASE(
    "greeter link: the third wrong password waits, and the greeter's restart does not clear it",
    "[greeter link]")
{
    Rig rig;
    CHECK(rig.Check("a", 0).result == VerdictWrong);
    CHECK(rig.Check("b", 100).result == VerdictWrong);
    const CheckResult third = rig.Check("c", 200);
    CHECK(third.result == VerdictWrong);
    CHECK(third.wait_ms > 0);
    rig.link.Detach();
    rig.link.Attach();
    const CheckResult waiting = rig.Check("hunter2", 300);
    CHECK(waiting.result == VerdictWait);
    CHECK(waiting.wait_ms > 0);
    std::vector<uint32_t> persons;
    REQUIRE(rig.link.Show(GreeterModeLogin, 0, false, 0, 300, &persons));
    rig.link.Flush();
    const auto messages = rig.channel.Messages();
    CHECK(messages.back().body.show.wait_ms > 0);
    CHECK(rig.Check("hunter2", 200 + third.wait_ms + 100).result == VerdictRight);
}

TEST_CASE("greeter link refuses a check for another person or with unreadable accounts",
          "[greeter link]")
{
    Rig rig;
    rig.channel.Send(AttemptOf(1, "hunter2", 0));
    LinkInput input;
    REQUIRE(rig.link.Next(&input));
    CheckResult result;
    REQUIRE(rig.link.BeginCheck(input.uid, 0, &result));
    CHECK(result.result == VerdictUnavailable);
    rig.accounts.readable = false;
    CHECK(rig.Check("hunter2", 10).result == VerdictUnavailable);
}

TEST_CASE("greeter link keeps no password after the check began or the attempt was dropped",
          "[greeter link]")
{
    const std::string password = "correct horse battery";
    FakeChannel channel;
    FakeAccounts accounts;
    alignas(GreeterLink) unsigned char storage[sizeof(GreeterLink)];
    std::memset(storage, 0xaa, sizeof(storage));
    auto* link = new (storage) GreeterLink(channel, accounts);
    const auto holds_password = [&]
    {
        return std::search(std::begin(storage), std::end(storage), password.begin(),
                           password.end()) != std::end(storage);
    };
    link->Attach();
    LinkInput input;
    SECTION("handed to the verifier")
    {
        channel.Send(AttemptOf(1, password));
        REQUIRE(link->Next(&input));
        CHECK(holds_password());
        CheckResult result;
        CHECK_FALSE(link->BeginCheck(input.uid, 0, &result));
        link->AbortCheck();
        CHECK_FALSE(holds_password());
    }
    SECTION("refused")
    {
        channel.Send(AttemptOf(1, password));
        REQUIRE(link->Next(&input));
        link->DropAttempt();
        CHECK_FALSE(holds_password());
    }
    SECTION("the greeter went")
    {
        channel.Send(AttemptOf(1, password));
        REQUIRE(link->Next(&input));
        link->Detach();
        CHECK_FALSE(holds_password());
    }
    link->~GreeterLink();
}

TEST_CASE("greeter link: a locked session unlocks as its user, not as a lower uid added since",
          "[greeter link]")
{
    Rig rig;
    rig.accounts.lower_account = true;
    std::vector<uint32_t> persons;
    REQUIRE(rig.link.Show(GreeterModeLock, 0, true, PersonUid, 0, &persons));
    REQUIRE(rig.link.Flush());
    CHECK(persons == std::vector<uint32_t>{PersonUid});
    const auto messages = rig.channel.Messages();
    REQUIRE(messages.size() == 2);
    CHECK(std::string(messages[0].body.person.name) == "mark");
    CHECK((messages[0].body.person.flags & PersonOfSession) != 0);
    CHECK(rig.Check("hunter2", 0).result == VerdictRight);
    // Without a session the login screen offers the lowest uid again.
    REQUIRE(rig.link.Show(GreeterModeLogin, 0, false, 0, 10, &persons));
    CHECK(persons == std::vector<uint32_t>{PersonUid - 1});
    CHECK(rig.Check("hunter2", 20).result == VerdictUnavailable);
}

TEST_CASE("greeter link: a check that was abandoned counts as a wrong password", "[greeter link]")
{
    Rig rig;
    for (int round = 0; round < 3; ++round)
    {
        rig.channel.Send(AttemptOf(1, "guess"));
        LinkInput input;
        REQUIRE(rig.link.Next(&input));
        CheckResult result;
        REQUIRE_FALSE(rig.link.BeginCheck(input.uid, round * 100, &result));
        if (round == 0)
        {
            rig.link.AbortCheck();
        }
        else
        {
            // The greeter went.
            rig.link.Detach();
            rig.link.Attach();
        }
    }
    const CheckResult waiting = rig.Check("hunter2", 300);
    CHECK(waiting.result == VerdictWait);
    CHECK(waiting.wait_ms > 0);
}

