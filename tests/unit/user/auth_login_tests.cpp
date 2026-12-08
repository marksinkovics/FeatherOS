#include <catch2/catch_test_macros.hpp>

#include "user/auth/login.h"
#include "user/auth/shadow.h"

#include <string>

namespace
{

using namespace FeatherOS::User::Auth;

const uint8_t Salt[SaltSize] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15};

const std::string PasswdText = "root:x:0:0:System administrator:/:/system/shell\n"
                               "_dhcp:x:10:10:DHCP client:/:\n"
                               "feather:x:1000:100:Feather User:/home/feather:/system/shell\n"
                               "nopass:x:1001:1001::/home/nopass:\n"
                               "locked:x:1002:1002::/home/locked:\n"
                               "orphan:x:1003:1003::/home/orphan:\n"
                               "broken:x:1004:1004::/home/broken:\n";

std::string Hash(const char* password)
{
    char hash[MaximumHashTextLength + 1];
    REQUIRE(MakeHash(password, std::string(password).size(), Salt, 10, hash));
    return hash;
}

std::string ShadowText()
{
    // An uid 0 line with a real hash: still no login.
    return "root:" + Hash("rootpw") + "\n_dhcp:*\nfeather:" + Hash("hunter2") +
           "\nnopass:\nlocked:*\nbroken:$fp1$bad\n";
}

AccountFile Whole(const std::string& text)
{
    return {text.data(), text.size(), true};
}

Verdict Try(const char* name, const char* password, PasswdEntry* account)
{
    const std::string shadow = ShadowText();
    return Authenticate(Whole(PasswdText), Whole(shadow), name, password,
                        std::string(password).size(), account);
}

} // namespace

TEST_CASE("login accepts the right password and returns the user's line", "[auth][login]")
{
    PasswdEntry account;
    REQUIRE(Try("feather", "hunter2", &account) == Verdict::Accepted);
    REQUIRE(std::string(account.name) == "feather");
    REQUIRE(account.uid == 1000);
    REQUIRE(account.gid == 100);
    REQUIRE(std::string(account.home) == "/home/feather");
}

TEST_CASE("login refuses a wrong password, an unknown user and a locked one alike", "[auth][login]")
{
    PasswdEntry account{};
    REQUIRE(Try("feather", "hunter3", &account) == Verdict::Refused);
    REQUIRE(Try("feather", "", &account) == Verdict::Refused);
    REQUIRE(Try("nobody", "hunter2", &account) == Verdict::Refused);
    REQUIRE(Try("_dhcp", "", &account) == Verdict::Refused);
    REQUIRE(Try("locked", "", &account) == Verdict::Refused);
    REQUIRE(Try("Feather", "hunter2", &account) == Verdict::Refused);
    REQUIRE(Try("", "", &account) == Verdict::Refused);
    REQUIRE(account.uid == 0);
    REQUIRE(std::string(account.name).empty());
}

TEST_CASE("login never opens a uid 0 session, with the right password or none", "[auth][login]")
{
    PasswdEntry account{};
    REQUIRE(Try("root", "rootpw", &account) == Verdict::Refused);
    REQUIRE(Try("root", "", &account) == Verdict::Refused);

    const std::string empty_root = "root:\n";
    const std::string root_line = "root:x:0:0::/:\n";
    REQUIRE(Authenticate(Whole(root_line), Whole(empty_root), "root", "", 0, &account) ==
            Verdict::Refused);
}

TEST_CASE("an account without a password takes only an empty one", "[auth][login]")
{
    PasswdEntry account;
    REQUIRE(Try("nopass", "", &account) == Verdict::Accepted);
    REQUIRE(account.uid == 1001);
    REQUIRE(Try("nopass", "x", &account) == Verdict::Refused);
}

TEST_CASE("a user without a shadow line cannot log in", "[auth][login]")
{
    PasswdEntry account{};
    REQUIRE(Try("orphan", "", &account) == Verdict::Refused);
}

TEST_CASE("a line with a broken hash is no way in", "[auth][login]")
{
    PasswdEntry account{};
    REQUIRE(Try("broken", "", &account) == Verdict::Refused);
    REQUIRE(Try("broken", "$fp1$bad", &account) == Verdict::Refused);
}

TEST_CASE("login admits nobody when an account file was not read whole", "[auth][login][fails]")
{
    const std::string shadow = ShadowText();
    const AccountFile missing{nullptr, 0, false};
    const AccountFile passwd = Whole(PasswdText);
    const AccountFile good_shadow = Whole(shadow);
    PasswdEntry account{};
    REQUIRE(Authenticate(passwd, good_shadow, "feather", "hunter2", 7, &account) ==
            Verdict::Accepted);
    // The text is there but marked not whole: a read that failed halfway.
    const AccountFile torn_passwd{PasswdText.data(), PasswdText.size(), false};
    const AccountFile torn_shadow{shadow.data(), shadow.size(), false};
    account = {};
    REQUIRE(Authenticate(torn_passwd, good_shadow, "feather", "hunter2", 7, &account) ==
            Verdict::Unreadable);
    REQUIRE(Authenticate(passwd, torn_shadow, "feather", "hunter2", 7, &account) ==
            Verdict::Unreadable);
    REQUIRE(Authenticate(missing, missing, "feather", "hunter2", 7, &account) ==
            Verdict::Unreadable);
    REQUIRE(Authenticate(missing, missing, "root", "", 0, &account) == Verdict::Unreadable);
    REQUIRE(Authenticate(missing, missing, "feather", "", 0, &account) == Verdict::Unreadable);
    REQUIRE(account.uid == 0);
    REQUIRE(std::string(account.name).empty());
}

TEST_CASE("login admits nobody from files with no usable line", "[auth][login][fails]")
{
    PasswdEntry account{};
    const std::string empty;
    REQUIRE(Authenticate(Whole(empty), Whole(empty), "feather", "", 0, &account) ==
            Verdict::Refused);
    REQUIRE(Authenticate(Whole(empty), Whole(empty), "root", "", 0, &account) == Verdict::Refused);
    const std::string garbage = "not a line\n::::\n";
    REQUIRE(Authenticate(Whole(garbage), Whole(garbage), "root", "", 0, &account) ==
            Verdict::Refused);
}

TEST_CASE("supplementary groups are the other groups that list the user", "[auth][login]")
{
    PasswdEntry account;
    REQUIRE(Try("feather", "hunter2", &account) == Verdict::Accepted);
    const std::string group = "root:x:0:\nadmin:x:100:feather,alice\nfeather:x:1000:feather\n"
                              "staff:x:200:alice,feather\nmedia:x:300:bob\ndup:x:200:feather\n";
    uint32_t groups[SessionGroupLimit];
    // 100 is the primary group, so only the others count, and 200 once.
    REQUIRE(SupplementaryGroups(Whole(group), account, groups) == 2);
    REQUIRE(groups[0] == 1000);
    REQUIRE(groups[1] == 200);
}

TEST_CASE("supplementary groups stop at the kernel's limit and need a whole file", "[auth][login]")
{
    PasswdEntry account{};
    std::string("feather").copy(account.name, sizeof(account.name) - 1);
    account.gid = 5000;
    std::string group;
    for (int index = 1; index <= 6; ++index)
    {
        group += "g" + std::to_string(index) + ":x:" + std::to_string(index) + ":feather\n";
    }
    uint32_t groups[SessionGroupLimit];
    REQUIRE(SupplementaryGroups(Whole(group), account, groups) == SessionGroupLimit);
    REQUIRE(groups[3] == 4);
    const AccountFile torn{group.data(), group.size(), false};
    REQUIRE(SupplementaryGroups(torn, account, groups) == 0);
}

TEST_CASE("a second uid 0 name is refused whatever its hash", "[auth][login]")
{
    const std::string passwd = "toor:x:0:0::/:\nroot2:x:0:0::/:\n";
    const std::string shadow = "toor:\nroot2:" + Hash("pw") + "\n";
    PasswdEntry account{};
    REQUIRE(Authenticate(Whole(passwd), Whole(shadow), "toor", "", 0, &account) ==
            Verdict::Refused);
    REQUIRE(Authenticate(Whole(passwd), Whole(shadow), "root2", "pw", 2, &account) ==
            Verdict::Refused);
    REQUIRE(account.uid == 0);
    REQUIRE(std::string(account.name).empty());
}

TEST_CASE("the first line for a user decides, as getpwnam does", "[auth][login]")
{
    PasswdEntry account{};
    const std::string first = Hash("first");
    const std::string second = Hash("second");

    const std::string shadow_twice = "feather:" + first + "\nfeather:" + second + "\n";
    const std::string passwd = "feather:x:1000:100::/home/feather:\n";
    REQUIRE(Authenticate(Whole(passwd), Whole(shadow_twice), "feather", "first", 5, &account) ==
            Verdict::Accepted);
    REQUIRE(Authenticate(Whole(passwd), Whole(shadow_twice), "feather", "second", 6, &account) ==
            Verdict::Refused);

    const std::string root_second = "feather:x:1000:100::/home/feather:\nfeather:x:0:0::/:\n";
    REQUIRE(Authenticate(Whole(root_second), Whole(shadow_twice), "feather", "first", 5,
                         &account) == Verdict::Accepted);
    REQUIRE(account.uid == 1000);

    const std::string root_first = "feather:x:0:0::/:\nfeather:x:1000:100::/home/feather:\n";
    account = {};
    REQUIRE(Authenticate(Whole(root_first), Whole(shadow_twice), "feather", "first", 5,
                         &account) == Verdict::Refused);
    REQUIRE(account.uid == 0);
}

TEST_CASE("a name that is not a name finds no user", "[auth][login]")
{
    PasswdEntry account{};
    const char* const names[] = {"feather:x", "feather\n", "feather\nnopass", ":", "a:b:c",
                                 " feather", "feather ", "FEATHER", "-feather"};
    for (const char* name : names)
    {
        INFO(name);
        REQUIRE(Try(name, "hunter2", &account) == Verdict::Refused);
        REQUIRE(Try(name, "", &account) == Verdict::Refused);
    }
    REQUIRE(account.uid == 0);
}

TEST_CASE("a name past the limit finds no user", "[auth][login]")
{
    PasswdEntry account{};
    REQUIRE(Try(std::string(MaximumNameLength + 1, 'a').c_str(), "x", &account) ==
            Verdict::Refused);
    REQUIRE(Try(std::string(MaximumPasswordLength, 'a').c_str(), "x", &account) ==
            Verdict::Refused);

    const std::string longest(MaximumNameLength, 'a');
    const std::string passwd = longest + ":x:1005:1005::/home/a:\n";
    const std::string shadow = longest + ":\n";
    REQUIRE(Authenticate(Whole(passwd), Whole(shadow), longest.c_str(), "", 0, &account) ==
            Verdict::Accepted);
}

TEST_CASE("only an accepted login starts a session; every failure asks again", "[auth][login][fails]")
{
    REQUIRE(Decide(Verdict::Accepted) == Step::Start);
    REQUIRE(Decide(Verdict::Refused) == Step::AskAgain);
    REQUIRE(Decide(Verdict::Unreadable) == Step::AskAgainUnreadable);

    const std::string shadow = ShadowText();
    const AccountFile missing{nullptr, 0, false};
    PasswdEntry account{};
    const Verdict unread = Authenticate(missing, missing, "feather", "", 0, &account);
    REQUIRE(Decide(unread) != Step::Start);
    const AccountFile passwd = Whole(PasswdText);
    const AccountFile stored = Whole(shadow);
    REQUIRE(Decide(Authenticate(passwd, stored, "root", "rootpw", 6, &account)) != Step::Start);
    REQUIRE(Decide(Authenticate(passwd, stored, "feather", "wrong", 5, &account)) != Step::Start);
    REQUIRE(Decide(Authenticate(passwd, stored, "feather", "hunter2", 7, &account)) == Step::Start);
}
