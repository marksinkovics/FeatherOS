#include <catch2/catch_test_macros.hpp>

#include "user/auth/accounts.h"
#include "user/init_config.h"
#include "user/security_names.h"
#include "user/syscall_abi.h"

#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

namespace
{

using FeatherOS::User::Init::LineKind;
using FeatherOS::User::Init::Policy;
using FeatherOS::User::Init::Service;

LineKind Parse(const std::string& line, Service* service)
{
    return FeatherOS::User::Init::ParseLine(line.data(), line.size(), service);
}

} // namespace

TEST_CASE("init reads a policy and a command from each service line")
{
    Service service{};
    REQUIRE(Parse("console /dev/tty2 shell", &service) == LineKind::Service);
    REQUIRE(service.policy == Policy::Console);
    REQUIRE(std::string(service.terminal) == "/dev/tty2");
    REQUIRE(std::string(service.command) == "shell");
    REQUIRE(Parse("  once\techo hello   world \r", &service) == LineKind::Service);
    REQUIRE(service.policy == Policy::Once);
    REQUIRE(std::string(service.terminal).empty());
    REQUIRE(std::string(service.command) == "echo hello   world");
    REQUIRE(Parse("later mount -s -w 9 x y", &service) == LineKind::Service);
    REQUIRE(service.policy == Policy::Later);
    REQUIRE(Parse("later restart=keep x", &service) == LineKind::Invalid);
    REQUIRE(Parse("respawn sleep 100", &service) == LineKind::Service);
    REQUIRE(service.policy == Policy::Respawn);
    REQUIRE_FALSE(service.running);
}

TEST_CASE("init skips blank and comment lines and rejects malformed ones")
{
    Service service{};
    REQUIRE(Parse("", &service) == LineKind::Empty);
    REQUIRE(Parse("   \r", &service) == LineKind::Empty);
    REQUIRE(Parse("# console shell", &service) == LineKind::Empty);
    REQUIRE(Parse("forever shell", &service) == LineKind::Invalid);
    REQUIRE(Parse("once", &service) == LineKind::Invalid);
    REQUIRE(Parse("onceshell", &service) == LineKind::Invalid);
    REQUIRE(Parse("once " + std::string(FeatherOS::User::MaximumConsoleLineLength, 'x'),
                  &service) == LineKind::Invalid);
}

TEST_CASE("init requires a console service to name its terminal")
{
    Service service{};
    REQUIRE(Parse("console\t/dev/tty1   shell -c ls", &service) == LineKind::Service);
    REQUIRE(std::string(service.terminal) == "/dev/tty1");
    REQUIRE(std::string(service.command) == "shell -c ls");
    REQUIRE(Parse("console shell", &service) == LineKind::Invalid);
    REQUIRE(Parse("console /dev/tty1", &service) == LineKind::Invalid);
    REQUIRE(Parse("console /dev/tty1   ", &service) == LineKind::Invalid);
    const std::string long_path =
        "/" + std::string(FeatherOS::User::Init::MaximumTerminalPathLength - 1, 't');
    REQUIRE(Parse("console " + long_path + " shell", &service) == LineKind::Invalid);
    REQUIRE(Parse("console " + long_path.substr(0, long_path.size() - 1) + " shell", &service) ==
            LineKind::Service);
    REQUIRE(Parse("console tty1 shell", &service) == LineKind::Invalid);
}

TEST_CASE("init disables a service that restarts too often")
{
    Service service{};
    REQUIRE(Parse("respawn crashy", &service) == LineKind::Service);
    for (uint32_t restart = 0; restart < FeatherOS::User::Init::MaximumRestarts; ++restart)
    {
        REQUIRE(FeatherOS::User::Init::AllowRestart(&service, 1000 + restart * 100));
    }
    REQUIRE_FALSE(FeatherOS::User::Init::AllowRestart(&service, 1600));

    // Restarts spread over more than the window keep being allowed.
    Service steady{};
    REQUIRE(Parse("respawn steady", &steady) == LineKind::Service);
    for (uint64_t restart = 0; restart < 20; ++restart)
    {
        REQUIRE(FeatherOS::User::Init::AllowRestart(&steady, restart * 3000));
    }
}

TEST_CASE("init reads env lines as NAME=value variables")
{
    Service service{};
    REQUIRE(Parse("env HOME=/home", &service) == LineKind::Variable);
    REQUIRE(std::string(service.command) == "HOME=/home");
    REQUIRE(Parse("  env\tGREETING=a=b \r", &service) == LineKind::Variable);
    REQUIRE(std::string(service.command) == "GREETING=a=b");
    REQUIRE(Parse("env EMPTY=", &service) == LineKind::Variable);
    REQUIRE(Parse("env", &service) == LineKind::Invalid);
    REQUIRE(Parse("env HOME", &service) == LineKind::Invalid);
    REQUIRE(Parse("env =value", &service) == LineKind::Invalid);
    REQUIRE(Parse("env A=1 B=2", &service) == LineKind::Invalid);
    REQUIRE(Parse("env NAME =x", &service) == LineKind::Invalid);
}

TEST_CASE("init appends variables to an environment block until it is full")
{
    char block[16];
    block[0] = '\0';
    uint64_t used = 0;
    uint64_t count = 0;
    REQUIRE(FeatherOS::User::Init::AppendVariable(block, sizeof(block), &used, &count, "A=1"));
    REQUIRE(FeatherOS::User::Init::AppendVariable(block, sizeof(block), &used, &count, "BB=22"));
    REQUIRE(count == 2);
    REQUIRE(used == 10);
    REQUIRE(std::string(block, used + 1) == std::string("A=1\0BB=22\0\0", 11));
    // "CCC=3" would need 6 more bytes plus the final terminator.
    REQUIRE_FALSE(
        FeatherOS::User::Init::AppendVariable(block, sizeof(block), &used, &count, "CCC=3"));
    REQUIRE(FeatherOS::User::Init::AppendVariable(block, sizeof(block), &used, &count, "D=4"));
    REQUIRE(used == 14);
    REQUIRE(block[14] == '\0');
}

namespace
{

using FeatherOS::User::Init::AddBuiltIn;
using FeatherOS::User::Init::AddServiceFile;
using FeatherOS::User::Init::Configuration;
using FeatherOS::User::Init::DisableBuiltIns;
using FeatherOS::User::Init::EnsureConsole;
using FeatherOS::User::Init::FileResult;
using FeatherOS::User::Init::Reporter;

struct Messages
{
    std::vector<uint64_t> ignored;
    std::vector<std::string> disabled;
};

Reporter ReporterFor(Messages* messages)
{
    return Reporter{[](void* context, uint64_t line)
                    { static_cast<Messages*>(context)->ignored.push_back(line); },
                    [](void* context, const Service& service)
                    { static_cast<Messages*>(context)->disabled.emplace_back(service.command); },
                    messages};
}

constexpr char BuiltIns[] = "env PATH=/bin:/system\n"
                            "once echo starting\n"
                            "respawn dhcp\n"
                            "console /dev/tty1 shell\n"
                            "console /dev/tty2 shell\n";

std::vector<std::string> Commands(const Configuration& config)
{
    std::vector<std::string> commands;
    for (uint32_t index = 0; index < config.service_count; ++index)
    {
        commands.emplace_back(config.services[index].command);
    }
    return commands;
}

std::vector<std::string> Variables(const Configuration& config)
{
    std::vector<std::string> variables;
    for (uint64_t offset = 0; config.environment[offset] != '\0';
         offset += variables.back().size() + 1)
    {
        variables.emplace_back(config.environment + offset);
    }
    return variables;
}

std::unique_ptr<Configuration> Load(const std::string& built_in, Messages* messages)
{
    auto config = std::make_unique<Configuration>();
    AddBuiltIn(config.get(), built_in.data(), built_in.size(), ReporterFor(messages));
    return config;
}

FileResult Add(Configuration* config, const std::string& text, Messages* messages)
{
    return AddServiceFile(config, text.data(), text.size(), ReporterFor(messages));
}

using Strings = std::vector<std::string>;

} // namespace

TEST_CASE("init starts only the built-in services when nothing is added")
{
    Messages messages;
    const auto config = Load(BuiltIns, &messages);
    REQUIRE(Commands(*config) == Strings{"echo starting", "dhcp", "shell", "shell"});
    REQUIRE(Variables(*config) == Strings{"PATH=/bin:/system"});
    REQUIRE(config->services[0].built_in);
    REQUIRE(messages.ignored.empty());
}

TEST_CASE("init skips a built-in line that does not parse, repeats a terminal or does not fit")
{
    Messages messages;
    std::string text = "once echo a\nbogus\nconsole /dev/tty1 shell\nconsole /dev/tty1 shell\n";
    for (uint32_t index = 0; index < FeatherOS::User::Init::MaximumServices; ++index)
    {
        text += "once echo b\n";
    }
    const auto config = Load(text, &messages);
    REQUIRE(config->service_count == FeatherOS::User::Init::MaximumServices);
    REQUIRE(messages.ignored.size() == 2 + 2);
    REQUIRE(messages.ignored[0] == 2);
    REQUIRE(messages.ignored[1] == 4);
}

TEST_CASE("init adds the services of an /etc/init.d file after the built-in ones")
{
    Messages messages;
    const auto config = Load(BuiltIns, &messages);
    REQUIRE(Add(config.get(), "# mine\nonce uname\nrespawn /bin/httpd 8080\n", &messages) ==
            FileResult::Merged);
    REQUIRE(Commands(*config) ==
            Strings{"echo starting", "dhcp", "shell", "shell", "uname", "/bin/httpd 8080"});
    REQUIRE_FALSE(config->services[4].built_in);
    REQUIRE(Add(config.get(), "console /dev/tty3 shell\n", &messages) == FileResult::Merged);
    REQUIRE(config->service_count == 7);
    REQUIRE(messages.ignored.empty());
}

TEST_CASE("init removes the built-in services named in /etc/init.disabled")
{
    Messages messages;
    const auto config = Load(BuiltIns, &messages);
    const std::string list = "# no network here\n  dhcp  \r\n\nnothing\n";
    REQUIRE(DisableBuiltIns(config.get(), list.data(), list.size(), ReporterFor(&messages)) == 1);
    REQUIRE(Commands(*config) == Strings{"echo starting", "shell", "shell"});
    REQUIRE(messages.disabled == Strings{"dhcp"});

    const std::string terminal = "/dev/tty2\n";
    REQUIRE(DisableBuiltIns(config.get(), terminal.data(), terminal.size(),
                            ReporterFor(&messages)) == 1);
    REQUIRE(Commands(*config) == Strings{"echo starting", "shell"});
    REQUIRE(config->services[1].terminal == std::string("/dev/tty1"));

    const std::string program = "shell";
    REQUIRE(DisableBuiltIns(config.get(), program.data(), program.size(), ReporterFor(&messages)) ==
            1);
    REQUIRE(Commands(*config) == Strings{"echo starting"});
}

TEST_CASE("init does not disable an /etc/init.d service by name")
{
    Messages messages;
    const auto config = Load(BuiltIns, &messages);
    REQUIRE(Add(config.get(), "respawn dhcp -r\n", &messages) == FileResult::Merged);
    const std::string list = "dhcp\n";
    DisableBuiltIns(config.get(), list.data(), list.size(), ReporterFor(&messages));
    REQUIRE(Commands(*config) == Strings{"echo starting", "shell", "shell", "dhcp -r"});
}

TEST_CASE("an /etc/init.d service replaces the built-in one that runs the same program")
{
    Messages messages;
    const auto config = Load(BuiltIns, &messages);
    REQUIRE(Add(config.get(), "respawn /sbin/dhcp -v\nconsole /dev/tty2 vi\n", &messages) ==
            FileResult::Merged);
    REQUIRE(Commands(*config) == Strings{"echo starting", "shell", "/sbin/dhcp -v", "vi"});
    REQUIRE(config->services[3].terminal == std::string("/dev/tty2"));

    // Another /etc/init.d file's service of the same program stays.
    REQUIRE(Add(config.get(), "respawn dhcp\n", &messages) == FileResult::Merged);
    REQUIRE(Commands(*config) == Strings{"echo starting", "shell", "/sbin/dhcp -v", "vi", "dhcp"});
}

TEST_CASE("a console on a terminal another /etc/init.d file holds skips the file")
{
    Messages messages;
    const auto config = Load(BuiltIns, &messages);
    REQUIRE(Add(config.get(), "console /dev/tty3 shell\n", &messages) == FileResult::Merged);
    REQUIRE(Add(config.get(), "once uname\nconsole /dev/tty3 vi\n", &messages) ==
            FileResult::TerminalTaken);
    REQUIRE(Commands(*config) == Strings{"echo starting", "dhcp", "shell", "shell", "shell"});
}

TEST_CASE("env lines of an /etc/init.d file override earlier ones, the last of all winning")
{
    Messages messages;
    const auto config = Load("env PATH=/bin\nenv HOME=/\nenv KEEP=1\n", &messages);
    REQUIRE(Add(config.get(), "env PATH=/sbin\nenv LANG=C\nenv PATH=/usr\n", &messages) ==
            FileResult::Merged);
    REQUIRE(Variables(*config) == Strings{"HOME=/", "KEEP=1", "LANG=C", "PATH=/usr"});
    REQUIRE(Add(config.get(), "env HOME=/home\n", &messages) == FileResult::Merged);
    REQUIRE(Variables(*config) == Strings{"KEEP=1", "LANG=C", "PATH=/usr", "HOME=/home"});
    REQUIRE(config->environment_count == 4);
}

TEST_CASE("a built-in env line repeated later in the same file wins")
{
    Messages messages;
    const auto config = Load("env A=1\nenv B=2\nenv A=3\n", &messages);
    REQUIRE(Variables(*config) == Strings{"B=2", "A=3"});
}

TEST_CASE("a file that does not parse is skipped whole and the rest is kept")
{
    Messages messages;
    const auto config = Load(BuiltIns, &messages);
    REQUIRE(Add(config.get(), "once uname\nbogus line\nenv X=1\nrespawn dhcp\n", &messages) ==
            FileResult::Invalid);
    REQUIRE(messages.ignored == std::vector<uint64_t>{2});
    REQUIRE(Commands(*config) == Strings{"echo starting", "dhcp", "shell", "shell"});
    REQUIRE(Variables(*config) == Strings{"PATH=/bin:/system"});
    REQUIRE(config->services[1].built_in);
    REQUIRE(Add(config.get(), "once uname\n", &messages) == FileResult::Merged);
    REQUIRE(config->service_count == 5);

    REQUIRE(Add(config.get(), std::string("\xff\x00 not a service\nrespawn\n", 25), &messages) ==
            FileResult::Invalid);
    REQUIRE(Add(config.get(), "console /dev/tty5 shell\nconsole /dev/tty5 vi\n", &messages) ==
            FileResult::Invalid);
    REQUIRE(config->service_count == 5);
}

TEST_CASE("an /etc/init.d file that does not fit is skipped and changes nothing")
{
    Messages messages;
    const auto config = Load(BuiltIns, &messages);
    std::string many;
    for (uint32_t index = 0; index < FeatherOS::User::Init::MaximumServices - 3; ++index)
    {
        many += "once uname\n";
    }
    REQUIRE(Add(config.get(), many, &messages) == FileResult::NoRoom);
    REQUIRE(config->service_count == 4);

    // A replaced built-in frees its slot.
    many.erase(0, 11);
    REQUIRE(Add(config.get(), many + "respawn dhcp\n", &messages) == FileResult::Merged);
    REQUIRE(config->service_count == FeatherOS::User::Init::MaximumServices);

    // A line holds less than MaximumConsoleLineLength, so the block fills with many variables.
    const auto lines = [](const char* name, uint64_t count)
    {
        std::string text;
        for (uint64_t index = 0; index < count; ++index)
        {
            text += "env " + std::string(name) + std::to_string(index) + "=" +
                    std::string(900, 'v') + "\n";
        }
        return text;
    };
    constexpr uint64_t PerLine = 906;
    const uint64_t big = FeatherOS::User::MaximumEnvironmentSize * 2 / 3 / PerLine;
    const uint64_t small = FeatherOS::User::MaximumEnvironmentSize / 2 / PerLine;
    const auto crowded = Load(lines("BIG", big) + "once echo a\n", &messages);
    const auto before = Variables(*crowded);
    REQUIRE(Add(crowded.get(), "once echo z\n" + lines("SMALL", small), &messages) ==
            FileResult::NoRoom);
    REQUIRE(Variables(*crowded) == before);
    REQUIRE(crowded->service_count == 1);
}

TEST_CASE("init adds a login, never a uid 0 shell, on tty1 when no console service is left")
{
    Messages messages;
    const auto config = Load("once echo a\nrespawn dhcp\nconsole /dev/tty2 shell\n", &messages);
    const std::string list = "shell\n";
    DisableBuiltIns(config.get(), list.data(), list.size(), ReporterFor(&messages));
    REQUIRE(EnsureConsole(config.get(), ReporterFor(&messages)));
    REQUIRE(Commands(*config) == Strings{"echo a", "dhcp", "/system/login"});
    REQUIRE(config->services[2].terminal == std::string("/dev/tty1"));
    REQUIRE(config->services[2].policy == Policy::Login);
    REQUIRE(config->services[2].keep);
    REQUIRE_FALSE(EnsureConsole(config.get(), ReporterFor(&messages)));
    REQUIRE(config->service_count == 3);
}

TEST_CASE("init adds nothing when a console exists, even an /etc/init.d one on another terminal")
{
    Messages messages;
    const auto config = Load("once echo a\n", &messages);
    REQUIRE(Add(config.get(), "console /dev/tty3 vi\n", &messages) == FileResult::Merged);
    REQUIRE_FALSE(EnsureConsole(config.get(), ReporterFor(&messages)));
    REQUIRE(Commands(*config) == Strings{"echo a", "vi"});
}

TEST_CASE("ProgramName takes the first word without its directory")
{
    Service service{};
    REQUIRE(Parse("once /system/echo hello /x", &service) == LineKind::Service);
    char name[32];
    FeatherOS::User::Init::ProgramName(service, name, sizeof(name));
    REQUIRE(std::string(name) == "echo");
    FeatherOS::User::Init::ProgramName(service, name, 3);
    REQUIRE(std::string(name) == "ec");
}

TEST_CASE("SetVariable replaces a value in place of the old one or leaves the block alone")
{
    char block[24];
    block[0] = '\0';
    uint64_t used = 0;
    uint64_t count = 0;
    using FeatherOS::User::Init::SetVariable;
    REQUIRE(SetVariable(block, sizeof(block), &used, &count, "A=1"));
    REQUIRE(SetVariable(block, sizeof(block), &used, &count, "AB=2"));
    REQUIRE(SetVariable(block, sizeof(block), &used, &count, "A=long value"));
    REQUIRE(count == 2);
    REQUIRE(std::string(block, used + 1) == std::string("AB=2\0A=long value\0\0", 19));
    REQUIRE_FALSE(SetVariable(block, sizeof(block), &used, &count, "AB=0123456789"));
    REQUIRE(std::string(block, used + 1) == std::string("AB=2\0A=long value\0\0", 19));
    REQUIRE(SetVariable(block, sizeof(block), &used, &count, "AB=x"));
    REQUIRE(count == 2);
}

TEST_CASE("T13: key=value words before the command are options")
{
    Service service{};
    REQUIRE(Parse("respawn user=_dhcp rights=net-admin,net-client,net-server dhcp -v a=b",
                  &service) == LineKind::Service);
    REQUIRE(std::string(service.user) == "_dhcp");
    REQUIRE(service.has_rights);
    REQUIRE(service.rights == (FeatherOS::User::RightNetAdmin | FeatherOS::User::RightNetClient |
                               FeatherOS::User::RightNetServer));
    REQUIRE_FALSE(service.keep);
    REQUIRE(std::string(service.command) == "dhcp -v a=b");

    REQUIRE(Parse("console /dev/tty2 restart=keep\tuser=feather shell", &service) ==
            LineKind::Service);
    REQUIRE(std::string(service.terminal) == "/dev/tty2");
    REQUIRE(std::string(service.user) == "feather");
    REQUIRE(service.keep);
    REQUIRE_FALSE(service.has_rights);
    REQUIRE(std::string(service.command) == "shell");

    // A line without options starts nothing different from before.
    REQUIRE(Parse("once echo a=b", &service) == LineKind::Service);
    REQUIRE(std::string(service.user).empty());
    REQUIRE_FALSE(service.has_rights);
    REQUIRE_FALSE(service.keep);
    REQUIRE(std::string(service.command) == "echo a=b");

    REQUIRE(Parse("once rights=all id", &service) == LineKind::Service);
    REQUIRE(service.rights == FeatherOS::User::RightsAll);
    REQUIRE(Parse("once rights=none id", &service) == LineKind::Service);
    REQUIRE(service.has_rights);
    REQUIRE(service.rights == 0);
}

TEST_CASE("T13: every right has a name, in the order of its bit")
{
    const char* const names[] = {"identity",   "elevate",    "signal", "mount", "net-admin",
                                 "net-client", "net-server", "time",   "power", "seat",
                                 "service",    "ipc",        "sound",  "pages"};
    for (uint64_t bit = 0; bit < FeatherOS::User::RightCount; ++bit)
    {
        INFO(names[bit]);
        REQUIRE(std::string(FeatherOS::User::RightName(bit)) == names[bit]);
        Service service{};
        REQUIRE(Parse(std::string("once rights=") + names[bit] + " id", &service) ==
                LineKind::Service);
        REQUIRE(service.rights == 1ULL << bit);
    }
    REQUIRE(FeatherOS::User::RightName(FeatherOS::User::RightCount) == nullptr);
}

TEST_CASE("T13: an unknown key, user or right makes the line invalid")
{
    Service service{};
    for (const char* line : {
             "once group=admin id",
             "once view=/system id",
             "once view= id",
             "once =x id",
             "once user= id",
             "once user=Root id",
             "once user=a user=b id",
             "once rights= id",
             "once rights=ipc,root id",
             "once rights=ipc, id",
             "once rights=ipc,,time id",
             "once rights=all,ipc id",
             "once rights=ipc rights=time id",
             "once restart=keep id",
             "respawn restart=always id",
             "respawn restart=keep restart=keep id",
             "respawn user=_dhcp",
             "login shell",
             "login /dev/tty1",
         })
    {
        INFO(line);
        REQUIRE(Parse(line, &service) == LineKind::Invalid);
    }
    Messages messages;
    const auto config = Load("console /dev/tty1 shell\n", &messages);
    REQUIRE(Add(config.get(), "login /dev/tty1 rights=everything login\n", &messages) ==
            FileResult::Invalid);
    REQUIRE(Commands(*config) == Strings{"shell"});
}

TEST_CASE("T13: a login service holds its terminal as a console does")
{
    Service service{};
    REQUIRE(Parse("login /dev/tty1 restart=keep login", &service) == LineKind::Service);
    REQUIRE(service.policy == Policy::Login);
    REQUIRE(std::string(service.terminal) == "/dev/tty1");
    REQUIRE(std::string(service.command) == "login");

    Messages messages;
    const auto config = Load("console /dev/tty1 shell\nconsole /dev/tty2 shell\n", &messages);
    REQUIRE(Add(config.get(), "login /dev/tty1 login\n", &messages) == FileResult::Merged);
    REQUIRE(Commands(*config) == Strings{"shell", "login"});
    REQUIRE(Add(config.get(), "console /dev/tty1 vi\n", &messages) == FileResult::TerminalTaken);

    // No uid 0 shell is added beside a login.
    const auto alone = Load("login /dev/tty2 login\n", &messages);
    REQUIRE_FALSE(EnsureConsole(alone.get(), ReporterFor(&messages)));
    const std::string list = "/dev/tty2\n";
    REQUIRE(DisableBuiltIns(alone.get(), list.data(), list.size(), ReporterFor(&messages)) == 1);
}

TEST_CASE("T13: restart=keep is never given up on and then waits between starts")
{
    using FeatherOS::User::Init::AfterExit;
    using FeatherOS::User::Init::Restart;
    using FeatherOS::User::Init::TakeDueRestart;
    constexpr uint64_t Window = FeatherOS::User::Init::RestartWindowMilliseconds;

    Service plain{};
    REQUIRE(Parse("respawn crashy", &plain) == LineKind::Service);
    Service kept{};
    REQUIRE(Parse("respawn restart=keep crashy", &kept) == LineKind::Service);
    uint64_t now = 1000;
    for (uint32_t exit = 0; exit < FeatherOS::User::Init::MaximumRestarts; ++exit, now += 100)
    {
        REQUIRE(AfterExit(&plain, now) == Restart::Now);
        REQUIRE(AfterExit(&kept, now) == Restart::Now);
    }
    REQUIRE(AfterExit(&plain, now) == Restart::Never);
    REQUIRE(AfterExit(&kept, now) == Restart::Later);
    REQUIRE_FALSE(TakeDueRestart(&kept, now + Window - 1));
    now += Window;
    REQUIRE(TakeDueRestart(&kept, now));
    REQUIRE_FALSE(TakeDueRestart(&kept, now));

    // Still dying: one start per window, for as long as it goes on.
    for (uint32_t start = 0; start < 20; ++start)
    {
        REQUIRE(AfterExit(&kept, now + 100) == Restart::Later);
        REQUIRE_FALSE(TakeDueRestart(&kept, now + Window - 1));
        now += Window;
        REQUIRE(TakeDueRestart(&kept, now));
    }
    // One that lived through a window is restarted at once again.
    REQUIRE(AfterExit(&kept, now + Window) == Restart::Now);
    REQUIRE(AfterExit(&kept, now + Window + 1) == Restart::Now);

    // A start that failed waits as long.
    FeatherOS::User::Init::DelayRestart(&kept, 50000);
    REQUIRE_FALSE(TakeDueRestart(&kept, 50000 + Window - 1));
    REQUIRE(TakeDueRestart(&kept, 50000 + Window));
}

TEST_CASE("T13: the session, group and descriptors a service starts with")
{
    using FeatherOS::User::Init::Grouping;
    using FeatherOS::User::Init::PlacementOf;
    using FeatherOS::User::Init::Stdio;
    const auto Check = [](const char* line, Grouping grouping, Stdio stdio, bool only_stdio)
    {
        INFO(line);
        Service service{};
        REQUIRE(Parse(line, &service) == LineKind::Service);
        const auto placement = PlacementOf(service);
        REQUIRE(placement.grouping == grouping);
        REQUIRE(placement.stdio == stdio);
        REQUIRE(placement.only_stdio == only_stdio);
    };
    Check("respawn user=_dhcp dhcp", Grouping::Session, Stdio::NullAndConsole, true);
    Check("login /dev/tty1 login", Grouping::OwnGroup, Stdio::Terminal, true);
    Check("login /dev/tty1 user=_greeter greeter", Grouping::OwnGroup, Stdio::Terminal, true);
    Check("console /dev/tty1 user=feather shell", Grouping::Session, Stdio::Terminal, true);
    Check("once user=_ntp ntp", Grouping::Inherit, Stdio::Inherit, true);
    // Without user= or login, as before.
    Check("once echo", Grouping::Inherit, Stdio::Inherit, false);
    Check("respawn rights=none dhcp", Grouping::BackgroundGroup, Stdio::Inherit, false);
    Check("console /dev/tty1 shell", Grouping::Session, Stdio::Terminal, false);
}

TEST_CASE("T29: the fallback is one keep login on tty1 by a path under /system, never a shell",
          "[init]")
{
    Messages messages;
    const auto config = Load(FeatherOS::User::Init::FallbackConfig, &messages);
    REQUIRE(config->service_count == 1);
    const Service& service = config->services[0];
    CHECK(service.policy == Policy::Login);
    CHECK(service.keep);
    CHECK(std::string(service.terminal) == "/dev/tty1");
    CHECK(std::string(service.command) == "/system/login");
    CHECK(std::string(service.user).empty());
    CHECK(messages.ignored.empty());

    Messages again;
    const auto none = Load("once echo a\n", &again);
    REQUIRE(EnsureConsole(none.get(), ReporterFor(&again)));
    CHECK(std::string(none->services[1].command) == "/system/login");
    CHECK(none->services[1].policy == Policy::Login);
}

TEST_CASE("T29: the recovery configuration is one uid 0 shell on tty1 with /system first", "[init]")
{
    Messages messages;
    const auto config = Load(FeatherOS::User::Init::RecoveryConfig, &messages);
    REQUIRE(config->service_count == 1);
    const Service& service = config->services[0];
    CHECK(service.policy == Policy::Console);
    CHECK(std::string(service.terminal) == "/dev/tty1");
    CHECK(std::string(service.command) == "/system/shell");
    CHECK(std::string(service.user).empty());
    CHECK_FALSE(service.has_rights);
    CHECK(Variables(*config) == Strings{"PATH=/system:/bin:/sbin"});
    CHECK(messages.ignored.empty());
}

TEST_CASE("S6b-2: the shipped init.conf runs dhcp as _dhcp, whatever accounts the root has",
          "[init]")
{
    std::ifstream file(FEATHEROS_INIT_CONF);
    REQUIRE(file.is_open());
    const std::string text((std::istreambuf_iterator<char>(file)),
                           std::istreambuf_iterator<char>());
    Messages messages;
    const auto config = Load(text, &messages);
    CHECK(messages.ignored.empty());
    const Service* dhcp = nullptr;
    const Service* httpd = nullptr;
    const Service* ntp = nullptr;
    for (uint32_t index = 0; index < config->service_count; ++index)
    {
        if (std::string(config->services[index].command) == "dhcp")
        {
            dhcp = &config->services[index];
        }
        else if (std::string(config->services[index].command) == "httpd -p 80 /srv/www")
        {
            httpd = &config->services[index];
        }
        else if (std::string(config->services[index].command) == "ntp -r 3600")
        {
            ntp = &config->services[index];
        }
        else
        {
            CHECK(std::string(config->services[index].user).empty());
        }
    }
    REQUIRE(dhcp != nullptr);
    CHECK(dhcp->policy == Policy::Respawn);
    CHECK(std::string(dhcp->user) == "_dhcp");
    CHECK(dhcp->has_rights);
    CHECK(dhcp->rights == (FeatherOS::User::RightNetAdmin | FeatherOS::User::RightNetClient |
                           FeatherOS::User::RightNetServer));

    REQUIRE(httpd != nullptr);
    CHECK(httpd->policy == Policy::Respawn);
    CHECK(std::string(httpd->user) == "_httpd");
    CHECK(httpd->has_rights);
    CHECK(httpd->rights == FeatherOS::User::RightNetServer);
    REQUIRE(ntp != nullptr);
    CHECK(ntp->policy == Policy::Respawn);
    CHECK(std::string(ntp->user) == "_ntp");
    CHECK(ntp->has_rights);
    CHECK(ntp->rights == (FeatherOS::User::RightNetClient | FeatherOS::User::RightTime));

    // The program is opened as the confined child: /system and /sbin hold dhcp on the two boots.
    FeatherOS::User::ViewText view;
    REQUIRE(FeatherOS::User::ParseView(dhcp->view, std::string(dhcp->view).size(), &view));
    REQUIRE(view.count == 4);
    CHECK(std::string(view.entries[0].path) == "/system");
    CHECK(view.entries[0].access == (FeatherOS::User::ViewRead | FeatherOS::User::ViewExecute));
    CHECK(std::string(view.entries[1].path) == "/sbin");
    CHECK(view.entries[1].access == (FeatherOS::User::ViewRead | FeatherOS::User::ViewExecute));
    CHECK(std::string(view.entries[2].path) == "/etc");
    CHECK(view.entries[2].access == FeatherOS::User::ViewRead);
    CHECK(std::string(view.entries[3].path) == "/dev/random");
    CHECK(view.entries[3].access == FeatherOS::User::ViewRead);

    // The line does not depend on passwd: with no _dhcp in it, only the lookup at start fails, and
    // init does not start the service as uid 0 then.
    const std::string passwd = "root:x:0:0:root:/:\n";
    FeatherOS::User::Auth::PasswdEntry entry;
    CHECK_FALSE(
        FeatherOS::User::Auth::FindPasswdByName(passwd.data(), passwd.size(), dhcp->user, &entry));
    CHECK_FALSE(FeatherOS::User::Auth::FindPasswdByName("", 0, dhcp->user, &entry));
}

TEST_CASE("S4-5: view= is kept as text, with at most 12 entries so libc's four devices fit",
          "[init]")
{
    using namespace FeatherOS::User;
    Service service{};
    REQUIRE(Parse("respawn view=/system:rx,/sbin:rx dhcp", &service) == LineKind::Service);
    CHECK(std::string(service.view) == "/system:rx,/sbin:rx");
    CHECK(std::string(service.command) == "dhcp");
    REQUIRE(Parse("respawn user=_dhcp rights=net-admin restart=keep view=/a:r dhcp", &service) ==
            LineKind::Service);
    CHECK(std::string(service.view) == "/a:r");
    REQUIRE(Parse("respawn dhcp", &service) == LineKind::Service);
    CHECK(std::string(service.view).empty());

    REQUIRE(Init::DeviceViewEntries == 4);
    REQUIRE(Init::MaximumServiceViewEntries == MaximumViewEntries - 4);
    std::string entries;
    for (uint32_t count = 1; count <= MaximumViewEntries + 1; ++count)
    {
        entries += (count > 1 ? ",/p" : "/p") + std::to_string(count) + ":r";
        INFO(count);
        REQUIRE((Parse("respawn view=" + entries + " dhcp", &service) == LineKind::Service) ==
                (count <= Init::MaximumServiceViewEntries));
    }
    // 13 entries and the 4 devices are 17: refused, as are 16 and 17.
    REQUIRE(Parse("respawn view=" + entries + " dhcp", &service) == LineKind::Invalid);

    for (const char* line : {
             "respawn view=/a:r view=/b:r dhcp",
             "respawn view=/a dhcp",
             "respawn view=a:r dhcp",
             "respawn view=/a:rr dhcp",
             "respawn view=/a/../b:r dhcp",
             "respawn view=/a:r, dhcp",
             "respawn view= dhcp",
             "respawn view=/a:r",
         })
    {
        INFO(line);
        REQUIRE(Parse(line, &service) == LineKind::Invalid);
    }
    const std::string too_long =
        "respawn view=/" + std::string(MaximumViewTextLength, 'a') + ":r dhcp";
    REQUIRE(Parse(too_long, &service) == LineKind::Invalid);
}

TEST_CASE("S4-5: a service with a view that does not parse is reported and skipped", "[init]")
{
    Messages messages;
    const auto config = Load("respawn view=nothing dhcp\nonce echo a\n", &messages);
    CHECK(config->service_count == 1);
    CHECK(messages.ignored.size() == 1);
}

TEST_CASE("T15: HoldsConsole is true for a console or a login and false for the rest", "[init]")
{
    using FeatherOS::User::Init::HoldsConsole;
    Messages messages;
    CHECK(HoldsConsole(*Load("console /dev/tty1 shell\n", &messages)));
    CHECK(HoldsConsole(*Load("once echo a\nlogin /dev/tty2 login\n", &messages)));
    CHECK_FALSE(HoldsConsole(*Load("once echo a\nrespawn dhcp\n", &messages)));
    CHECK_FALSE(HoldsConsole(*Load("", &messages)));
    CHECK_FALSE(HoldsConsole(*Load("# only a comment\nenv A=b\n", &messages)));
    CHECK_FALSE(HoldsConsole(*Load("console shell\nbogus line\n", &messages)));
}

TEST_CASE("T15: the shipped init.desktop.conf has the desktop on tty1 and a keep login on each "
          "other console",
          "[init]")
{
    std::ifstream file(FEATHEROS_INIT_DESKTOP_CONF);
    REQUIRE(file.is_open());
    const std::string text((std::istreambuf_iterator<char>(file)),
                           std::istreambuf_iterator<char>());
    Messages messages;
    const auto config = Load(text, &messages);
    CHECK(messages.ignored.empty());
    CHECK(FeatherOS::User::Init::HoldsConsole(*config));

    std::vector<std::string> terminals;
    for (uint32_t index = 0; index < config->service_count; ++index)
    {
        const Service& service = config->services[index];
        if (service.policy != Policy::Console && service.policy != Policy::Login)
        {
            continue;
        }
        const std::string terminal = service.terminal;
        for (const std::string& seen : terminals)
        {
            CHECK(seen != terminal);
        }
        terminals.push_back(terminal);
        CHECK(service.keep);
        CHECK(std::string(service.user).empty());
        if (terminal == "/dev/tty1")
        {
            CHECK(service.policy == Policy::Console);
            CHECK(std::string(service.command) ==
                  "desktop --shell \"/system/deskshell --dock --icons\"");
        }
        else
        {
            CHECK(service.policy == Policy::Login);
            CHECK(std::string(service.command) == "login");
        }
    }
    CHECK(terminals ==
          std::vector<std::string>{"/dev/tty1", "/dev/tty2", "/dev/tty3", "/dev/tty4"});
}

TEST_CASE("T15: both shipped init files mount the tools partition at /opt", "[init]")
{
    for (const char* path : {FEATHEROS_INIT_CONF, FEATHEROS_INIT_DESKTOP_CONF})
    {
        std::ifstream file(path);
        REQUIRE(file.is_open());
        const std::string text((std::istreambuf_iterator<char>(file)),
                               std::istreambuf_iterator<char>());
        Messages messages;
        const auto config = Load(text, &messages);
        bool mounts = false;
        for (uint32_t index = 0; index < config->service_count; ++index)
        {
            const Service& service = config->services[index];
            mounts = mounts || (service.policy == Policy::Later &&
                                std::string(service.command) ==
                                    "mount -s -w 600 -t ext4 LABEL=FEATHERTOOLS /opt");
        }
        CHECK(mounts);
    }
}

TEST_CASE("T15: a desktop file with no console is not used, and init.conf then has one", "[init]")
{
    using FeatherOS::User::Init::HoldsConsole;
    Messages messages;
    CHECK_FALSE(HoldsConsole(*Load("env PATH=/bin\nonce echo a\n", &messages)));
    std::ifstream file(FEATHEROS_INIT_CONF);
    REQUIRE(file.is_open());
    const std::string text((std::istreambuf_iterator<char>(file)),
                           std::istreambuf_iterator<char>());
    CHECK(HoldsConsole(*Load(text, &messages)));
}
