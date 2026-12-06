#include <catch2/catch_test_macros.hpp>

#include "user/auth/account_files.h"
#include "user/auth/first_accounts.h"
#include "user/auth/new_user.h"

#include <string>
#include <vector>

namespace
{

using namespace FeatherOS::User::Auth;

struct Plan
{
    std::string passwd = FirstPasswd;
    std::string group = FirstGroup;
    std::string shadow = FirstShadow;
    bool shadow_whole = true;

    std::vector<char> passwd_next = std::vector<char>(AccountFileCapacity);
    std::vector<char> group_next = std::vector<char>(AccountFileCapacity);
    std::vector<char> shadow_next = std::vector<char>(AccountFileCapacity);
    NewFiles files{};

    AddUser Add(const NewUser& user)
    {
        files = {passwd_next.data(), group_next.data(), shadow_next.data(), 0, 0, 0, 0};
        return PlanNewUser({passwd.data(), passwd.size(), true}, {group.data(), group.size(), true},
                           {shadow.data(), shadow.size(), shadow_whole}, user, &files);
    }
};

NewUser Named(const char* name)
{
    return {name, "", 0, false};
}

NewUser Numbered(const char* name, uint32_t uid)
{
    return {name, "", uid, true};
}

} // namespace

TEST_CASE("T14: useradd adds a user with a group, no login and the first free number", "[auth]")
{
    Plan plan;
    REQUIRE(plan.Add({"anna", "Anna Example", 0, false}) == AddUser::Done);
    REQUIRE(plan.files.uid == 1001);
    REQUIRE(std::string(plan.files.passwd, plan.files.passwd_length) ==
            plan.passwd + "anna:x:1001:1001:Anna Example:/home/anna:/system/shell\n");
    REQUIRE(std::string(plan.files.group, plan.files.group_length) ==
            plan.group + "anna:x:1001:\n");
    REQUIRE(std::string(plan.files.shadow, plan.files.shadow_length) == plan.shadow + "anna:*\n");

    plan.group += "extra:x:1001:";
    REQUIRE(plan.Add(Named("anna")) == AddUser::Done);
    REQUIRE(plan.files.uid == 1002);
    // A last line without a newline is not joined to the new one.
    REQUIRE(std::string(plan.files.group, plan.files.group_length) ==
            plan.group + "\nanna:x:1002:\n");
    REQUIRE(plan.Add(Numbered("anna", 30)) == AddUser::Done);
    REQUIRE(plan.files.uid == 30);
}

TEST_CASE("T14: useradd refuses names and numbers in use and bad ones", "[auth]")
{
    Plan plan;
    for (const char* name : {"", "Anna", "1st", "a b", "a:b", "abcdefghijklmnopqrstuvwxyz012345"})
    {
        INFO(name);
        REQUIRE(plan.Add(Named(name)) == AddUser::BadName);
    }
    REQUIRE(plan.Add({"anna", "a:b", 0, false}) == AddUser::BadFullName);
    REQUIRE(plan.Add({"anna", "a\nb", 0, false}) == AddUser::BadFullName);
    const std::string long_name(MaximumFullNameLength + 1, 'x');
    REQUIRE(plan.Add({"anna", long_name.c_str(), 0, false}) == AddUser::BadFullName);
    for (const char* name : {"feather", "root", "admin"})
    {
        INFO(name);
        REQUIRE(plan.Add(Named(name)) == AddUser::NameTaken);
    }
    // A line left in shadow alone would give the new user its password.
    plan.shadow += "ghost:\n";
    REQUIRE(plan.Add(Named("ghost")) == AddUser::NameTaken);
    // 0, a user's number, and a number only a group has.
    for (const uint32_t uid : {0u, 1000u, 10u, AdminGroup, 0xffffffffu})
    {
        INFO(uid);
        REQUIRE(plan.Add(Numbered("anna", uid)) == AddUser::IdTaken);
    }
}

TEST_CASE("T14: useradd leaves alone account files it cannot rewrite whole", "[auth]")
{
    Plan unreadable;
    unreadable.shadow_whole = false;
    REQUIRE(unreadable.Add(Named("anna")) == AddUser::BadFiles);

    Plan malformed;
    malformed.passwd += "broken\n";
    REQUIRE(malformed.Add(Named("anna")) == AddUser::BadFiles);

    Plan full;
    full.shadow = std::string(MaximumLines - 1, '\n');
    REQUIRE(full.Add(Named("anna")) == AddUser::Done);
    full.shadow += "\n";
    REQUIRE(full.Add(Named("anna")) == AddUser::BadFiles);
}

TEST_CASE("T14: useradd finishes what a run of its own left without a passwd line", "[auth]")
{
    const std::string line = "anna:x:1001:1001::/home/anna:/system/shell\n";
    // The run stopped after group, or after group and shadow.
    for (const char* in_shadow : {"", "anna:*\n"})
    {
        INFO(in_shadow);
        Plan plan;
        plan.group += "anna:x:1001:\n";
        plan.shadow += in_shadow;
        for (const NewUser& user : {Named("anna"), Numbered("anna", 1001)})
        {
            REQUIRE(plan.Add(user) == AddUser::Done);
            REQUIRE(plan.files.uid == 1001);
            REQUIRE(std::string(plan.files.passwd, plan.files.passwd_length) == plan.passwd + line);
            REQUIRE(std::string(plan.files.group, plan.files.group_length) == plan.group);
            REQUIRE(std::string(plan.files.shadow, plan.files.shadow_length) ==
                    std::string(FirstShadow) + "anna:*\n");
        }
        // Another number is another user.
        REQUIRE(plan.Add(Numbered("anna", 1002)) == AddUser::NameTaken);
    }

    // The line it added may have been the last one a file takes.
    Plan full;
    full.group = std::string(MaximumLines - 1, '\n') + "anna:x:1001:\n";
    full.shadow = std::string(MaximumLines - 1, '\n') + "anna:*\n";
    REQUIRE(full.Add(Named("anna")) == AddUser::Done);
}

TEST_CASE("T14: useradd takes over nothing that it would not have written", "[auth]")
{
    const struct
    {
        const char* group;
        const char* shadow;
    } others[] = {
        {"anna:x:1001:feather\n", ""},
        {"anna:x:1001:\n", "anna:\n"},
        {"anna:x:1001:\n", "anna:*\nanna:*\n"},
        {"anna:x:1001:\nanna:x:1002:\n", ""},
        // Another group or user has the number.
        {"anna:x:1001:\nother:x:1001:\n", ""},
        {"anna:x:1000:\n", ""},
        {"anna:x:0:\n", ""},
        {"", "anna:*\n"},
    };
    for (const auto& other : others)
    {
        INFO(other.group << other.shadow);
        Plan plan;
        plan.group += other.group;
        plan.shadow += other.shadow;
        REQUIRE(plan.Add(Named("anna")) == AddUser::NameTaken);
    }
}

