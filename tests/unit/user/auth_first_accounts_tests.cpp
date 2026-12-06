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
    REQUIRE(CreateFirstAccounts(etc.path.c_str()) == FirstAccounts::Written);
    REQUIRE(etc.Get("passwd") == FirstPasswd);
    REQUIRE(etc.Get("group") == FirstGroup);
    REQUIRE(etc.Get("shadow") == FirstShadow);
    REQUIRE(etc.Get("security-version") == "1\n");
    REQUIRE(etc.Mode("passwd") == 0644);
    REQUIRE(etc.Mode("group") == 0644);
    REQUIRE(etc.Mode("shadow") == 0600);
    REQUIRE(etc.Mode("security-version") == 0644);
    REQUIRE_FALSE(etc.Has("shadow.new"));
    REQUIRE(CreateFirstAccounts(etc.path.c_str()) == FirstAccounts::Present);
}

TEST_CASE("I22: once there is a security-version, nothing missing is made again", "[auth]")
{
    const Folder etc;
    etc.Put("security-version", "2\n");
    REQUIRE(CreateFirstAccounts(etc.path.c_str()) == FirstAccounts::Present);
    REQUIRE_FALSE(etc.Has("passwd"));
    REQUIRE_FALSE(etc.Has("group"));
    REQUIRE_FALSE(etc.Has("shadow"));
    REQUIRE(etc.Get("security-version") == "2\n");
}

TEST_CASE("I22: an account file that is there is never replaced", "[auth]")
{
    const Folder etc;
    etc.Put("shadow", "feather:$fp1$kept\n");
    REQUIRE(CreateFirstAccounts(etc.path.c_str()) == FirstAccounts::Written);
    REQUIRE(etc.Get("shadow") == "feather:$fp1$kept\n");
    REQUIRE(etc.Get("passwd") == FirstPasswd);
    REQUIRE(etc.Get("security-version") == "1\n");
}

TEST_CASE("I22: first accounts that cannot all be written leave no security-version", "[auth]")
{
    const Folder etc;
    // A directory where the temporary file would go.
    std::filesystem::create_directory(etc.File("group.new"));
    REQUIRE(CreateFirstAccounts(etc.path.c_str()) == FirstAccounts::Failed);
    REQUIRE_FALSE(etc.Has("security-version"));
    REQUIRE_FALSE(etc.Has("shadow"));
    REQUIRE(CreateFirstAccounts((etc.path + "/passwd/below").c_str()) == FirstAccounts::Failed);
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
