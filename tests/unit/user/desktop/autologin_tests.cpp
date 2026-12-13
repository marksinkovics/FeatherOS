#include "user/desktop/session/autologin.h"
#include "user/desktop/session/session_config.h"
#include "user/sysconf_files.h"

#include <catch2/catch_test_macros.hpp>

#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <string>

namespace S = FeatherOS::Desktop::Session;
namespace Sysconf = FeatherOS::User::Sysconf;

namespace
{

using S::AutologinKey;
using S::AutologinNote;
using S::StartupLogin;

S::AutologinSetting Parse(const std::string& text)
{
    return S::ParseAutologin(text);
}

bool Is(const S::AutologinSetting& setting, AutologinKey key, const char* name = "")
{
    return setting.key == key && strcmp(setting.name, name) == 0;
}

S::AutologinSetting Setting(AutologinKey key, const char* name = "")
{
    S::AutologinSetting setting;
    setting.key = key;
    strcpy(setting.name, name);
    return setting;
}

S::Person PersonWith(const char* name, S::PersonPassword password)
{
    S::Person person = {};
    strcpy(person.account.name, name);
    person.account.uid = 1000;
    person.password = password;
    return person;
}

class TempDirectory
{
public:
    TempDirectory()
    {
        char pattern[] = "/tmp/autologin-XXXXXX";
        REQUIRE(mkdtemp(pattern) != nullptr);
        path = pattern;
        REQUIRE(chmod(path.c_str(), 0700) == 0);
    }
    ~TempDirectory()
    {
        const std::string command = "rm -rf " + path;
        REQUIRE(system(command.c_str()) == 0);
    }
    TempDirectory(const TempDirectory&) = delete;
    TempDirectory& operator=(const TempDirectory&) = delete;

    std::string path;
};

} // namespace

TEST_CASE("autologin T1: the key, its values and what it ignores", "[autologin]")
{
    CHECK(Is(Parse(""), AutologinKey::Absent));
    CHECK(Is(Parse("scale=200\nkeymap=de\nuser=anna\n"), AutologinKey::Absent));
    CHECK(Is(Parse("autologin=off\n"), AutologinKey::Off));
    CHECK(Is(Parse("autologin=anna\n"), AutologinKey::Name, "anna"));
    CHECK(Is(Parse("autologin=anna"), AutologinKey::Name, "anna"));
    CHECK(Is(Parse("scale=200\nautologin=anna\nkeymap=de\nuser=eve\n"), AutologinKey::Name, "anna"));
    CHECK(Is(Parse("autologin=a_b-1\n"), AutologinKey::Name, "a_b-1"));
    CHECK(Is(Parse("autologin=" + std::string(31, 'a')), AutologinKey::Name,
             std::string(31, 'a').c_str()));
}

TEST_CASE("autologin T1: a malformed value is not a name", "[autologin]")
{
    for (const char* text : {"autologin=\n", "autologin=anna!\n", "autologin=anna\r\n",
                             "autologin=anna\r", "autologin=Anna\n", "autologin=anna \n",
                             "autologin=-x\n", "autologin=../x\n", "autologin=off \n",
                             "autologin=anna\nautologin=anna\n", "autologin=anna\nautologin=eve\n",
                             "autologin=off\nautologin=off\n", "autologin=anna\nautologin=off\n",
                             "autologin=anna\nautologin=\n", "autologin=\nautologin=anna\n"})
    {
        INFO(text);
        CHECK(Is(Parse(text), AutologinKey::Malformed));
    }
    CHECK(Is(Parse("autologin=" + std::string(32, 'a')), AutologinKey::Malformed));
    CHECK(Is(Parse(std::string("autologin=a\0b", 13)), AutologinKey::Malformed));
}

TEST_CASE("autologin T1: other keys, a comment and a long file are Absent", "[autologin]")
{
    CHECK(Is(Parse("#autologin=anna\n"), AutologinKey::Absent));
    CHECK(Is(Parse("autologin =anna\n"), AutologinKey::Absent));
    CHECK(Is(Parse(" autologin=anna\n"), AutologinKey::Absent));
    CHECK(Is(Parse("Autologin=anna\n"), AutologinKey::Absent));
    CHECK(Is(Parse("autologin\n"), AutologinKey::Absent));
    // A malformed line of another key before a valid one changes nothing.
    CHECK(Is(Parse("scale=\n#autologin=x\nautologin=anna\n"), AutologinKey::Name, "anna"));

    std::string text = "autologin=anna\n";
    text.resize(S::MaxSessionConfigBytes, '#');
    CHECK(Is(Parse(text), AutologinKey::Name, "anna"));
    text += '#';
    CHECK(Is(Parse(text), AutologinKey::Absent));
    std::string twice = "autologin=anna\nautologin=eve\n";
    twice.resize(S::MaxSessionConfigBytes + 1, '#');
    CHECK(Is(Parse(twice), AutologinKey::Absent));
}

TEST_CASE("autologin T1: a file that is missing or not read is Absent", "[autologin]")
{
    CHECK(Is(S::ReadSessionAutologin("/nonexistent/session"), AutologinKey::Absent));
}

namespace
{

struct Row
{
    S::AutologinSetting setting;
    bool loaded;
    S::Person person;
    StartupLogin first;
    AutologinNote note;
};

} // namespace

TEST_CASE("autologin T2: every row of the table", "[autologin]")
{
    using P = S::PersonPassword;
    const S::Person none = PersonWith("anna", P::None);
    const S::Person set = PersonWith("anna", P::Set);
    const S::Person locked = PersonWith("anna", P::Unavailable);
    const S::AutologinSetting absent = Setting(AutologinKey::Absent);
    const S::AutologinSetting off = Setting(AutologinKey::Off);
    const S::AutologinSetting anna = Setting(AutologinKey::Name, "anna");
    const S::AutologinSetting eve = Setting(AutologinKey::Name, "eve");
    const S::AutologinSetting bad = Setting(AutologinKey::Malformed);
    constexpr StartupLogin Auto = StartupLogin::Automatic;
    constexpr StartupLogin Greet = StartupLogin::Greeter;

    const Row rows[] = {
        {absent, true, none, Auto, AutologinNote::None},
        {absent, true, set, Greet, AutologinNote::None},
        {absent, true, locked, Greet, AutologinNote::None},
        {off, true, none, Greet, AutologinNote::None},
        {off, true, set, Greet, AutologinNote::None},
        {off, true, locked, Greet, AutologinNote::None},
        {anna, true, none, Auto, AutologinNote::Named},
        {anna, true, set, Auto, AutologinNote::Named},
        {anna, true, locked, Greet, AutologinNote::Locked},
        {eve, true, none, Greet, AutologinNote::NotThePerson},
        {eve, true, set, Greet, AutologinNote::NotThePerson},
        {eve, true, locked, Greet, AutologinNote::NotThePerson},
        {bad, true, none, Greet, AutologinNote::Malformed},
        {bad, true, set, Greet, AutologinNote::Malformed},
        {bad, true, locked, Greet, AutologinNote::Malformed},
        {absent, false, S::Person{}, Greet, AutologinNote::None},
        {off, false, S::Person{}, Greet, AutologinNote::None},
        {anna, false, S::Person{}, Greet, AutologinNote::NoAccounts},
        {bad, false, S::Person{}, Greet, AutologinNote::Malformed},
    };
    for (const Row& row : rows)
    {
        AutologinNote note = AutologinNote::Malformed;
        CHECK(S::DecideStartup(row.setting, row.loaded, row.person, true, &note) == row.first);
        CHECK(note == row.note);
        // A later desktop never logs in, and says nothing.
        note = AutologinNote::Malformed;
        CHECK(S::DecideStartup(row.setting, row.loaded, row.person, false, &note) == Greet);
        CHECK(note == AutologinNote::None);
    }
}

TEST_CASE("autologin T2: the name must match exactly", "[autologin]")
{
    const S::Person person = PersonWith("anna", S::PersonPassword::None);
    AutologinNote note;
    for (const char* name : {"ann", "annas", "Anna", "root", "_anna", "anna2"})
    {
        CHECK(S::DecideStartup(Setting(AutologinKey::Name, name), true, person, true, &note) ==
              StartupLogin::Greeter);
        CHECK(note == AutologinNote::NotThePerson);
    }
}

TEST_CASE("autologin T3: the marker is made once", "[autologin]")
{
    TempDirectory directory;
    CHECK(S::ClaimBootMarker(directory.path.c_str(), "session", getuid()));
    struct stat status = {};
    REQUIRE(stat((directory.path + "/session").c_str(), &status) == 0);
    CHECK((status.st_mode & 0777) == 0600);
    CHECK_FALSE(S::ClaimBootMarker(directory.path.c_str(), "session", getuid()));
    CHECK(S::ClaimBootMarker(directory.path.c_str(), "other", getuid()));
}

TEST_CASE("autologin T3: a directory that is not the owner's, or open to others, gives none",
          "[autologin]")
{
    TempDirectory directory;
    CHECK_FALSE(S::ClaimBootMarker((directory.path + "/missing").c_str(), "session", getuid()));

    REQUIRE(chmod(directory.path.c_str(), 0755) == 0);
    CHECK_FALSE(S::ClaimBootMarker(directory.path.c_str(), "session", getuid()));
    REQUIRE(chmod(directory.path.c_str(), 0710) == 0);
    CHECK_FALSE(S::ClaimBootMarker(directory.path.c_str(), "session", getuid()));
    REQUIRE(chmod(directory.path.c_str(), 0701) == 0);
    CHECK_FALSE(S::ClaimBootMarker(directory.path.c_str(), "session", getuid()));
    REQUIRE(chmod(directory.path.c_str(), 0700) == 0);

    CHECK_FALSE(S::ClaimBootMarker(directory.path.c_str(), "session", getuid() + 1));
    struct stat status = {};
    CHECK(stat((directory.path + "/session").c_str(), &status) != 0);
}

TEST_CASE("autologin T3: a link as the directory, or a name already there, gives none",
          "[autologin]")
{
    TempDirectory directory;
    const std::string real = directory.path + "/real";
    REQUIRE(mkdir(real.c_str(), 0700) == 0);
    const std::string link = directory.path + "/link";
    REQUIRE(symlink(real.c_str(), link.c_str()) == 0);
    CHECK_FALSE(S::ClaimBootMarker(link.c_str(), "session", getuid()));
    CHECK(S::ClaimBootMarker(real.c_str(), "session", getuid()));

    REQUIRE(mkdir((directory.path + "/subdirectory").c_str(), 0700) == 0);
    CHECK_FALSE(S::ClaimBootMarker(directory.path.c_str(), "subdirectory", getuid()));

    const std::string target = directory.path + "/target";
    REQUIRE(symlink(target.c_str(), (directory.path + "/dangling").c_str()) == 0);
    CHECK_FALSE(S::ClaimBootMarker(directory.path.c_str(), "dangling", getuid()));
    struct stat status = {};
    CHECK(stat(target.c_str(), &status) != 0);

    const int file = open(target.c_str(), O_WRONLY | O_CREAT, 0600);
    REQUIRE(file >= 0);
    close(file);
    REQUIRE(symlink(target.c_str(), (directory.path + "/linked").c_str()) == 0);
    CHECK_FALSE(S::ClaimBootMarker(directory.path.c_str(), "linked", getuid()));
    CHECK_FALSE(S::ClaimBootMarker(directory.path.c_str(), "target", getuid()));
}

TEST_CASE("autologin T4: the writer and the reader agree", "[autologin]")
{
    std::string out;
    REQUIRE(Sysconf::SetAutologin("# session\nscale=200\nautologin=bob\nuser=anna\nautologin=eve\n",
                                  "anna", &out) == Sysconf::Edit::Done);
    CHECK(Is(Parse(out), AutologinKey::Name, "anna"));
    REQUIRE(Sysconf::SetAutologin(out, "off", &out) == Sysconf::Edit::Done);
    CHECK(Is(Parse(out), AutologinKey::Off));
    REQUIRE(Sysconf::SetAutologin("", "anna", &out) == Sysconf::Edit::Done);
    CHECK(Is(Parse(out), AutologinKey::Name, "anna"));
    REQUIRE(Sysconf::SetAutologin("scale=200", "anna", &out) == Sysconf::Edit::Done);
    CHECK(Is(Parse(out), AutologinKey::Name, "anna"));
    REQUIRE(Sysconf::SetAutologin("autologin=anna\n", std::string(31, 'a'), &out) ==
            Sysconf::Edit::Done);
    CHECK(Is(Parse(out), AutologinKey::Name, std::string(31, 'a').c_str()));
}

TEST_CASE("autologin T4: lines that are not autologin= leave the result unchanged", "[autologin]")
{
    const std::string base = "autologin=anna\n";
    for (const char* other : {"scale=200\n", "keymap=de\n", "user=eve\n", "# autologin=eve\n"})
    {
        CHECK(Is(Parse(std::string(other) + base), AutologinKey::Name, "anna"));
        CHECK(Is(Parse(base + other), AutologinKey::Name, "anna"));
    }
}
