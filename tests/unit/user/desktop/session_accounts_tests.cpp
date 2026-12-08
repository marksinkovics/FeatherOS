#include <catch2/catch_test_macros.hpp>

#include "user/syscall_abi.h"
#include "user/auth/verifier.h"
#include "user/desktop/session/accounts.h"

#include <cstring>
#include <string>

namespace
{

using namespace FeatherOS::Desktop::Session;
namespace Auth = FeatherOS::User::Auth;

const std::string Hash = "$fp1$1000$" + std::string(32, 'a') + "$" + std::string(64, 'b');

struct Files
{
    std::string passwd = "root:x:0:0:root:/root:/bin/sh\n"
                         "_greeter:x:21:21:greeter:/:\n"
                         "zed:x:1005:1005:Zed:/home/zed:/bin/sh\n"
                         "feather:x:1000:1000:Feather User:/home/feather:/bin/sh\n";
    std::string group = "admin:x:100:feather\n";
    std::string shadow = "root:*\n_greeter:*\nzed:*\nfeather:\n";
    bool passwd_whole = true;
    bool group_whole = true;
    bool shadow_whole = true;

    bool Load(Person* person, uint32_t uid = FeatherOS::User::KeepId) const
    {
        return LoadPerson({passwd.data(), passwd.size(), passwd_whole},
                          {group.data(), group.size(), group_whole},
                          {shadow.data(), shadow.size(), shadow_whole}, person, uid);
    }
};

bool Zero(const Person& person)
{
    return person.account.uid == 0 && person.account.name[0] == '\0' && !person.administrator &&
           person.password == PersonPassword::Unavailable && std::string(person.hash) == "*";
}

Person Loaded(const Files& files)
{
    Person person;
    REQUIRE(files.Load(&person));
    return person;
}

void Refused(const Files& files)
{
    Person person;
    std::memset(&person, 0x55, sizeof(person));
    REQUIRE_FALSE(files.Load(&person));
    REQUIRE(Zero(person));
    Auth::Verifier verifier;
    REQUIRE_FALSE(verifier.Start(person.hash, nullptr, 0));
}

} // namespace

TEST_CASE("the person is the lowest uid from 1000, never root or a service", "[session]")
{
    Files files;
    const Person person = Loaded(files);
    REQUIRE(person.account.uid == 1000);
    REQUIRE(std::string(person.account.name) == "feather");
    REQUIRE(std::string(person.account.full_name) == "Feather User");
    REQUIRE(std::string(person.account.home) == "/home/feather");

    for (int index = 1; index < 12; ++index)
    {
        const std::string number = std::to_string(1000 + index * 10);
        files.passwd += "u" + number + ":x:" + number + ":" + number + "::/:\n";
    }
    REQUIRE(Loaded(files).account.uid == 1000);

    files.passwd = "root:x:0:0:root:/root:/bin/sh\nsvc:x:999:999::/:\n";
    Refused(files);
    files.passwd = "";
    Refused(files);
}

TEST_CASE("an administrator is in admin by member list or primary group", "[session]")
{
    Files files;
    REQUIRE(Loaded(files).administrator);
    files.group = "admin:x:100:zed\n";
    REQUIRE_FALSE(Loaded(files).administrator);
    files.group = "";
    REQUIRE_FALSE(Loaded(files).administrator);
    files.passwd = "feather:x:1000:100::/home/feather:\n";
    REQUIRE(Loaded(files).administrator);
}

TEST_CASE("the person's password field: empty, a hash, a star or no line", "[session]")
{
    Files files;
    Person person = Loaded(files);
    REQUIRE(person.password == PersonPassword::None);
    REQUIRE(std::string(person.hash).empty());

    files.shadow = "feather:" + Hash + "\n";
    person = Loaded(files);
    REQUIRE(person.password == PersonPassword::Set);
    REQUIRE(std::string(person.hash) == Hash);

    for (const char* shadow : {"feather:*\n", "zed:\n", ""})
    {
        files.shadow = shadow;
        person = Loaded(files);
        REQUIRE(person.password == PersonPassword::Unavailable);
        REQUIRE(std::string(person.hash) == "*");
        REQUIRE(std::string(person.account.name) == "feather");
        Auth::Verifier verifier;
        REQUIRE_FALSE(verifier.Start(person.hash, nullptr, 0));
        REQUIRE(verifier.Step(1) == Auth::Verification::Malformed);
    }
}

TEST_CASE("a file that is unreadable, malformed or too long lets nobody in", "[session]")
{
    for (const int which : {0, 1, 2})
    {
        CAPTURE(which);
        Files files;
        (which == 0 ? files.passwd_whole : which == 1 ? files.group_whole : files.shadow_whole) =
            false;
        Refused(files);

        files = Files{};
        std::string& text = which == 0 ? files.passwd : which == 1 ? files.group : files.shadow;
        text += "junk\n";
        Refused(files);
    }
    Files files;
    files.shadow = "feather:$fp1$1$00\n";
    Refused(files);
}

TEST_CASE("64 lines of each file are read and no more", "[session]")
{
    for (const int which : {0, 1, 2})
    {
        CAPTURE(which);
        Files files;
        std::string& text = which == 0 ? files.passwd : which == 1 ? files.group : files.shadow;
        size_t lines = 0;
        for (const char character : text)
        {
            lines += character == '\n' ? 1 : 0;
        }
        // Blank lines count.
        text.append(Auth::MaximumLines - lines, '\n');
        Person person;
        REQUIRE(files.Load(&person));
        text += "\n";
        Refused(files);
    }
}

TEST_CASE("a session identity is a person's whole one or nothing", "[session]")
{
    Files files;
    files.group = "admin:x:100:feather\nfeather:x:1000:\n";
    SessionIdentity identity;
    const auto load = [&files, &identity](uint32_t uid)
    {
        return LoadIdentity({files.passwd.data(), files.passwd.size(), files.passwd_whole},
                            {files.group.data(), files.group.size(), files.group_whole}, uid,
                            &identity);
    };
    REQUIRE(load(1000));
    CHECK(identity.account.uid == 1000);
    CHECK(identity.account.gid == 1000);
    CHECK(std::string(identity.account.home) == "/home/feather");
    REQUIRE(identity.group_count == 1);
    CHECK(identity.groups[0] == 100);

    for (const uint32_t uid : {0U, 21U, 999U, 1234U, FeatherOS::User::KeepId})
    {
        INFO(uid);
        CHECK_FALSE(load(uid));
        CHECK(identity.account.uid == 0);
    }
    files.group_whole = false;
    CHECK_FALSE(load(1000));
    files.group_whole = true;
    files.passwd_whole = false;
    CHECK_FALSE(load(1000));
    files.passwd_whole = true;
    files.passwd = "feather:x:1000:0::/home/feather:\n";
    CHECK_FALSE(load(1000));
}

TEST_CASE("a named uid is that account and not the lowest, and never root or a service",
          "[session]")
{
    Files files;
    files.shadow = "root:*\n_greeter:*\nzed:" + Hash + "\nfeather:\n";
    Person person;
    REQUIRE(files.Load(&person, 1005));
    CHECK(person.account.uid == 1005);
    CHECK(std::string(person.account.name) == "zed");
    CHECK_FALSE(person.administrator);
    CHECK(person.password == PersonPassword::Set);
    CHECK(std::string(person.hash) == Hash);
    for (const uint32_t uid : {0U, 21U, 1001U})
    {
        CHECK_FALSE(files.Load(&person, uid));
        CHECK(Zero(person));
    }
}
