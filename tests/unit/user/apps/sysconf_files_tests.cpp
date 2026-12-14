#include <catch2/catch_test_macros.hpp>

#include "user/sysconf_files.h"

#include <algorithm>
#include <map>
#include <string>
#include <vector>

using namespace FeatherOS::User::Sysconf;

namespace
{

// A directory in memory that records how each file was reached and fails on request.
class FakeFiles final : public Files
{
public:
    ReadResult Read(const char* path, size_t limit, std::string* text) override
    {
        if (fail_read)
        {
            return ReadResult::Failed;
        }
        const auto found = files.find(path);
        if (found == files.end())
        {
            return ReadResult::Missing;
        }
        if (found->second.size() > limit)
        {
            return ReadResult::TooLarge;
        }
        *text = found->second;
        return ReadResult::Done;
    }

    bool WriteNew(const char* path, std::string_view text) override
    {
        writes.emplace_back(path);
        if (fail_write || files.count(path) != 0)
        {
            return false;
        }
        files[path] = std::string(text.substr(0, fail_short ? text.size() / 2 : text.size()));
        return !fail_short;
    }

    bool Rename(const char* from, const char* to) override
    {
        if (fail_rename || files.count(from) == 0)
        {
            return false;
        }
        files[to] = files[from];
        files.erase(from);
        return true;
    }

    void Remove(const char* path) override
    {
        files.erase(path);
    }

    std::map<std::string, std::string> files;
    std::vector<std::string> writes;
    bool fail_read = false;
    bool fail_write = false;
    bool fail_short = false;
    bool fail_rename = false;
};

uint32_t Next(uint32_t* state)
{
    *state = *state * 1664525u + 1013904223u;
    return *state >> 8;
}

size_t Count(const std::string& text, std::string_view line)
{
    size_t found = 0;
    size_t at = 0;
    while (at < text.size())
    {
        const size_t end = text.find('\n', at);
        found += std::string_view(text).substr(at, end - at) == line;
        at = end == std::string::npos ? text.size() : end + 1;
    }
    return found;
}

size_t Lines(const std::string& text)
{
    return static_cast<size_t>(std::count(text.begin(), text.end(), '\n'));
}

} // namespace

TEST_CASE("sysconf T21: autologin keeps the lines it does not own and has one line of its key",
          "[sysconf]")
{
    std::string out;
    REQUIRE(SetAutologin("# session\nscale=200\nautologin=bob\nuser=anna\nautologin=eve\n", "anna",
                         &out) == Edit::Done);
    CHECK(out == "# session\nscale=200\nuser=anna\nautologin=anna\n");
    REQUIRE(SetAutologin(out, "off", &out) == Edit::Done);
    CHECK(out == "# session\nscale=200\nuser=anna\nautologin=off\n");
    REQUIRE(SetAutologin("", "anna", &out) == Edit::Done);
    CHECK(out == "autologin=anna\n");
    REQUIRE(SetAutologin("scale=200", "anna", &out) == Edit::Done);
    CHECK(out == "scale=200\nautologin=anna\n");
}

TEST_CASE("sysconf T21: autologin refuses a value that could add a line or a key", "[sysconf]")
{
    std::string out = "kept";
    for (const char* value : {"", "Anna", "anna\nuser=root", "anna=1", "a b", "-x", "../x"})
    {
        CHECK(SetAutologin("scale=200\n", value, &out) == Edit::Refused);
    }
    CHECK(SetAutologin("", std::string_view("a\0b", 3), &out) == Edit::Refused);
    CHECK(out == "kept");
}

TEST_CASE("sysconf T21: /etc/session stays within 1 KiB and 8 keys", "[sysconf]")
{
    std::string out = "kept";
    CHECK(SetAutologin(std::string(SessionLimit + 1, '#'), "anna", &out) == Edit::TooLarge);
    CHECK(SetAutologin("#" + std::string(SessionLimit - 10, 'x') + "\n", "anna", &out) ==
          Edit::TooLarge);
    std::string eight;
    for (int index = 0; index < 8; ++index)
    {
        eight += "k" + std::to_string(index) + "=1\n";
    }
    CHECK(SetAutologin(eight, "anna", &out) == Edit::TooLarge);
    CHECK(SetAutologin(eight.substr(eight.find('\n') + 1), "anna", &out) == Edit::Done);
    CHECK(out == "k1=1\nk2=1\nk3=1\nk4=1\nk5=1\nk6=1\nk7=1\nautologin=anna\n");
}

TEST_CASE("sysconf T21: dns puts one nameserver first and keeps the other lines", "[sysconf]")
{
    std::string out;
    REQUIRE(SetNameserver("# resolver\nnameserver 10.0.2.3\nsearch lan\nnameserver 8.8.8.8\n"
                          "options timeout:2\nnameserverx y\n",
                          "1.1.1.1", &out) == Edit::Done);
    CHECK(out == "nameserver 1.1.1.1\n# resolver\nsearch lan\noptions timeout:2\nnameserverx y\n");
    REQUIRE(SetNameserver("", "2001:db8::53", &out) == Edit::Done);
    CHECK(out == "nameserver 2001:db8::53\n");
    REQUIRE(SetNameserver("nameserver\tfe80::1\nnameserver\n", "9.9.9.9", &out) == Edit::Done);
    CHECK(out == "nameserver 9.9.9.9\n");
    REQUIRE(SetNameserver("nameserver 10.0.2.3\nsearch lan\nnameserver\tfe80::1\nnameserverx y\n", "",
                          &out) == Edit::Done);
    CHECK(out == "search lan\nnameserverx y\n");
}

TEST_CASE("sysconf T21: dns auto removes every nameserver line, an empty word is refused",
          "[sysconf]")
{
    FakeFiles files;
    files.files[ResolverPath] = "search lan\nnameserver 1.1.1.1\n";
    CHECK(Apply(files, Command::Dns, "auto") == Outcome::Done);
    CHECK(files.files[ResolverPath] == "search lan\n");
    CHECK(Apply(files, Command::Dns, "") == Outcome::BadValue);
    CHECK(files.files[ResolverPath] == "search lan\n");
}

TEST_CASE("sysconf T21: dns refuses what is not one address and bounds the file", "[sysconf]")
{
    std::string out = "kept";
    for (const char* value : {"1.1.1.1\nnameserver 6.6.6.6", "1.1.1.1 ", "1.1", "::g", "1.1.1.1#53",
                              "localhost", "256.1.1.1"})
    {
        CHECK(SetNameserver("", value, &out) == Edit::Refused);
    }
    CHECK(out == "kept");
    CHECK(SetNameserver(std::string(ResolverLimit + 1, '#'), "1.1.1.1", &out) == Edit::TooLarge);
    CHECK(SetNameserver("#" + std::string(ResolverLimit - 10, 'x') + "\n", "1.1.1.1", &out) ==
          Edit::TooLarge);
    CHECK(out == "kept");
}

TEST_CASE("sysconf T21: dhcp off names dhcp once, on takes it out, comments stay", "[sysconf]")
{
    std::string out;
    REQUIRE(SetDhcp("# off at boot\nhttpd\n", false, &out) == Edit::Done);
    CHECK(out == "# off at boot\nhttpd\ndhcp\n");
    REQUIRE(SetDhcp(out, false, &out) == Edit::Done);
    CHECK(Count(out, "dhcp") == 1);
    REQUIRE(SetDhcp("dhcp\r\n  dhcp  \nhttpd\n#dhcp\n", true, &out) == Edit::Done);
    CHECK(out == "httpd\n#dhcp\n");
    REQUIRE(SetDhcp("", true, &out) == Edit::Done);
    CHECK(out.empty());
    CHECK(SetDhcp(std::string(DisabledLimit + 1, 'x'), true, &out) == Edit::TooLarge);
}

TEST_CASE("sysconf T21: a hostile value never adds a line the command does not own", "[sysconf]")
{
    uint32_t state = 11;
    size_t done = 0;
    for (int round = 0; round < 10000; ++round)
    {
        std::string value;
        const uint32_t length = Next(&state) % 24;
        for (uint32_t index = 0; index < length; ++index)
        {
            static const char Alphabet[] = "ab19-_.:\n #=\r\t;";
            value.push_back(Alphabet[Next(&state) % (sizeof(Alphabet) - 1)]);
        }
        std::string session;
        if (SetAutologin("scale=200\n", value, &session) == Edit::Done)
        {
            ++done;
            CHECK(Lines(session) == 2);
            CHECK(session.substr(0, 10) == "scale=200\n");
        }
        std::string resolver;
        if (!value.empty() && SetNameserver("options x\n", value, &resolver) == Edit::Done)
        {
            ++done;
            CHECK(Lines(resolver) == 2);
            CHECK(resolver.substr(resolver.find('\n') + 1) == "options x\n");
        }
    }
    CHECK(done > 0);
}

TEST_CASE("sysconf T21: a file is replaced through a temporary and a rename, never in place",
          "[sysconf]")
{
    FakeFiles files;
    files.files["/etc/session"] = "scale=200\n";
    REQUIRE(Apply(files, Command::Autologin, "anna") == Outcome::Done);
    CHECK(files.files["/etc/session"] == "scale=200\nautologin=anna\n");
    REQUIRE(files.writes.size() == 1);
    CHECK(files.writes[0] == "/etc/session.sysconf");
    CHECK(files.files.count("/etc/session.sysconf") == 0);

    FakeFiles fresh;
    REQUIRE(Apply(fresh, Command::Dns, "9.9.9.9") == Outcome::Done);
    CHECK(fresh.files["/etc/resolv.conf"] == "nameserver 9.9.9.9\n");
    REQUIRE(Apply(fresh, Command::Dhcp, "off") == Outcome::Done);
    CHECK(fresh.files["/etc/init.disabled"] == "dhcp\n");
    CHECK(Apply(fresh, Command::Dhcp, "maybe") == Outcome::BadValue);
    CHECK(Apply(fresh, Command::Dns, "nope") == Outcome::BadValue);
}

TEST_CASE("sysconf T21: a failure at any step leaves the file as it was and no temporary",
          "[sysconf]")
{
    const std::string original = "scale=200\n";
    const auto run = [&](auto configure, Outcome expected)
    {
        FakeFiles files;
        files.files["/etc/session"] = original;
        configure(files);
        files.files["/etc/session.sysconf"] = "stale";
        CHECK(Apply(files, Command::Autologin, "anna") == expected);
        CHECK(files.files["/etc/session"] == original);
        CHECK(files.files.count("/etc/session.sysconf") == 0);
    };
    {
        FakeFiles files;
        files.files["/etc/session"] = original;
        files.fail_read = true;
        CHECK(Apply(files, Command::Autologin, "anna") == Outcome::Unreadable);
        CHECK(files.files["/etc/session"] == original);
        CHECK(files.writes.empty());
    }
    run([](FakeFiles& files) { files.fail_write = true; }, Outcome::NotWritten);
    run([](FakeFiles& files) { files.fail_short = true; }, Outcome::NotWritten);
    run([](FakeFiles& files) { files.fail_rename = true; }, Outcome::NotWritten);

    FakeFiles large;
    large.files["/etc/session"] = std::string(SessionLimit + 1, '#');
    CHECK(Apply(large, Command::Autologin, "anna") == Outcome::TooLarge);
    CHECK(large.files["/etc/session"].size() == SessionLimit + 1);
    CHECK(large.writes.empty());
}

TEST_CASE("sysconf: scale replaces only its own line", "[sysconf]")
{
    FakeFiles files;
    files.files[SessionPath] = "autologin=anna\nscale=200\n";
    CHECK(Apply(files, Command::Scale, "125") == Outcome::Done);
    CHECK(files.files[SessionPath] == "autologin=anna\nscale=125\n");
    CHECK(Apply(files, Command::Scale, "175") == Outcome::BadValue);
    CHECK(Apply(files, Command::Scale, "") == Outcome::BadValue);
    CHECK(files.files[SessionPath] == "autologin=anna\nscale=125\n");
}
