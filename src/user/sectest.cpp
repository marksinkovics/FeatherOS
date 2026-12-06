#include "command_line.h"
#include "syscall.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <featheros/security.h>
#include <netinet/in.h>
#include <signal.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

namespace
{

namespace User = FeatherOS::User;

constexpr uint32_t TestUser = 1000;
constexpr int SpawnCount = 1000;

const char* command = "";

[[noreturn]] void Fail(const char* what)
{
    printf("sectest: %s: %s (errno %d)\n", command, what, errno);
    exit(1);
}

void Require(bool condition, const char* what)
{
    if (!condition)
    {
        Fail(what);
    }
}

void RequireError(uint64_t result, uint64_t error, const char* what)
{
    if (result != error)
    {
        printf("sectest: %s: %s (result %llu, wanted %llu)\n", command, what,
               static_cast<unsigned long long>(result), static_cast<unsigned long long>(error));
        exit(1);
    }
}

void RequireErrno(long result, int error, const char* what)
{
    if (result != -1 || errno != error)
    {
        printf("sectest: %s: %s (result %ld, errno %d, wanted %d)\n", command, what, result, errno,
               error);
        exit(1);
    }
}

uint64_t WaitFor(uint64_t child)
{
    uint64_t status = 0;
    return User::IsSyscallError(User::Wait(child, &status)) ? UINT64_MAX - 7 : status;
}

uint64_t StartAsUser(const char* line, uint64_t rights, uint64_t extra_flags = 0,
                     uint32_t descriptors = 0)
{
    User::SpawnRequest request = {};
    request.flags = User::SpawnSetIdentity | User::SpawnSetRights | extra_flags;
    request.user = TestUser;
    request.group = TestUser;
    request.rights = rights;
    request.descriptors = descriptors;
    return User::SpawnWith(line, &request);
}

void RunAsUser(const char* line, uint64_t rights, const char* what)
{
    const uint64_t child = StartAsUser(line, rights);
    Require(!User::IsSyscallError(child), "could not start a child of the test user");
    const uint64_t status = WaitFor(child);
    if (status != 0)
    {
        printf("sectest: %s: %s ended with status %llu\n", command, what,
               static_cast<unsigned long long>(status));
        exit(1);
    }
}

bool OwnCredentials(struct feather_credentials* credentials)
{
    return feather_credentials(credentials) == 0;
}

bool StatusRights(uint64_t process, uint64_t* rights)
{
    char path[48];
    snprintf(path, sizeof(path), "/proc/%llu/status", static_cast<unsigned long long>(process));
    FILE* file = fopen(path, "r");
    if (file == nullptr)
    {
        return false;
    }
    char line[96];
    bool found = false;
    while (!found && fgets(line, sizeof(line), file) != nullptr)
    {
        constexpr char Key[] = "Rights:\t0x";
        if (strncmp(line, Key, sizeof(Key) - 1) == 0)
        {
            *rights = strtoull(line + sizeof(Key) - 1, nullptr, 16);
            found = true;
        }
    }
    fclose(file);
    return found;
}

socklen_t LocalAddress(sockaddr_un* address, const char* name)
{
    memset(address, 0, sizeof(*address));
    address->sun_family = AF_UNIX;
    const size_t length = strlen(name);
    memcpy(address->sun_path + 1, name, length);
    return static_cast<socklen_t>(offsetof(sockaddr_un, sun_path) + 1 + length);
}

sockaddr_in RemoteAddress(uint16_t port)
{
    sockaddr_in address = {};
    address.sin_family = AF_INET;
    address.sin_port = htons(port);
    inet_pton(AF_INET, "10.0.2.2", &address.sin_addr);
    return address;
}

bool ReadText(const char* path, char* buffer, size_t capacity)
{
    FILE* file = fopen(path, "r");
    if (file == nullptr)
    {
        return false;
    }
    const size_t length = fread(buffer, 1, capacity - 1, file);
    buffer[length] = '\0';
    fclose(file);
    return true;
}

void RefusedWithoutRights(uint64_t sleeper)
{
    struct feather_credentials own = {};
    Require(OwnCredentials(&own) && own.user == TestUser && own.real_user == TestUser &&
                own.rights == 0,
            "the child is not user 1000 with no rights");

    RequireError(User::Shutdown(User::ShutdownPowerOff), User::SyscallErrorNotPermitted,
                 "Shutdown power off");
    RequireError(User::Shutdown(User::ShutdownRestart), User::SyscallErrorNotPermitted,
                 "Shutdown restart");
    RequireError(User::SetClock(User::ReadClock()), User::SyscallErrorNotPermitted, "SetClock");
    RequireError(User::Mount("none", "/tmp/sectest-no-mount", "nosuchfs", 0),
                 User::SyscallErrorNotPermitted, "Mount");
    RequireError(User::Unmount("/home/no-such-mount-point"), User::SyscallErrorNotPermitted,
                 "Unmount");
    RequireError(User::Eject("nosuchdisk"), User::SyscallErrorNotPermitted, "Eject");
    RequireError(User::ExchangeNetworkSettings(nullptr, nullptr, 1), User::SyscallErrorNotPermitted,
                 "changing network settings");

    RequireErrno(open("/dev/fb0", O_RDONLY), EPERM, "opening /dev/fb0");
    RequireErrno(open("/dev/mouse", O_RDONLY), EPERM, "opening /dev/mouse");

    sockaddr_un name;
    socklen_t length = LocalAddress(&name, "feather-sectest");
    int local = socket(AF_UNIX, SOCK_STREAM, 0);
    Require(local >= 0, "local socket");
    RequireErrno(bind(local, reinterpret_cast<sockaddr*>(&name), length), EPERM,
                 "bind of a feather- name");
    length = LocalAddress(&name, "feather-user-sectest");
    RequireErrno(bind(local, reinterpret_cast<sockaddr*>(&name), length), EPERM,
                 "bind of a feather-user- name");
    length = LocalAddress(&name, "sectest-ordinary");
    RequireErrno(bind(local, reinterpret_cast<sockaddr*>(&name), length), EPERM,
                 "bind of an ordinary name without Ipc");
    RequireErrno(connect(local, reinterpret_cast<sockaddr*>(&name), length), EPERM,
                 "connect to an ordinary name without Ipc");
    close(local);

    const sockaddr_in remote = RemoteAddress(80);
    const int stream = socket(AF_INET, SOCK_STREAM, 0);
    const int datagram = socket(AF_INET, SOCK_DGRAM, 0);
    Require(stream >= 0 && datagram >= 0, "IP sockets");
    RequireErrno(connect(stream, reinterpret_cast<const sockaddr*>(&remote), sizeof(remote)), EPERM,
                 "connect without NetClient");
    RequireErrno(
        sendto(datagram, "x", 1, 0, reinterpret_cast<const sockaddr*>(&remote), sizeof(remote)),
        EPERM, "sendto without NetClient");
    sockaddr_in local_port = {};
    local_port.sin_family = AF_INET;
    local_port.sin_port = htons(8080);
    RequireErrno(bind(stream, reinterpret_cast<sockaddr*>(&local_port), sizeof(local_port)), EPERM,
                 "bind to a port without NetServer");
    local_port.sin_port = 0;
    RequireErrno(bind(stream, reinterpret_cast<sockaddr*>(&local_port), sizeof(local_port)), EPERM,
                 "bind to port 0 with neither right");
    RequireErrno(listen(stream, 1), EPERM, "listen without NetServer");
    close(stream);
    close(datagram);

    RequireErrno(kill(1, SIGTERM), EPERM, "kill of init");
    RequireErrno(kill(static_cast<pid_t>(sleeper), SIGKILL), EPERM,
                 "kill of a uid 0 process of the group");
    RequireErrno(kill(getppid(), SIGUSR1), EPERM, "kill of the uid 0 parent");

    RequireError(User::WriteCharacter('!'), User::SyscallErrorNotPermitted,
                 "WriteCharacter by a user");
    // Without a session no terminal is left either; the leader child asks the same again.
    const uint64_t leader = User::Spawn("sectest child leader", User::SpawnSessionLeader);
    Require(!User::IsSyscallError(leader) && WaitFor(leader) == 0,
            "the session-leader child could not shut down, or ended badly");
    Require(setsid() > 0, "setsid");
    RequireError(User::Shutdown(User::ShutdownPowerOff), User::SyscallErrorNotPermitted,
                 "Shutdown after setsid");
    RequireError(User::WriteCharacter('!'), User::SyscallErrorNotPermitted,
                 "WriteCharacter after setsid");
}

volatile int signals_seen = 0;

void CountSignal(int)
{
    signals_seen = signals_seen + 1;
}

// kill(0) skips the uid 0 parent that shares the group.
void GroupKill()
{
    signal(SIGUSR1, CountSignal);
    Require(User::ProcessGroup(User::ParentProcessId()) == User::ProcessGroup(0),
            "the child is not in its parent's group");
    Require(kill(0, SIGUSR1) == 0, "kill(0) reached nobody");
    User::Sleep(50);
    Require(signals_seen == 1, "the child did not get its own signal exactly once");
}

void LeaderShutdown()
{
    Require(User::Shutdown(User::ShutdownPowerOff) == User::SyscallErrorNotPermitted,
            "a session-leader child of a user shut down");
}

constexpr uint64_t Dropped = User::RightService | User::RightIdentity;
constexpr uint64_t Chain[] = {
    User::RightService | User::RightSignal | User::RightMount | User::RightNetClient |
        User::RightIpc | User::RightTime,
    User::RightSignal | User::RightMount | User::RightNetClient | User::RightIpc,
    User::RightNetClient | User::RightIpc,
};
constexpr int Generations = sizeof(Chain) / sizeof(Chain[0]);

[[noreturn]] void Generation(int depth, uint64_t parent_rights)
{
    const uint64_t mine = Chain[depth];
    struct feather_credentials own = {};
    uint64_t status_rights = 0;
    Require(OwnCredentials(&own) && own.user == TestUser && own.rights == mine,
            "a generation has other rights than it was given");
    Require((mine & ~parent_rights) == 0, "a generation has a right its parent lacks");
    Require(StatusRights(User::ProcessId(), &status_rights) && status_rights == mine,
            "/proc status shows other rights than the credentials");

    // Nothing asked for beyond its own rights, or Identity, is given, and no process is made.
    User::SpawnRequest more = {};
    more.flags = User::SpawnSetRights;
    more.rights = mine | User::RightPower;
    RequireError(User::SpawnWith("sectest child nop", &more), User::SyscallErrorNotPermitted,
                 "SpawnWith with a right the parent lacks");
    more.rights = mine | User::RightIdentity;
    RequireError(User::SpawnWith("sectest child nop", &more), User::SyscallErrorNotPermitted,
                 "SpawnWith with Identity");
    if (depth > 0)
    {
        more.rights = Chain[depth - 1];
        RequireError(User::SpawnWith("sectest child nop", &more), User::SyscallErrorNotPermitted,
                     "SpawnWith with the rights of the generation before");
    }
    User::SpawnRequest other = {};
    other.flags = User::SpawnSetIdentity;
    other.user = 0;
    other.group = 0;
    RequireError(User::SpawnWith("sectest child nop", &other), User::SyscallErrorNotPermitted,
                 "SpawnWith to uid 0");
    other.user = TestUser + 1;
    other.group = TestUser + 1;
    RequireError(User::SpawnWith("sectest child nop", &other), User::SyscallErrorNotPermitted,
                 "SpawnWith to another user");
    Require(feather_restrict(parent_rights | mine) == 0 && OwnCredentials(&own) &&
                own.rights == mine,
            "Restrict gave rights back");

    // A plain Spawn passes the rights on, minus Service and Identity (D14).
    char line[64];
    snprintf(line, sizeof(line), "sectest child plain %llx",
             static_cast<unsigned long long>(mine & ~Dropped));
    uint64_t child = User::Spawn(line);
    Require(!User::IsSyscallError(child) && WaitFor(child) == 0, "the plain Spawn child failed");

    if (depth + 1 < Generations)
    {
        User::SpawnRequest next = {};
        next.flags = User::SpawnSetRights;
        next.rights = Chain[depth + 1];
        snprintf(line, sizeof(line), "sectest child generation %d %llx", depth + 1,
                 static_cast<unsigned long long>(mine));
        child = User::SpawnWith(line, &next);
        Require(!User::IsSyscallError(child) && WaitFor(child) == 0, "the next generation failed");
    }
    exit(0);
}

[[noreturn]] void PlainChild(uint64_t expected)
{
    struct feather_credentials own = {};
    Require(OwnCredentials(&own) && own.user == TestUser && own.rights == expected &&
                (own.rights & Dropped) == 0,
            "a plain Spawn child has other rights than its parent minus Service and Identity");
    sockaddr_un name;
    const socklen_t length = LocalAddress(&name, "feather-user-sectest");
    const int local = socket(AF_UNIX, SOCK_STREAM, 0);
    Require(local >= 0, "local socket");
    RequireErrno(bind(local, reinterpret_cast<sockaddr*>(&name), length), EPERM,
                 "a plain Spawn child bound a feather-user- name");
    exit(0);
}

constexpr int InheritedLimit = 3;
constexpr int DescriptorsChecked = 40;

[[noreturn]] void LimitedChild(int expected)
{
    for (int descriptor = 0; descriptor < DescriptorsChecked; ++descriptor)
    {
        const bool open = fcntl(descriptor, F_GETFD) != -1;
        if (open != (descriptor < expected))
        {
            printf("sectest: %s: descriptor %d is %s, with a limit of %d\n", command, descriptor,
                   open ? "open" : "closed", expected);
            exit(1);
        }
    }
    exit(0);
}

[[noreturn]] void TestUserSpawns()
{
    uint64_t previous = User::ProcessId();
    for (int round = 0; round < SpawnCount; ++round)
    {
        const uint64_t child = User::Spawn("sectest child nop");
        Require(!User::IsSyscallError(child), "Spawn failed");
        Require(child > previous, "a process ID did not rise");
        Require(WaitFor(child) == 0, "a child did not exit cleanly");
        Require(kill(static_cast<pid_t>(child), 0) == -1 && errno == ESRCH,
                "kill of an exited process was not ESRCH");
        previous = child;
    }
    exit(0);
}

void CheckT17()
{
    command = "t17";
    char mounts[2048];
    char mounts_after[2048];
    User::NetworkSettings before = {};
    User::NetworkSettings after = {};
    const bool have_mounts = ReadText("/proc/mounts", mounts, sizeof(mounts));
    const bool have_network =
        !User::IsSyscallError(User::ExchangeNetworkSettings(nullptr, &before, 0));
    const uint64_t clock_before = User::ReadClock();

    const uint64_t sleeper = User::Spawn("sleep 60");
    Require(!User::IsSyscallError(sleeper), "could not start the uid 0 bystander");
    signals_seen = 0;
    signal(SIGUSR1, CountSignal);

    char line[64];
    snprintf(line, sizeof(line), "sectest child ops %llu",
             static_cast<unsigned long long>(sleeper));
    RunAsUser(line, 0, "the child without rights");
    RunAsUser("sectest child group", 0, "the child in this group");

    Require(signals_seen == 0, "a user's kill(0) reached its uid 0 parent");
    Require(kill(static_cast<pid_t>(sleeper), 0) == 0, "the uid 0 bystander is gone");
    struct stat status;
    Require(stat("/proc/1/status", &status) == 0, "init is gone");
    Require(!have_mounts || (ReadText("/proc/mounts", mounts_after, sizeof(mounts_after)) &&
                             strcmp(mounts, mounts_after) == 0),
            "the mounts changed");
    const uint64_t clock_after = User::ReadClock();
    Require(clock_after >= clock_before && clock_after - clock_before < 60ULL * 1000000000ULL,
            "the clock changed");
    if (have_network)
    {
        Require(!User::IsSyscallError(User::ExchangeNetworkSettings(nullptr, &after, 0)) &&
                    memcmp(&before, &after, sizeof(before)) == 0,
                "the network settings changed");
    }
    kill(static_cast<pid_t>(sleeper), SIGKILL);
    WaitFor(sleeper);
    puts("sectest: t17 ok, operations that name a right are refused to a user without it and "
         "change nothing");
}

void CheckT18()
{
    command = "t18";
    char line[64];
    snprintf(line, sizeof(line), "sectest child generation 0 %llx",
             static_cast<unsigned long long>(User::RightsAll));
    RunAsUser(line, Chain[0], "the first generation");
    puts("sectest: t18 ok, three generations each narrower, no way back by Spawn, SpawnWith or "
         "Restrict, Service and Identity dropped by a plain Spawn");
}

void CheckT19()
{
    command = "t19";
    int pair[2] = {-1, -1};
    Require(socketpair(AF_UNIX, SOCK_STREAM, 0, pair) == 0, "socketpair");
    const int file = open("/proc/meminfo", O_RDONLY);
    Require(file >= 0, "open /proc/meminfo");
    Require(open("/dev/mouse", O_RDONLY) >= 0, "open /dev/mouse");

    char line[64];
    snprintf(line, sizeof(line), "sectest child limited %d", InheritedLimit);
    uint64_t child =
        StartAsUser(line, User::RightsAll & ~Dropped, User::SpawnLimitDescriptors, InheritedLimit);
    Require(!User::IsSyscallError(child), "could not start the limited child");
    Require(WaitFor(child) == 0, "the child with a limit of 3 holds more than 0 to 2");

    child = StartAsUser("sectest child limited 0", User::RightsAll & ~Dropped,
                        User::SpawnLimitDescriptors, 0);
    Require(!User::IsSyscallError(child), "could not start the child with no descriptors");
    Require(WaitFor(child) == 0, "the child with a limit of 0 holds descriptors");
    puts("sectest: t19 ok, a child started with SpawnLimitDescriptors holds only the descriptors "
         "below the limit");
}

void CheckT23()
{
    command = "t23";
    RunAsUser("sectest child spawns", 0, "the spawning child");
    puts("sectest: t23 ok, 1000 spawns gave rising process IDs and a kill of each exited ID was "
         "ESRCH");
}

void CheckList()
{
    puts("sectest: covered T17 refusals without a right (shutdown also through setsid and a "
         "session-leader child, clock, mounts, network settings, /dev/fb0 and /dev/mouse, names, "
         "IP sockets, kill, WriteCharacter), T18 generations, T19 SpawnLimitDescriptors, T23 "
         "process IDs");
    puts("sectest: not covered /proc/1/maps and every file rule (file modes are not enforced "
         "yet), views and descriptors passed across views (S4), Force Quit (S7)");
}

constexpr char Help[] =
    "usage: sectest t17|t18|t19|t23|list\n"
    "Runs checks of the security design as user 1000, started with SpawnWith: t17 the calls a\n"
    "right guards are refused without it, t18 three generations of narrower rights, t19 the\n"
    "descriptors a limited child gets, t23 a thousand spawns with rising process IDs; list names\n"
    "what is covered. Other arguments are the children these start.";

} // namespace

int main(int argc, char** argv)
{
    if (User::HelpRequested(argc, argv))
    {
        puts(Help);
        return 0;
    }
    if (argc >= 3 && strcmp(argv[1], "child") == 0)
    {
        command = argv[2];
        const char* const kind = argv[2];
        if (strcmp(kind, "nop") == 0)
        {
            return 0;
        }
        if (strcmp(kind, "ops") == 0 && argc == 4)
        {
            RefusedWithoutRights(strtoull(argv[3], nullptr, 10));
            return 0;
        }
        if (strcmp(kind, "group") == 0)
        {
            GroupKill();
            return 0;
        }
        if (strcmp(kind, "leader") == 0)
        {
            LeaderShutdown();
            return 0;
        }
        if (strcmp(kind, "generation") == 0 && argc == 5)
        {
            const long depth = strtol(argv[3], nullptr, 10);
            Require(depth >= 0 && depth < Generations, "bad generation");
            Generation(static_cast<int>(depth), strtoull(argv[4], nullptr, 16));
        }
        if (strcmp(kind, "plain") == 0 && argc == 4)
        {
            PlainChild(strtoull(argv[3], nullptr, 16));
        }
        if (strcmp(kind, "limited") == 0 && argc == 4)
        {
            LimitedChild(static_cast<int>(strtol(argv[3], nullptr, 10)));
        }
        if (strcmp(kind, "spawns") == 0)
        {
            TestUserSpawns();
        }
        puts("usage: sectest t17|t18|t19|t23|list");
        return 1;
    }
    if (argc == 2 && strcmp(argv[1], "t17") == 0)
    {
        CheckT17();
        return 0;
    }
    if (argc == 2 && strcmp(argv[1], "t18") == 0)
    {
        CheckT18();
        return 0;
    }
    if (argc == 2 && strcmp(argv[1], "t19") == 0)
    {
        CheckT19();
        return 0;
    }
    if (argc == 2 && strcmp(argv[1], "t23") == 0)
    {
        CheckT23();
        return 0;
    }
    if (argc == 2 && strcmp(argv[1], "list") == 0)
    {
        CheckList();
        return 0;
    }
    puts("usage: sectest t17|t18|t19|t23|list");
    return 1;
}
