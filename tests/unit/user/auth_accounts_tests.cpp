#include <catch2/catch_test_macros.hpp>

#include "user/auth/accounts.h"

#include <string>

namespace
{

using namespace FeatherOS::User::Auth;

const char Passwd[] = "root:x:0:0:System administrator:/:/system/shell\n"
                      "_dhcp:x:10:10:DHCP client:/:\n"
                      "feather:x:1000:100:Feather User:/home/feather:/system/shell\n";

const char Group[] = "root:x:0:\n"
                     "admin:x:100:feather,alice\n"
                     "feather:x:1000:\n";

} // namespace

TEST_CASE("passwd lines parse into their fields", "[auth]")
{
    PasswdEntry entry;
    REQUIRE(FindPasswdByName(Passwd, sizeof(Passwd) - 1, "feather", &entry));
    REQUIRE(std::string(entry.name) == "feather");
    REQUIRE(entry.uid == 1000);
    REQUIRE(entry.gid == 100);
    REQUIRE(std::string(entry.full_name) == "Feather User");
    REQUIRE(std::string(entry.home) == "/home/feather");
    REQUIRE(std::string(entry.shell) == "/system/shell");
    REQUIRE(FindPasswdById(Passwd, sizeof(Passwd) - 1, 0, &entry));
    REQUIRE(std::string(entry.name) == "root");
    REQUIRE_FALSE(FindPasswdByName(Passwd, sizeof(Passwd) - 1, "nobody", &entry));
    REQUIRE_FALSE(FindPasswdById(Passwd, sizeof(Passwd) - 1, 7, &entry));
}

TEST_CASE("a service account may have no shell", "[auth]")
{
    PasswdEntry entry;
    REQUIRE(FindPasswdById(Passwd, sizeof(Passwd) - 1, 10, &entry));
    REQUIRE(std::string(entry.shell).empty());
}

TEST_CASE("group lines parse and list members", "[auth]")
{
    GroupEntry entry;
    REQUIRE(FindGroupByName(Group, sizeof(Group) - 1, "admin", &entry));
    REQUIRE(entry.gid == 100);
    REQUIRE(HasMember(entry, "feather"));
    REQUIRE(HasMember(entry, "alice"));
    REQUIRE_FALSE(HasMember(entry, "feath"));
    REQUIRE_FALSE(HasMember(entry, "root"));

    char storage[256];
    char* list[8];
    REQUIRE(SplitMembers(entry, storage, sizeof(storage), list, 8) == 2);
    REQUIRE(std::string(list[0]) == "feather");
    REQUIRE(std::string(list[1]) == "alice");
    REQUIRE(SplitMembers(entry, storage, sizeof(storage), list, 1) == -1);
    REQUIRE(SplitMembers(entry, storage, 4, list, 8) == -1);

    REQUIRE(FindGroupById(Group, sizeof(Group) - 1, 1000, &entry));
    REQUIRE(std::string(entry.name) == "feather");
    REQUIRE_FALSE(HasMember(entry, "feather"));
    REQUIRE(SplitMembers(entry, storage, sizeof(storage), list, 8) == 0);
}

TEST_CASE("a service's group is not admin", "[auth]")
{
    REQUIRE(AdminGroup == 100);
    REQUIRE(FirstPersonId == 1000);
    PasswdEntry entry;
    REQUIRE(FindPasswdById(Passwd, sizeof(Passwd) - 1, 10, &entry));
    REQUIRE(entry.gid != AdminGroup);
}

TEST_CASE("names follow [a-z_][a-z0-9_-]{0,30}", "[auth]")
{
    for (const char* good :
         {"a", "_", "_greeter", "feather", "a-b_c9", "abcdefghijklmnopqrstuvwxyz01234"})
    {
        INFO(good);
        REQUIRE(ValidName(good, std::string(good).size()));
    }
    for (const char* bad :
         {"", "A", "1a", "-a", "a b", "a:b", "a.b", "abcdefghijklmnopqrstuvwxyz012345"})
    {
        INFO(bad);
        REQUIRE_FALSE(ValidName(bad, std::string(bad).size()));
    }
}

TEST_CASE("malformed passwd lines are reported and passed over", "[auth]")
{
    const char* bad[] = {
        "root:x:0:0:Root:/\n",
        "root:x:0:0:Root:/:/bin/sh:extra\n",
        "Root:x:0:0:Root:/:/bin/sh\n",
        "root:y:0:0:Root:/:/bin/sh\n",
        "root:x:-1:0:Root:/:/bin/sh\n",
        "root:x:00:0:Root:/:/bin/sh\n",
        "root:x:0:4294967295:Root:/:/\n",
        "root:x:0:4294967296:Root:/:/\n",
        "root:x:0:0:Root:home:/bin/sh\n",
        "root:x:0:0:Root:/:sh\n",
        "root:x:0:0:Ro\x01ot:/:/bin/sh\n",
    };
    for (const char* line : bad)
    {
        const std::string text = std::string(line) + "ok:x:5:5:Ok:/:/bin/sh\n";
        INFO(line);
        const char* cursor = text.data();
        size_t lines = 0;
        PasswdEntry entry;
        REQUIRE(NextPasswd(&cursor, text.data() + text.size(), &lines, &entry) == Next::Malformed);
        REQUIRE(NextPasswd(&cursor, text.data() + text.size(), &lines, &entry) == Next::Entry);
        REQUIRE(std::string(entry.name) == "ok");
        REQUIRE(NextPasswd(&cursor, text.data() + text.size(), &lines, &entry) == Next::End);
        REQUIRE(FindPasswdByName(text.data(), text.size(), "ok", &entry));
    }
}

TEST_CASE("passwd field lengths are bounded", "[auth]")
{
    PasswdEntry entry;
    const auto line = [](size_t full, size_t home, size_t shell) {
        return "u:x:1:1:" + std::string(full, 'n') + ":/" + std::string(home - 1, 'h') + ":/" +
               std::string(shell - 1, 's') + "\n";
    };
    const std::string good = line(MaximumFullNameLength, MaximumHomeLength, MaximumShellLength);
    REQUIRE(FindPasswdByName(good.data(), good.size(), "u", &entry));
    REQUIRE(std::string(entry.full_name).size() == MaximumFullNameLength);
    for (const std::string& bad :
         {line(MaximumFullNameLength + 1, 2, 2), line(1, MaximumHomeLength + 1, 2),
          line(1, 2, MaximumShellLength + 1)})
    {
        REQUIRE_FALSE(FindPasswdByName(bad.data(), bad.size(), "u", &entry));
    }
}

TEST_CASE("a line of 255 bytes is read and one of 256 is malformed", "[auth]")
{
    GroupEntry entry;
    const std::string head = "g:x:5:";
    for (size_t length : {size_t{255}, size_t{256}})
    {
        std::string members;
        while (head.size() + members.size() + 2 <= length)
        {
            members += "a,";
        }
        members += std::string(length - head.size() - members.size(), 'a');
        const std::string text = head + members + "\nz:x:6:\n";
        INFO(length);
        REQUIRE(FindGroupByName(text.data(), text.size(), "g", &entry) == (length == 255));
        REQUIRE(FindGroupByName(text.data(), text.size(), "z", &entry));
    }
}

TEST_CASE("group members must be names", "[auth]")
{
    GroupEntry entry;
    for (const char* bad :
         {"g:x:5:a,,b\n", "g:x:5:,a\n", "g:x:5:a,\n", "g:x:5:A\n", "g:x:5\n", "g:y:5:\n",
          "g:x:5::\n"})
    {
        INFO(bad);
        REQUIRE_FALSE(FindGroupByName(bad, std::string(bad).size(), "g", &entry));
    }
}

TEST_CASE("only the first 64 lines are read", "[auth]")
{
    std::string text;
    for (int index = 0; index < 64; ++index)
    {
        text += "u" + std::to_string(index) + ":x:" + std::to_string(index + 1) + ":1::/:\n";
    }
    PasswdEntry entry;
    REQUIRE(FindPasswdByName(text.data(), text.size(), "u63", &entry));

    const std::string more = text + "late:x:99:1::/:\n";
    REQUIRE_FALSE(FindPasswdByName(more.data(), more.size(), "late", &entry));
    REQUIRE(FindPasswdByName(more.data(), more.size(), "u63", &entry));

    const char* cursor = more.data();
    size_t lines = 0;
    size_t entries = 0;
    Next result = NextPasswd(&cursor, more.data() + more.size(), &lines, &entry);
    for (; result == Next::Entry;
         result = NextPasswd(&cursor, more.data() + more.size(), &lines, &entry))
    {
        ++entries;
    }
    REQUIRE(entries == 64);
    REQUIRE(result == Next::TooMany);

    const std::string blanks = std::string(64, '\n') + "late:x:99:1::/:\n";
    REQUIRE_FALSE(FindPasswdByName(blanks.data(), blanks.size(), "late", &entry));
}

TEST_CASE("no final newline, CRLF and blank lines", "[auth]")
{
    const std::string text = "\nroot:x:0:0::/:\r\n\n\nfeather:x:1000:1000::/home/feather:";
    PasswdEntry entry;
    REQUIRE(FindPasswdByName(text.data(), text.size(), "root", &entry));
    REQUIRE(FindPasswdByName(text.data(), text.size(), "feather", &entry));
    REQUIRE(std::string(entry.shell).empty());
    REQUIRE_FALSE(FindPasswdByName("", 0, "root", &entry));
}
