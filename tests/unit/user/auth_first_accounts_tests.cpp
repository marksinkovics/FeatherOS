#include <catch2/catch_test_macros.hpp>

#include "user/auth/account_files.h"
#include "user/auth/first_accounts.h"
#include "user/auth/shadow.h"

#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdlib.h>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

namespace
{

using namespace FeatherOS::User::Auth;

struct Folder
{
    Folder()
    {
        char pattern[] = "/tmp/featheros-accounts-XXXXXX";
        REQUIRE(mkdtemp(pattern) != nullptr);
        path = pattern;
    }
    ~Folder()
    {
        std::error_code error;
        std::filesystem::remove_all(path, error);
    }
    Folder(const Folder&) = delete;
    Folder& operator=(const Folder&) = delete;

    std::string File(const char* name) const
    {
        return path + "/" + name;
    }

    void Put(const char* name, const std::string& text) const
    {
        std::ofstream(File(name)) << text;
    }

    std::string Get(const char* name) const
    {
        std::ifstream file(File(name));
        return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    }

    bool Has(const char* name) const
    {
        return std::filesystem::exists(File(name));
    }

    unsigned Mode(const char* name) const
    {
        struct stat status{};
        REQUIRE(stat(File(name).c_str(), &status) == 0);
        return status.st_mode & 07777;
    }

    std::string path;
};

} // namespace

TEST_CASE("I22: the first accounts are written once, with their modes and version 1", "[auth]")
{
    const Folder etc;
    REQUIRE(CreateFirstAccounts(etc.path.c_str(), geteuid()) == FirstAccounts::Written);
    REQUIRE(etc.Get("passwd") == FirstPasswd);
    REQUIRE(etc.Get("group") == FirstGroup);
    REQUIRE(etc.Get("shadow") == FirstShadow);
    REQUIRE(etc.Get("security-version") == "1\n");
    REQUIRE(etc.Mode("passwd") == 0644);
    REQUIRE(etc.Mode("group") == 0644);
    REQUIRE(etc.Mode("shadow") == 0600);
    REQUIRE(etc.Mode("security-version") == 0644);
    REQUIRE_FALSE(etc.Has("shadow.new"));
    REQUIRE(CreateFirstAccounts(etc.path.c_str(), geteuid()) == FirstAccounts::Present);
}

TEST_CASE("I22: once there is a security-version, nothing missing is made again", "[auth]")
{
    const Folder etc;
    etc.Put("security-version", "2\n");
    REQUIRE(CreateFirstAccounts(etc.path.c_str(), geteuid()) == FirstAccounts::Present);
    REQUIRE_FALSE(etc.Has("passwd"));
    REQUIRE_FALSE(etc.Has("group"));
    REQUIRE_FALSE(etc.Has("shadow"));
    REQUIRE(etc.Get("security-version") == "2\n");
}

TEST_CASE("I22: an account file that is there is never replaced", "[auth]")
{
    const Folder etc;
    etc.Put("shadow", "feather:$fp1$kept\n");
    REQUIRE(CreateFirstAccounts(etc.path.c_str(), geteuid()) == FirstAccounts::Written);
    REQUIRE(etc.Get("shadow") == "feather:$fp1$kept\n");
    REQUIRE(etc.Get("security-version") == "1\n");
}

TEST_CASE("I22: a stored passwd or shadow gets no default file beside it", "[auth]")
{
    const Folder etc;
    SECTION("passwd only: no default shadow")
    {
        etc.Put("passwd", "mark:x:1000:1000::/home/mark:/system/shell\n");
        REQUIRE(CreateFirstAccounts(etc.path.c_str(), geteuid()) == FirstAccounts::Written);
        REQUIRE(etc.Get("passwd") == "mark:x:1000:1000::/home/mark:/system/shell\n");
        REQUIRE_FALSE(std::filesystem::exists(etc.File("shadow")));
        REQUIRE_FALSE(std::filesystem::exists(etc.File("group")));
    }
    SECTION("shadow only: no default passwd")
    {
        etc.Put("shadow", "mark:$fp1$kept\n");
        REQUIRE(CreateFirstAccounts(etc.path.c_str(), geteuid()) == FirstAccounts::Written);
        REQUIRE_FALSE(std::filesystem::exists(etc.File("passwd")));
        REQUIRE_FALSE(std::filesystem::exists(etc.File("group")));
    }
    REQUIRE(etc.Get("security-version") == "1\n");
}

TEST_CASE("T29: two paths in one folder are on one volume, a missing path is on none", "[auth]")
{
    const Folder etc;
    etc.Put("file", "");
    REQUIRE(OnSameVolume(etc.path.c_str(), etc.File("file").c_str()));
    REQUIRE_FALSE(OnSameVolume(etc.path.c_str(), etc.File("none").c_str()));
    REQUIRE_FALSE(OnSameVolume(etc.File("none").c_str(), etc.path.c_str()));
}

TEST_CASE("I22: a link where an account file belongs is replaced, its target untouched", "[auth]")
{
    const Folder etc;
    const Folder home;
    home.Put("planted", "root:\n");
    for (const char* name : {"passwd", "group", "shadow"})
    {
        std::filesystem::create_symlink(home.File("planted"), etc.File(name));
    }
    REQUIRE(CreateFirstAccounts(etc.path.c_str(), geteuid()) == FirstAccounts::Written);
    for (const char* name : {"passwd", "group", "shadow"})
    {
        INFO(name);
        REQUIRE(std::filesystem::is_regular_file(std::filesystem::symlink_status(etc.File(name))));
    }
    REQUIRE(etc.Get("passwd") == FirstPasswd);
    REQUIRE(etc.Get("group") == FirstGroup);
    REQUIRE(etc.Get("shadow") == FirstShadow);
    REQUIRE(home.Get("planted") == "root:\n");
}

TEST_CASE("I22: an account file with another name or another owner is replaced", "[auth]")
{
    const Folder etc;
    const Folder home;
    etc.Put("shadow", "root:\n");
    uid_t owner = geteuid();
    SECTION("a second link")
    {
        std::filesystem::create_hard_link(etc.File("shadow"), home.File("other"));
        REQUIRE(CreateFirstAccounts(etc.path.c_str(), owner) == FirstAccounts::Written);
        REQUIRE(home.Get("other") == "root:\n");
    }
    SECTION("not the owner's")
    {
        // A host test cannot give a file away, so another uid is the one that is trusted.
        ++owner;
        REQUIRE(CreateFirstAccounts(etc.path.c_str(), owner) == FirstAccounts::Written);
    }
    REQUIRE(etc.Get("shadow") == FirstShadow);
    REQUIRE(etc.Mode("shadow") == 0600);
}

TEST_CASE("I22: a planted temporary link is not written through", "[auth]")
{
    const Folder etc;
    const Folder home;
    home.Put("planted", "kept\n");
    for (const char* name : {"passwd.new", "shadow.new", "security-version.new"})
    {
        std::filesystem::create_symlink(home.File("planted"), etc.File(name));
    }
    REQUIRE(CreateFirstAccounts(etc.path.c_str(), geteuid()) == FirstAccounts::Written);
    REQUIRE(home.Get("planted") == "kept\n");
    for (const char* name : {"passwd", "shadow", "security-version"})
    {
        INFO(name);
        REQUIRE(std::filesystem::is_regular_file(std::filesystem::symlink_status(etc.File(name))));
    }
}

TEST_CASE("I22: a directory where an account file belongs goes only when it is empty", "[auth]")
{
    const Folder etc;
    std::filesystem::create_directory(etc.File("passwd"));
    SECTION("empty")
    {
        REQUIRE(CreateFirstAccounts(etc.path.c_str(), geteuid()) == FirstAccounts::Written);
        REQUIRE(etc.Get("passwd") == FirstPasswd);
    }
    SECTION("with an entry, and the other untrusted names still go")
    {
        etc.Put("passwd/entry", "");
        std::filesystem::create_symlink("nowhere", etc.File("shadow"));
        REQUIRE(CreateFirstAccounts(etc.path.c_str(), geteuid()) == FirstAccounts::Failed);
        REQUIRE_FALSE(std::filesystem::is_symlink(etc.File("shadow")));
        REQUIRE_FALSE(etc.Has("security-version"));
    }
}

TEST_CASE("I22: a link is gone even when the accounts cannot be written", "[auth]")
{
    const Folder etc;
    std::filesystem::create_directory(etc.File("passwd.new"));
    std::filesystem::create_symlink("nowhere", etc.File("shadow"));
    REQUIRE(CreateFirstAccounts(etc.path.c_str(), geteuid()) == FirstAccounts::Failed);
    REQUIRE_FALSE(std::filesystem::is_symlink(etc.File("shadow")));
    REQUIRE_FALSE(etc.Has("security-version"));
}

TEST_CASE("I22: first accounts that cannot all be written leave no security-version", "[auth]")
{
    const Folder etc;
    // A directory where the temporary file would go.
    std::filesystem::create_directory(etc.File("group.new"));
    REQUIRE(CreateFirstAccounts(etc.path.c_str(), geteuid()) == FirstAccounts::Failed);
    REQUIRE_FALSE(etc.Has("security-version"));
    REQUIRE_FALSE(etc.Has("shadow"));
    REQUIRE(CreateFirstAccounts((etc.path + "/passwd/below").c_str(), geteuid()) == FirstAccounts::Failed);
}

TEST_CASE("the first accounts parse, and only feather can log in, without a password", "[auth]")
{
    const AccountFile passwd{FirstPasswd, std::string(FirstPasswd).size(), true};
    const AccountFile group{FirstGroup, std::string(FirstGroup).size(), true};
    const AccountFile shadow{FirstShadow, std::string(FirstShadow).size(), true};
    PasswdEntry account;
    for (const char* name : {"root", "_dhcp", "_ntp", "_httpd", "_greeter"})
    {
        INFO(name);
        REQUIRE(Authenticate(passwd, shadow, name, "", 0, &account) == Verdict::Refused);
    }
    for (const char* name : {"_dhcp", "_ntp", "_httpd", "_greeter"})
    {
        INFO(name);
        REQUIRE(FindPasswdByName(passwd.text, passwd.length, name, &account));
        REQUIRE(account.uid == account.gid);
        REQUIRE(account.gid < AdminGroup);
    }
    REQUIRE(Authenticate(passwd, shadow, "feather", "", 0, &account) == Verdict::Accepted);
    REQUIRE(account.uid == FirstPersonId);
    uint32_t groups[SessionGroupLimit];
    REQUIRE(SupplementaryGroups(group, account, groups) == 1);
    REQUIRE(groups[0] == AdminGroup);
}

TEST_CASE("the auth directory is made 0700, also over one with another mode", "[auth]")
{
    const Folder folder;
    const std::string path = folder.File(".auth");
    REQUIRE(MakeAuthDirectory(path.c_str()));
    REQUIRE(folder.Mode(".auth") == 0700);
    REQUIRE(chmod(path.c_str(), 0777) == 0);
    REQUIRE(MakeAuthDirectory(path.c_str()));
    REQUIRE(folder.Mode(".auth") == 0700);
    folder.Put("file", "");
    REQUIRE_FALSE(MakeAuthDirectory(folder.File("file").c_str()));
}

TEST_CASE("an account file is whole only when all of it was read", "[auth]")
{
    const Folder folder;
    static char buffer[AccountFileCapacity];
    REQUIRE_FALSE(ReadAccountFile(folder.File("none").c_str(), buffer, 0).whole);
    folder.Put("short", "root:*\n");
    const AccountFile read = ReadAccountFile(folder.File("short").c_str(), buffer, 0);
    REQUIRE(read.whole);
    REQUIRE(std::string(read.text, read.length) == "root:*\n");
    folder.Put("long", std::string(AccountFileCapacity, 'x'));
    REQUIRE_FALSE(ReadAccountFile(folder.File("long").c_str(), buffer, 0).whole);
}

TEST_CASE("T29: a stop after any step of the first accounts is finished or left safe", "[auth]")
{
    const struct
    {
        const char* name;
        const char* text;
    } steps[] = {{"passwd", FirstPasswd}, {"group", FirstGroup}, {"shadow", FirstShadow}};
    for (size_t done = 0; done <= 3; ++done)
    {
        for (const bool leftover : {false, true})
        {
            INFO("files written: " << done << ", temporary left: " << leftover);
            const Folder etc;
            for (size_t index = 0; index < done; ++index)
            {
                etc.Put(steps[index].name, steps[index].text);
            }
            if (leftover)
            {
                etc.Put("security-version.new", "garbage");
                etc.Put("shadow.new", "root:");
            }
            REQUIRE(CreateFirstAccounts(etc.path.c_str(), geteuid()) == FirstAccounts::Written);
            // A passwd without the version cannot be told from the owner's, so nothing is added
            // to it: a missing shadow means no login, which recovery repairs (I22).
            const size_t expected = done == 0 ? 3 : done;
            for (size_t index = 0; index < 3; ++index)
            {
                INFO(steps[index].name);
                if (index < expected)
                {
                    REQUIRE(etc.Get(steps[index].name) == steps[index].text);
                }
                else
                {
                    REQUIRE_FALSE(std::filesystem::exists(etc.File(steps[index].name)));
                }
            }
            REQUIRE(etc.Get("security-version") == "1\n");
            REQUIRE(CreateFirstAccounts(etc.path.c_str(), geteuid()) == FirstAccounts::Present);
        }
    }
}
