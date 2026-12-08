#include <catch2/catch_test_macros.hpp>

#include "user/auth/first_accounts.h"
#include "user/auth/login.h"
#include "user/auth/shadow.h"

#include <fstream>
#include <iterator>
#include <set>
#include <string>

#ifdef FEATHEROS_DISK_ACCOUNTS

namespace
{

using namespace FeatherOS::User::Auth;

std::string Read(const char* name, const char* directory = FEATHEROS_DISK_ACCOUNTS)
{
    std::ifstream file(std::string(directory) + "/" + name, std::ios::binary);
    REQUIRE(file.good());
    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

AccountFile Whole(const std::string& text)
{
    return {text.data(), text.size(), true};
}

} // namespace

TEST_CASE("the test disk's account files parse and agree", "[auth][test-disk]")
{
    const std::string passwd = Read("passwd");
    const std::string group = Read("group");
    const std::string shadow = Read("shadow");

    std::set<std::string> names;
    std::set<uint32_t> ids;
    const char* cursor = passwd.data();
    size_t lines = 0;
    PasswdEntry entry;
    Next next;
    while ((next = NextPasswd(&cursor, passwd.data() + passwd.size(), &lines, &entry)) ==
           Next::Entry)
    {
        REQUIRE(names.insert(entry.name).second);
        REQUIRE(ids.insert(entry.uid).second);
        GroupEntry owner;
        REQUIRE(FindGroupById(group.data(), group.size(), entry.gid, &owner));
        ShadowEntry stored;
        REQUIRE(FindShadowByName(shadow.data(), shadow.size(), entry.name, &stored));
        REQUIRE(CheckPassword(stored.hash, "", 0) != Check::Malformed);
    }
    REQUIRE(next == Next::End);
    REQUIRE(names.count("root") == 1);

    const char* shadow_cursor = shadow.data();
    size_t shadow_lines = 0;
    ShadowEntry line;
    size_t shadow_count = 0;
    while ((next = NextShadow(&shadow_cursor, shadow.data() + shadow.size(), &shadow_lines,
                              &line)) == Next::Entry)
    {
        REQUIRE(names.count(line.name) == 1);
        ++shadow_count;
    }
    REQUIRE(next == Next::End);
    REQUIRE(shadow_count == names.size());

    const char* group_cursor = group.data();
    size_t group_lines = 0;
    GroupEntry group_entry;
    while ((next = NextGroup(&group_cursor, group.data() + group.size(), &group_lines,
                             &group_entry)) == Next::Entry)
    {
    }
    REQUIRE(next == Next::End);
}

TEST_CASE("the test disk's feather logs in and root does not", "[auth][test-disk]")
{
    const std::string passwd = Read("passwd");
    const std::string group = Read("group");
    const std::string shadow = Read("shadow");

    PasswdEntry account{};
    REQUIRE(Authenticate(Whole(passwd), Whole(shadow), "feather", "feather", 7, &account) ==
            Verdict::Accepted);
    REQUIRE(account.uid == 1000);
    REQUIRE(account.gid == 1000);
    REQUIRE(std::string(account.home) == "/home/feather");
    uint32_t groups[SessionGroupLimit];
    REQUIRE(SupplementaryGroups(Whole(group), account, groups) == 1);
    REQUIRE(groups[0] == AdminGroup);

    REQUIRE(Authenticate(Whole(passwd), Whole(shadow), "feather", "Feather", 7, &account) ==
            Verdict::Refused);
    for (const char* name : {"root", "_dhcp", "_ntp", "_httpd", "_greeter"})
    {
        REQUIRE(Authenticate(Whole(passwd), Whole(shadow), name, "", 0, &account) ==
                Verdict::Refused);
    }
}

TEST_CASE("the test disk's users and groups are the ones init first writes", "[auth][test-disk]")
{
    REQUIRE(Read("passwd") == FirstPasswd);
    REQUIRE(Read("group") == FirstGroup);
}

TEST_CASE("the test disk is set up and past the migration", "[auth][test-disk]")
{
    REQUIRE(Read("security-version") == "2\n");
}


TEST_CASE("the login smoke's second uid 0 account is refused by the uid rule alone",
          "[auth][test-disk]")
{
    const std::string passwd = Read("passwd", FEATHEROS_DISK_ACCOUNTS_SECOND_ROOT);
    const std::string shadow = Read("shadow", FEATHEROS_DISK_ACCOUNTS_SECOND_ROOT);
    ShadowEntry stored;
    REQUIRE(FindShadowByName(shadow.data(), shadow.size(), "toor", &stored));
    REQUIRE(std::string(stored.hash).empty());
    PasswdEntry found;
    REQUIRE(FindPasswdByName(passwd.data(), passwd.size(), "toor", &found));
    REQUIRE(found.uid == 0);

    PasswdEntry account{};
    REQUIRE(Authenticate(Whole(passwd), Whole(shadow), "toor", "", 0, &account) ==
            Verdict::Refused);
    REQUIRE(Authenticate(Whole(passwd), Whole(shadow), "feather", "feather", 7, &account) ==
            Verdict::Accepted);
}

#endif
