#include <catch2/catch_test_macros.hpp>

#include "user/file_mode.h"

#include <sys/stat.h>

namespace
{

using FeatherOS::User::ParseMode;

constexpr mode_t NoMask = 0;

bool Parsed(const char* text, mode_t current, mode_t expected, mode_t mask = 022,
            bool directory = false)
{
    mode_t result = 07777;
    return ParseMode(text, current, mask, directory, &result) && result == expected;
}

} // namespace

TEST_CASE("octal modes replace every bit")
{
    REQUIRE(Parsed("640", 0777, 0640));
    REQUIRE(Parsed("0", 0777, 0));
    REQUIRE(Parsed("4755", 0644, 04755));
    REQUIRE(Parsed("1777", 0, 01777));
    REQUIRE(Parsed("7777", 0, 07777));
}

TEST_CASE("octal text that is too long or not octal fails")
{
    mode_t result = 0123;
    for (const char* text : {"", "8", "648", "10000", "07777 ", "-1", "+x1", "u"})
    {
        INFO(text);
        REQUIRE_FALSE(ParseMode(text, 0644, 022, false, &result));
        REQUIRE(result == 0123);
    }
}

TEST_CASE("symbolic clauses add, remove and set bits of their classes")
{
    REQUIRE(Parsed("u+x", 0644, 0744));
    REQUIRE(Parsed("g-r", 0644, 0604));
    REQUIRE(Parsed("o=", 0644, 0640));
    REQUIRE(Parsed("u=rx", 0666, 0566));
    REQUIRE(Parsed("go+w", 0644, 0666));
    REQUIRE(Parsed("a-w", 0666, 0444));
    REQUIRE(Parsed("ug=rw,o=r", 0000, 0664));
    REQUIRE(Parsed("a+rwx", 0, 0777));
    REQUIRE(Parsed("u+r+w-r", 0, 0200));
}

TEST_CASE("a clause without who letters leaves out the umask's bits")
{
    REQUIRE(Parsed("+w", 0444, 0644));
    REQUIRE(Parsed("+w", 0444, 0666, NoMask));
    REQUIRE(Parsed("=rwx", 0, 0755));
    REQUIRE(Parsed("-r", 0666, 0266, 044));
    REQUIRE(Parsed("a+w", 0444, 0666));
}

TEST_CASE("a class can copy another's bits")
{
    REQUIRE(Parsed("go=u", 0700, 0777));
    REQUIRE(Parsed("u=g", 0470, 0770));
    REQUIRE(Parsed("o+g", 0640, 0644));
    REQUIRE(Parsed("g=o", 0654, 0644));
}

TEST_CASE("X sets execute only for a directory or an executable file")
{
    REQUIRE(Parsed("a+X", 0644, 0644));
    REQUIRE(Parsed("a+X", 0744, 0755));
    REQUIRE(Parsed("a+X", 0644, 0755, 022, true));
}

TEST_CASE("s and t set the special bits")
{
    REQUIRE(Parsed("u+s", 0755, 04755));
    REQUIRE(Parsed("g+s", 0755, 02755));
    REQUIRE(Parsed("o+s", 0755, 0755));
    REQUIRE(Parsed("a+s", 0755, 06755));
    REQUIRE(Parsed("+s", 0755, 06755));
    REQUIRE(Parsed("+t", 0777, 01777));
    REQUIRE(Parsed("u-s", 06755, 02755));
    REQUIRE(Parsed("a-st", 07777, 0777));
}

TEST_CASE("= clears the special bits of its classes")
{
    REQUIRE(Parsed("u=rwx", 04755, 0755));
    REQUIRE(Parsed("g=rx", 02755, 0755));
    REQUIRE(Parsed("o=rx", 04755, 04755));
    REQUIRE(Parsed("a=rx", 07777, 0555));
    REQUIRE(Parsed("u=rwxs", 0755, 04755));
}

TEST_CASE("symbolic modes keep the bits no clause names")
{
    REQUIRE(Parsed("o+r", 04740, 04744));
    REQUIRE(Parsed("g-x", 01775, 01765));
}

TEST_CASE("an operator naming no bits changes nothing, or only clears with =")
{
    REQUIRE(Parsed("+", 0644, 0644));
    REQUIRE(Parsed("u+", 0644, 0644));
    REQUIRE(Parsed("g=", 0674, 0604));
}

TEST_CASE("malformed symbolic modes fail")
{
    mode_t result = 0123;
    for (const char* text : {"u", "u+q", "x", "u+x,", ",u+x", "u+x,,g+w", "u~x", "ux", "u+x g",
                             "rwx", "u+rwxz", "a=u+x,", "ug", "u+x;"})
    {
        INFO(text);
        REQUIRE_FALSE(ParseMode(text, 0644, 022, false, &result));
        REQUIRE(result == 0123);
    }
}

TEST_CASE("chown's operand holds numeric ids")
{
    uid_t user = 1;
    gid_t group = 1;
    REQUIRE(FeatherOS::User::ParseOwner("1000", &user, &group));
    REQUIRE(user == 1000);
    REQUIRE(group == FeatherOS::User::KeepId);
    REQUIRE(FeatherOS::User::ParseOwner("0:7", &user, &group));
    REQUIRE(user == 0);
    REQUIRE(group == 7);
    REQUIRE(FeatherOS::User::ParseOwner(":42", &user, &group));
    REQUIRE(user == FeatherOS::User::KeepId);
    REQUIRE(group == 42);
}

TEST_CASE("an owner operand that is not numeric fails")
{
    uid_t user = 5;
    gid_t group = 6;
    for (const char* text : {"", ":", "root", "1000:", "1:2:3", "a:1", "1:b", "-1", "4294967295",
                             "1 :2", "99999999999999999999"})
    {
        INFO(text);
        REQUIRE_FALSE(FeatherOS::User::ParseOwner(text, &user, &group));
        REQUIRE(user == 5);
        REQUIRE(group == 6);
    }
}
