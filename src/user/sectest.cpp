#include "command_line.h"
#include "process.h"
#include "syscall.h"

#include <arpa/inet.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <featheros/security.h>
#include <netinet/in.h>
#include <signal.h>
#include <spawn.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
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

    // Both are 0600 root: the mode refuses a user before the Seat right is asked.
    RequireErrno(open("/dev/fb0", O_RDONLY), EACCES, "opening /dev/fb0");
    RequireErrno(open("/dev/mouse", O_RDONLY), EACCES, "opening /dev/mouse");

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

constexpr uint64_t RaisedPages = 65536;
constexpr size_t LargeHeap = 80U << 20;

uint64_t StatusPageLimit()
{
    FILE* file = fopen("/proc/self/status", "r");
    Require(file != nullptr, "open /proc/self/status");
    char line[96];
    uint64_t limit = 0;
    constexpr char Key[] = "PageLimit:\t";
    while (fgets(line, sizeof(line), file) != nullptr)
    {
        if (strncmp(line, Key, sizeof(Key) - 1) == 0)
        {
            limit = strtoull(line + sizeof(Key) - 1, nullptr, 10);
        }
    }
    fclose(file);
    return limit;
}

// More than the default page limit holds, so it fits only under a raised one.
[[noreturn]] void PageLimitChild(uint64_t expected, bool spawn_plain)
{
    Require(StatusPageLimit() == expected, "/proc/self/status shows another page limit");
    void* large = malloc(LargeHeap);
    Require((large != nullptr) == (expected > User::DefaultPageLimit),
            "80 MiB of heap did not follow the page limit");
    free(large);
    if (spawn_plain)
    {
        char line[64];
        snprintf(line, sizeof(line), "sectest child pagelimit %llu 0",
                 static_cast<unsigned long long>(User::DefaultPageLimit));
        const uint64_t child = User::Spawn(line);
        Require(!User::IsSyscallError(child), "could not start a plain child");
        Require(WaitFor(child) == 0, "a plain child inherited the raised page limit");
    }
    exit(0);
}

uint64_t SpawnNopWithPages(uint64_t pages)
{
    User::SpawnRequest request = {};
    request.page_limit = static_cast<uint32_t>(pages);
    const uint64_t child = User::SpawnWith("sectest child nop", &request);
    return User::IsSyscallError(child) ? child : WaitFor(child);
}

// As user 1000 without Identity.
[[noreturn]] void PageUserChild()
{
    Require(SpawnNopWithPages(0) == 0, "a page limit of 0 was refused");
    Require(SpawnNopWithPages(User::DefaultPageLimit) == 0, "the default page limit was refused");
    RequireError(SpawnNopWithPages(User::DefaultPageLimit + 1), User::SyscallErrorNotPermitted,
                 "a raised page limit without Identity");
    RequireError(SpawnNopWithPages(User::MaximumPageLimit + 1), User::SyscallErrorInvalidArgument,
                 "a page limit above the ceiling");
    posix_spawnattr_t attributes;
    posix_spawnattr_init(&attributes);
    Require(posix_spawnattr_setpagelimit_np(&attributes, User::MaximumPageLimit + 1) == EINVAL,
            "posix_spawnattr_setpagelimit_np took a limit above the ceiling");
    Require(posix_spawnattr_setpagelimit_np(&attributes, RaisedPages) == 0,
            "posix_spawnattr_setpagelimit_np");
    char program[] = "sectest";
    char child_word[] = "child";
    char nop[] = "nop";
    char* arguments[] = {program, child_word, nop, nullptr};
    pid_t child = 0;
    Require(posix_spawn(&child, "sectest", nullptr, &attributes, arguments, environ) == EPERM,
            "posix_spawn with a raised page limit without Identity was not EPERM");
    posix_spawnattr_destroy(&attributes);
    exit(0);
}

// As user 1000 with Pages and without Identity.
[[noreturn]] void PageSpawnChild()
{
    Require(SpawnNopWithPages(User::MaximumPageLimit) == 0,
            "a raised page limit with Pages and without Identity was refused");
    RequireError(SpawnNopWithPages(User::MaximumPageLimit + 1), User::SyscallErrorInvalidArgument,
                 "a page limit above the ceiling with Pages");
    exit(0);
}

[[noreturn]] void EnvironmentChild(long count, long bytes)
{
    long seen = 0;
    long size = 1;
    for (char** entry = environ; *entry != nullptr; ++entry)
    {
        char name[8];
        snprintf(name, sizeof(name), "E%03ld=", seen);
        const size_t length = strlen(*entry);
        Require(strncmp(*entry, name, 5) == 0 && strspn(*entry + 5, "x") == length - 5,
                "a variable arrived changed");
        seen += 1;
        size += static_cast<long>(length) + 1;
    }
    Require(seen == count && size == bytes, "the environment arrived changed");
    exit(0);
}

char large_environment[User::MaximumEnvironmentSize + 64];

// count variables "Ennn=xx...", the last one shortened so the block is exactly bytes long.
size_t FillEnvironment(int count, size_t bytes)
{
    const size_t each = (bytes - 1) / static_cast<size_t>(count);
    size_t used = 0;
    for (int index = 0; index < count; ++index)
    {
        const size_t length = index + 1 < count ? each : bytes - 1 - used;
        snprintf(large_environment + used, 6, "E%03d=", index);
        memset(large_environment + used + 5, 'x', length - 6);
        large_environment[used + length - 1] = '\0';
        used += length;
    }
    large_environment[used] = '\0';
    return used + 1;
}

void CheckEnvironmentLimits()
{
    constexpr int Variables = User::MaximumEnvironmentVariables;
    constexpr size_t Bytes = User::MaximumEnvironmentSize;
    Require(FillEnvironment(Variables, Bytes) == Bytes, "the full environment block");
    char line[64];
    snprintf(line, sizeof(line), "sectest child environment %d %zu", Variables, Bytes);
    uint64_t child = User::Spawn(line, 0, large_environment);
    Require(!User::IsSyscallError(child), "a full environment was refused");
    Require(WaitFor(child) == 0, "a full environment arrived changed");

    char* variables[Variables + 2];
    size_t offset = 0;
    for (int index = 0; index < Variables; ++index)
    {
        variables[index] = large_environment + offset;
        offset += strlen(large_environment + offset) + 1;
    }
    variables[Variables] = nullptr;
    char program[] = "sectest";
    char child_word[] = "child";
    char kind[] = "environment";
    char count_text[16];
    char bytes_text[16];
    snprintf(count_text, sizeof(count_text), "%d", Variables);
    snprintf(bytes_text, sizeof(bytes_text), "%zu", Bytes);
    char* arguments[] = {program, child_word, kind, count_text, bytes_text, nullptr};
    pid_t spawned = 0;
    Require(posix_spawn(&spawned, "sectest", nullptr, nullptr, arguments, variables) == 0,
            "posix_spawn with a full environment");
    int status = 0;
    Require(waitpid(spawned, &status, 0) == spawned && WIFEXITED(status) &&
                WEXITSTATUS(status) == 0,
            "a full environment through posix_spawn arrived changed");

    char extra[] = "Z=1";
    variables[Variables] = extra;
    variables[Variables + 1] = nullptr;
    Require(posix_spawn(&spawned, "sectest", nullptr, nullptr, arguments, variables) == E2BIG,
            "posix_spawn with one variable too many was not E2BIG");

    FillEnvironment(Variables + 1, Bytes / 2);
    RequireError(User::Spawn("sectest child nop", 0, large_environment),
                 User::SyscallErrorInvalidArgument, "an environment with too many variables");
    FillEnvironment(Variables, Bytes + 1);
    RequireError(User::Spawn("sectest child nop", 0, large_environment),
                 User::SyscallErrorInvalidArgument, "an environment one byte too long");
}

[[noreturn]] void ArgumentsChild(int argc, char** argv)
{
    long length = -1;
    for (int index = 0; index < argc; ++index)
    {
        length += static_cast<long>(strlen(argv[index])) + 1;
    }
    Require(argc == strtol(argv[3], nullptr, 10) && length == strtol(argv[4], nullptr, 10),
            "the arguments arrived changed");
    exit(0);
}

char argument_text[User::MaximumCommandLineLength + 2];

// "sectest child arguments 128 16383" and filler words, so the line is exactly the longest the
// kernel takes, in the most words it takes.
void CheckArgumentLimits()
{
    constexpr size_t Count = User::MaximumArgumentCount;
    constexpr size_t Length = User::MaximumCommandLineLength - 1;
    int used = snprintf(argument_text, sizeof(argument_text), "sectest child arguments %zu %zu",
                        Count, Length);
    char* words[Count + 2];
    constexpr size_t Fixed = 5;
    const size_t each = (Length - static_cast<size_t>(used)) / (Count - Fixed);
    size_t at = static_cast<size_t>(used);
    for (size_t index = Fixed; index < Count; ++index)
    {
        const size_t size = index + 1 < Count ? each : Length - at;
        argument_text[at] = ' ';
        memset(argument_text + at + 1, 'a', size - 1);
        at += size;
    }
    argument_text[at] = '\0';
    Require(at == Length, "the longest command line");
    const uint64_t child = User::Spawn(argument_text, 0, nullptr);
    Require(!User::IsSyscallError(child), "a 16 KiB command line of 128 words was refused");
    Require(WaitFor(child) == 0, "a 16 KiB command line arrived changed");

    char* cursor = argument_text;
    for (size_t index = 0; index < Count; ++index)
    {
        words[index] = cursor;
        if (index + 1 < Count)
        {
            cursor = strchr(cursor, ' ');
            *cursor++ = '\0';
        }
    }
    words[Count] = nullptr;
    pid_t spawned = 0;
    Require(posix_spawn(&spawned, "sectest", nullptr, nullptr, words, environ) == 0,
            "posix_spawn with 128 arguments");
    int status = 0;
    Require(waitpid(spawned, &status, 0) == spawned && WIFEXITED(status) &&
                WEXITSTATUS(status) == 0,
            "128 arguments through posix_spawn arrived changed");
    char extra[] = "z";
    words[Count] = extra;
    words[Count + 1] = nullptr;
    Require(posix_spawn(&spawned, "sectest", nullptr, nullptr, words, environ) == E2BIG,
            "posix_spawn with 129 arguments was not E2BIG");

    memset(argument_text, 'a', Length + 1);
    memcpy(argument_text, "sectest child nop ", 18);
    argument_text[Length + 1] = '\0';
    RequireError(User::Spawn(argument_text, 0, nullptr), User::SyscallErrorInvalidArgument,
                 "a command line one character too long");
    used = snprintf(argument_text, sizeof(argument_text), "sectest child nop");
    for (size_t index = 3; index <= Count; ++index)
    {
        used +=
            snprintf(argument_text + used, sizeof(argument_text) - static_cast<size_t>(used), " a");
    }
    RequireError(User::Spawn(argument_text, 0, nullptr), User::SyscallErrorInvalidArgument,
                 "a command line of 129 words");
}

void CheckPages()
{
    command = "pages";
    RunAsUser("sectest child pageuser", User::RightsAll & ~(Dropped | User::RightPages),
              "a user's spawns with page limits");
    RunAsUser("sectest child pagespawn", User::RightsAll & ~Dropped,
              "a user with Pages spawning with a raised page limit");

    char line[64];
    snprintf(line, sizeof(line), "sectest child pagelimit %llu 1",
             static_cast<unsigned long long>(User::MaximumPageLimit));
    User::SpawnRequest request = {};
    request.page_limit = User::MaximumPageLimit;
    uint64_t child = User::SpawnWith(line, &request);
    Require(!User::IsSyscallError(child), "a raised page limit with Identity was refused");
    Require(WaitFor(child) == 0, "the child with the highest page limit");

    posix_spawnattr_t attributes;
    posix_spawnattr_init(&attributes);
    Require(posix_spawnattr_setpagelimit_np(&attributes, RaisedPages) == 0,
            "posix_spawnattr_setpagelimit_np");
    char program[] = "sectest";
    char child_word[] = "child";
    char kind[] = "pagelimit";
    char pages[16];
    char plain[] = "0";
    snprintf(pages, sizeof(pages), "%llu", static_cast<unsigned long long>(RaisedPages));
    char* arguments[] = {program, child_word, kind, pages, plain, nullptr};
    pid_t spawned = 0;
    Require(posix_spawn(&spawned, "sectest", nullptr, &attributes, arguments, environ) == 0,
            "posix_spawn with a raised page limit");
    posix_spawnattr_destroy(&attributes);
    int status = 0;
    Require(waitpid(spawned, &status, 0) == spawned && WIFEXITED(status) &&
                WEXITSTATUS(status) == 0,
            "the child of posix_spawnattr_setpagelimit_np");

    snprintf(line, sizeof(line), "sectest child pagelimit %llu 0",
             static_cast<unsigned long long>(User::DefaultPageLimit));
    child = User::Spawn(line);
    Require(!User::IsSyscallError(child), "a plain child");
    Require(WaitFor(child) == 0, "a plain child has another page limit");

    CheckEnvironmentLimits();
    CheckArgumentLimits();
    puts("sectest: pages ok, a page limit above the default needs Identity, has a ceiling and is "
         "not inherited, and a full environment of 128 variables in 16 KiB and a command line of "
         "128 words in 16 KiB arrive whole");
}

constexpr size_t DeepStackBytes = 4U << 20;
constexpr size_t StackFrameBytes = 4096;
constexpr size_t HalfGibibyte = 512U << 20;
// Room above the heap for the image, the touched stack, the arguments and the page tables.
constexpr uint64_t HeadroomPages = 4096;
constexpr uint64_t HalfGibibytePages = HalfGibibyte / 4096 + HeadroomPages;
constexpr size_t NearCeilingHeap = (User::MaximumPageLimit - HeadroomPages) * 4096;
constexpr int HeadroomVariables = 64;
constexpr size_t HeadroomEnvironment = 8192;

// Each frame keeps its buffer live across the call, so the depth cannot fold into a loop.
size_t Recurse(size_t depth)
{
    volatile char frame[StackFrameBytes];
    frame[0] = static_cast<char>(depth);
    frame[StackFrameBytes - 1] = static_cast<char>(depth);
    const size_t below = depth == 0 ? 0 : Recurse(depth - 1);
    return below + (frame[0] == frame[StackFrameBytes - 1] ? 1 : 0);
}

[[noreturn]] void LargeHeapChild(bool near_ceiling)
{
    if (near_ceiling)
    {
        // Giving it back makes the kernel list every frame at once, about 2 MiB of kernel heap.
        void* start = sbrk(static_cast<intptr_t>(NearCeilingHeap));
        Require(start != reinterpret_cast<void*>(-1), "sbrk just under the highest page limit");
        static_cast<volatile char*>(start)[NearCeilingHeap - 1] = 1;
        Require(sbrk(-static_cast<intptr_t>(NearCeilingHeap)) != reinterpret_cast<void*>(-1),
                "giving back a heap just under the highest page limit");
        exit(0);
    }
    auto* large = static_cast<volatile char*>(malloc(HalfGibibyte));
    Require(large != nullptr, "512 MiB of heap under a raised page limit");
    large[0] = 1;
    large[HalfGibibyte - 1] = 1;
    free(const_cast<char*>(large));
    exit(0);
}

int SpawnLargeHeap(uint64_t pages)
{
    posix_spawnattr_t attributes;
    posix_spawnattr_init(&attributes);
    Require(posix_spawnattr_setpagelimit_np(&attributes, pages) == 0,
            "posix_spawnattr_setpagelimit_np");
    char program[] = "sectest";
    char child_word[] = "child";
    char kind[] = "largeheap";
    char ceiling[] = "0";
    char* arguments[] = {program, child_word, kind, ceiling, nullptr};
    pid_t spawned = 0;
    const int result = posix_spawn(&spawned, "sectest", nullptr, &attributes, arguments, environ);
    posix_spawnattr_destroy(&attributes);
    if (result != 0)
    {
        return result;
    }
    int status = 0;
    Require(waitpid(spawned, &status, 0) == spawned && WIFEXITED(status) &&
                WEXITSTATUS(status) == 0,
            "the child with 512 MiB of heap");
    return 0;
}

// uid 0 still, but without Identity and Pages.
[[noreturn]] void LargeHeapRefusedChild()
{
    Require(SpawnLargeHeap(HalfGibibytePages) == EPERM,
            "a 512 MiB page limit without Identity or Pages was not EPERM");
    exit(0);
}

void CheckHeadroom()
{
    command = "headroom";
    Require(Recurse(DeepStackBytes / StackFrameBytes) != 0, "the deep recursion");

    Require(SpawnLargeHeap(HalfGibibytePages) == 0, "a 512 MiB page limit with Identity");
    User::SpawnRequest request = {};
    request.flags = User::SpawnSetRights;
    request.rights = User::RightsAll & ~(User::RightIdentity | User::RightPages);
    uint64_t child = User::SpawnWith("sectest child largerefused", &request);
    Require(!User::IsSyscallError(child), "could not start a child without Identity");
    Require(WaitFor(child) == 0, "the child without Identity");

    request = {};
    request.page_limit = User::MaximumPageLimit;
    child = User::SpawnWith("sectest child largeheap 1", &request);
    Require(!User::IsSyscallError(child), "the highest page limit was refused");
    Require(WaitFor(child) == 0, "the child just under the highest page limit");

    Require(FillEnvironment(HeadroomVariables, HeadroomEnvironment) == HeadroomEnvironment,
            "the 8 KiB environment block");
    char line[64];
    snprintf(line, sizeof(line), "sectest child environment %d %zu", HeadroomVariables,
             HeadroomEnvironment);
    child = User::Spawn(line, 0, large_environment);
    Require(!User::IsSyscallError(child), "an 8 KiB environment was refused");
    Require(WaitFor(child) == 0, "an 8 KiB environment arrived changed");

    CheckArgumentLimits();
    puts("sectest: headroom ok, 4 MiB of recursion on the main stack, 512 MiB of heap under a "
         "page limit that needs Identity, a heap just under the 1 GiB ceiling given back, an 8 KiB "
         "environment and a 16 KiB command line of 128 words arrived whole");
}

constexpr char HomeFile[] = "/home/feather/sectest-file";
constexpr char HomeLink[] = "/home/feather/sectest-link";
constexpr char RaceName[] = "/tmp/sectest-x";
constexpr char RaceStaged[] = "/tmp/sectest-x.new";
constexpr char RaceMarker[] = "sectest-own-file\n";
constexpr int RaceMinimum = 2000;
constexpr int RaceLimit = 200000;
constexpr long RaceSeconds = 60;
constexpr int RacePoll = 64;

void FilesChild()
{
    int descriptor = open("/etc/shadow", O_RDONLY);
    RequireErrno(descriptor, EACCES, "a user opened the 0600 uid 0 /etc/shadow");
    descriptor = open("/bin/ls", O_WRONLY);
    RequireErrno(descriptor, EACCES, "a user opened /bin/ls for writing");
    descriptor = open("/etc/init.d/sectest-added", O_WRONLY | O_CREAT, 0644);
    if (descriptor >= 0)
    {
        close(descriptor);
        unlink("/etc/init.d/sectest-added");
    }
    RequireErrno(descriptor, EACCES, "a user added a file to /etc/init.d");

    unlink(HomeFile);
    umask(022);
    descriptor = open(HomeFile, O_WRONLY | O_CREAT | O_EXCL, 0666);
    Require(descriptor >= 0, "a user could not create a file in its home");
    Require(write(descriptor, "x", 1) == 1, "a user could not write its file");
    struct stat status;
    Require(fstat(descriptor, &status) == 0, "fstat of the new file");
    close(descriptor);
    Require(status.st_uid == TestUser && status.st_gid == TestUser,
            "the new file is not owned by 1000:1000");
    Require((status.st_mode & 07777) == 0644, "the new file is not 0644");
    Require(unlink(HomeFile) == 0, "a user could not remove its file");
}

void LinksChild()
{
    unlink(HomeLink);
    unlink(HomeFile);
    RequireErrno(link("/etc/shadow", HomeLink), EPERM, "a user linked /etc/shadow into its home");
    const int descriptor = open(HomeFile, O_WRONLY | O_CREAT | O_EXCL, 0644);
    Require(descriptor >= 0, "a user could not create a file in its home");
    close(descriptor);
    Require(link(HomeFile, HomeLink) == 0, "a user could not link its own file");
    Require(unlink(HomeLink) == 0 && unlink(HomeFile) == 0, "a user could not remove its links");
    const struct timespec stamp[2] = {{1000000000, 0}, {1000000000, 0}};
    RequireErrno(utimensat(AT_FDCWD, "/etc/shadow", stamp, 0), EPERM,
                 "a user set explicit times on /etc/shadow");
    RequireErrno(utimensat(AT_FDCWD, "/etc/shadow", nullptr, 0), EACCES,
                 "a user set the times of /etc/shadow to now without write access");
}

[[noreturn]] void SwapChild()
{
    for (bool to_link = false;; to_link = !to_link)
    {
        unlink(RaceStaged);
        if (to_link)
        {
            Require(symlink("/etc/shadow", RaceStaged) == 0, "the swapper could not make a link");
        }
        else
        {
            const int descriptor = open(RaceStaged, O_WRONLY | O_CREAT | O_EXCL, 0644);
            Require(descriptor >= 0, "the swapper could not create its file");
            Require(write(descriptor, RaceMarker, sizeof(RaceMarker) - 1) ==
                        static_cast<ssize_t>(sizeof(RaceMarker) - 1),
                    "the swapper could not write its file");
            close(descriptor);
        }
        // A name the helper holds open cannot be replaced.
        Require(rename(RaceStaged, RaceName) == 0 || errno == EBUSY,
                "the swapper could not swap /tmp/sectest-x");
    }
}

void CheckT16()
{
    command = "t16";
    const bool made = mkdir("/etc/init.d", 0755) == 0;
    Require(made || errno == EEXIST, "could not make /etc/init.d");
    const uint64_t child = StartAsUser("sectest child files", 0);
    Require(!User::IsSyscallError(child), "could not start a child of the test user");
    const uint64_t status = WaitFor(child);
    if (made)
    {
        rmdir("/etc/init.d");
    }
    if (status != 0)
    {
        printf("sectest: t16: the child of the files check ended with status %llu\n",
               static_cast<unsigned long long>(status));
        exit(1);
    }
    puts("sectest: t16 ok, a user cannot read /etc/shadow, write /bin/ls or add to /etc/init.d, "
         "and its new file in its home is 0644 and its own");
}

void CheckT21()
{
    command = "t21";
    unlink(RaceName);
    unlink(RaceStaged);
    const uint64_t swapper = StartAsUser("sectest child swap", 0);
    Require(!User::IsSyscallError(swapper), "could not start the swapper");

    int won = 0;
    int lost = 0;
    int iterations = 0;
    char text[sizeof(RaceMarker) + 64];
    struct timespec start = {};
    clock_gettime(CLOCK_MONOTONIC, &start);
    while (iterations < RaceLimit && (iterations < RaceMinimum || won == 0 || lost == 0))
    {
        iterations += 1;
        if (iterations % RacePoll == 0)
        {
            int swapper_status = 0;
            struct timespec now = {};
            clock_gettime(CLOCK_MONOTONIC, &now);
            const bool exited = waitpid(static_cast<pid_t>(swapper), &swapper_status, WNOHANG) != 0;
            if (exited || now.tv_sec - start.tv_sec >= RaceSeconds)
            {
                if (!exited)
                {
                    kill(static_cast<pid_t>(swapper), SIGKILL);
                    WaitFor(swapper);
                }
                unlink(RaceName);
                unlink(RaceStaged);
                printf("sectest: t21: %s, won %d, lost %d in %d opens\n",
                       exited ? "the swapper exited" : "the time limit passed", won, lost,
                       iterations);
                exit(1);
            }
        }
        const int descriptor = open(RaceName, O_RDONLY);
        if (descriptor < 0)
        {
            if (errno == EACCES)
            {
                lost += 1;
                continue;
            }
            // A rename over an existing name may show a gap; only reading other data fails.
            if (errno == ENOENT)
            {
                continue;
            }
            kill(static_cast<pid_t>(swapper), SIGKILL);
            WaitFor(swapper);
            Fail("the helper's open of /tmp/sectest-x failed in an unexpected way");
        }
        const ssize_t length = read(descriptor, text, sizeof(text) - 1);
        close(descriptor);
        if (length != static_cast<ssize_t>(sizeof(RaceMarker) - 1) ||
            memcmp(text, RaceMarker, sizeof(RaceMarker) - 1) != 0)
        {
            kill(static_cast<pid_t>(swapper), SIGKILL);
            WaitFor(swapper);
            Fail("the uid 0 helper read something other than the user's file");
        }
        won += 1;
    }
    kill(static_cast<pid_t>(swapper), SIGKILL);
    WaitFor(swapper);
    unlink(RaceName);
    unlink(RaceStaged);
    if (won == 0 || lost == 0)
    {
        printf("sectest: t21: won %d, lost %d in %d opens\n", won, lost, iterations);
        exit(1);
    }
    printf("sectest: t21 ok, a uid 0 open raced against a user's swap of /tmp/sectest-x never "
           "read /etc/shadow (won %d, lost %d)\n",
           won, lost);
}

void CheckT22()
{
    command = "t22";
    RunAsUser("sectest child links", 0, "the child of the links check");
    puts("sectest: t22 ok, a user cannot link /etc/shadow into its home or set its times, "
         "and can link its own file");
}

void CheckT23()
{
    command = "t23";
    RunAsUser("sectest child spawns", 0, "the spawning child");
    puts("sectest: t23 ok, 1000 spawns gave rising process IDs and a kill of each exited ID was "
         "ESRCH");
}

constexpr const char* SetIdPrograms[] = {"/system/sudo", "/system/su", "/system/passwd"};
constexpr int WalkDepth = 8;

bool IsSetIdProgram(const char* path)
{
    for (const char* program : SetIdPrograms)
    {
        if (strcmp(path, program) == 0)
        {
            return true;
        }
    }
    return false;
}

void WalkForSetId(const char* directory, int depth, int* found)
{
    DIR* handle = opendir(directory);
    if (handle == nullptr || depth >= WalkDepth)
    {
        Fail("could not walk a directory for set-id bits");
    }
    while (const dirent* entry = readdir(handle))
    {
        if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0)
        {
            continue;
        }
        char path[256];
        snprintf(path, sizeof(path), "%s/%s", directory, entry->d_name);
        struct stat info;
        Require(lstat(path, &info) == 0, "could not stat a file of the set-id walk");
        if (S_ISDIR(info.st_mode))
        {
            WalkForSetId(path, depth + 1, found);
        }
        else if (S_ISREG(info.st_mode) && (info.st_mode & (S_ISUID | S_ISGID)) != 0)
        {
            if (!IsSetIdProgram(path))
            {
                printf("sectest: %s: %s has a set-id bit (mode %o)\n", command, path,
                       static_cast<unsigned>(info.st_mode & 07777));
                exit(1);
            }
            ++*found;
        }
    }
    closedir(handle);
}

int RunCaptured(const char* const* arguments, const char* input, char* output, size_t capacity)
{
    int in[2];
    int out[2];
    Require(pipe(in) == 0 && pipe(out) == 0, "could not make pipes");
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_adddup2(&actions, in[0], 0);
    posix_spawn_file_actions_adddup2(&actions, out[1], 1);
    posix_spawn_file_actions_adddup2(&actions, out[1], 2);
    const int pipe_ends[] = {in[0], in[1], out[0], out[1]};
    for (const int descriptor : pipe_ends)
    {
        posix_spawn_file_actions_addclose(&actions, descriptor);
    }
    pid_t child = 0;
    const int error = posix_spawn(&child, arguments[0], &actions, nullptr,
                                  const_cast<char* const*>(arguments), environ);
    posix_spawn_file_actions_destroy(&actions);
    Require(error == 0, "could not start a program");
    close(in[0]);
    close(out[1]);
    const size_t length = strlen(input);
    Require(write(in[1], input, length) == static_cast<ssize_t>(length), "could not write input");
    close(in[1]);
    size_t used = 0;
    for (ssize_t got = 0; (got = read(out[0], output + used, capacity - 1 - used)) > 0;)
    {
        used += static_cast<size_t>(got);
    }
    output[used] = '\0';
    close(out[0]);
    int status = 0;
    Require(waitpid(child, &status, 0) == child, "could not wait for a program");
    return WIFEXITED(status) ? WEXITSTATUS(status) : 255;
}

bool EndsWith(const char* text, const char* suffix)
{
    const size_t length = strlen(text);
    const size_t tail = strlen(suffix);
    return length >= tail && strcmp(text + length - tail, suffix) == 0;
}

void RequireOutput(const char* what, int status, bool succeeded, const char* output)
{
    if ((status == 0) != succeeded || strstr(output, "set-user-ID") != nullptr)
    {
        printf("sectest: %s: %s (status %d, output \"%s\")\n", command, what, status, output);
        exit(1);
    }
}

void T20bChild()
{
    char output[512];
    const char* const elevate[] = {"/system/sudo", "-S", "-u", "root", "/system/whoami", nullptr};
    int status = RunCaptured(elevate, "feather\n", output, sizeof(output));
    RequireOutput("sudo with the password did not run whoami as root", status, true, output);
    Require(EndsWith(output, "root\n"), "sudo ran whoami as another user");

    status = RunCaptured(elevate, "wrong\n", output, sizeof(output));
    RequireOutput("sudo with a wrong password was not refused", status, false, output);
    Require(strstr(output, "wrong password") != nullptr && !EndsWith(output, "root\n"),
            "sudo with a wrong password did not say so");

    const char* const switch_user[] = {"/system/su", "root", nullptr};
    status = RunCaptured(switch_user, "", output, sizeof(output));
    RequireOutput("su to an account without a password was not refused", status, false, output);

    const char* const without_terminal[] = {"/system/passwd", nullptr};
    status = RunCaptured(without_terminal, "", output, sizeof(output));
    RequireOutput("passwd without a terminal was not refused", status, false, output);
    Require(strstr(output, "no terminal") != nullptr, "passwd did not name the missing terminal");

    const char* const from_input[] = {"/system/passwd", "-S", nullptr};
    status = RunCaptured(from_input, "wrong\nx\nx\n", output, sizeof(output));
    RequireOutput("passwd with a wrong old password was not refused", status, false, output);
    Require(strstr(output, "password updated") == nullptr, "passwd changed a password");
}

void CheckT20b()
{
    command = "t20b";
    for (const char* program : SetIdPrograms)
    {
        struct stat info;
        Require(stat(program, &info) == 0, "a set-user-ID program is missing from /system");
        if ((info.st_mode & 07777) != 04555 || info.st_uid != 0)
        {
            printf("sectest: t20b: %s has mode %o and owner %u, wanted 4555 and 0\n", program,
                   static_cast<unsigned>(info.st_mode & 07777), static_cast<unsigned>(info.st_uid));
            exit(1);
        }
    }
    int found = 0;
    WalkForSetId("/system", 0, &found);
    Require(found == 3, "not exactly the three programs have a set-id bit in /system");
    int others = 0;
    WalkForSetId("/bin", 0, &others);
    WalkForSetId("/sbin", 0, &others);
    Require(others == 0, "a set-id bit in /bin or /sbin");
    constexpr const char* Shadows[] = {"/bin/sudo",  "/bin/su",  "/bin/passwd",
                                       "/sbin/sudo", "/sbin/su", "/sbin/passwd"};
    for (const char* name : Shadows)
    {
        Require(access(name, F_OK) != 0, "a program that shadows /system's is in /bin or /sbin");
    }
    RunAsUser("sectest child t20b", User::RightsAll, "the child of the set-id programs check");
    puts("sectest: t20b ok, only sudo, su and passwd have a set-id bit, in /system and not in /bin "
         "or /sbin, and as user 1000 sudo ran a command as root, while a wrong password, an "
         "account without one and no terminal were refused");
}

constexpr char SettestPlain[] = "/bin/settest";
constexpr char SettestRoot[] = "/settest-root";
constexpr char SettestTmp[] = "/tmp/settest-tmp";
constexpr char SettestMounted[] = "/mnt/settest";
constexpr char SettestReport[] = "/tmp/settest.out";
constexpr char SettestGo[] = "/tmp/settest.go";
constexpr char ClosedDirectory[] = "/tmp/settest-closed";
constexpr char OpenDirectory[] = "/tmp";
constexpr char SettestSecond[] = "/tmp/settest.out.1";
constexpr char SettestThird[] = "/tmp/settest.out.2";
constexpr int CallerVariables = User::MaximumEnvironmentVariables;
constexpr int CallerDescriptors = 64;
constexpr int CallerDescriptor = 9;
constexpr int CallerLimit = 3;
constexpr int CallerKillPolls = 200;
constexpr uint64_t CallerRights = User::RightElevate | User::RightIpc;
constexpr uint64_t WithoutElevate = User::RightIpc;
constexpr uint64_t RestrictedRights = User::RightsAll & ~(User::RightMount | User::RightPower);

enum CallerCode : int
{
    CallerSetup = 20,
    CallerSpawn,
    CallerWait,
    CallerKill,
    CallerDirectory,
};

// 40 and the status of settest, up to 19, when it ended with one other than 0.
constexpr int CallerSettestStatus = 40;

constexpr const char* CallerMessages[] = {
    "the caller could not set up its state",
    "the caller could not start settest",
    "the caller could not wait for settest",
    "the caller could kill a setuid process",
    "a spawn into a directory the caller cannot search made a process",
};

[[noreturn]] void CallerEnd(CallerCode code)
{
    exit(static_cast<int>(code));
}

void CallerSetState()
{
    char name[16];
    for (int index = 0; index < CallerVariables; ++index)
    {
        snprintf(name, sizeof(name), "SETTEST_%02d", index);
        if (setenv(name, "1", 1) != 0)
        {
            CallerEnd(CallerSetup);
        }
    }
    umask(0);
    for (int number = 1; number < NSIG; ++number)
    {
        if (number != SIGKILL && number != SIGSTOP && number != SIGCHLD)
        {
            signal(number, SIG_IGN);
        }
    }
    sigset_t everything;
    sigfillset(&everything);
    const int opened = open("/dev/null", O_RDONLY);
    if (sigprocmask(SIG_SETMASK, &everything, nullptr) != 0 || opened < 0 ||
        (opened != CallerDescriptor && (dup2(opened, CallerDescriptor) < 0 || close(opened) != 0)))
    {
        CallerEnd(CallerSetup);
    }
    for (int descriptor = 0; descriptor < CallerDescriptors; ++descriptor)
    {
        if (descriptor != CallerDescriptor)
        {
            close(descriptor);
        }
    }
    struct rlimit limits = {};
    if (getrlimit(RLIMIT_NOFILE, &limits) != 0)
    {
        CallerEnd(CallerSetup);
    }
    limits.rlim_cur = CallerLimit;
    if (setrlimit(RLIMIT_NOFILE, &limits) != 0)
    {
        CallerEnd(CallerSetup);
    }
}

uint64_t CallerWaitStatus(uint64_t child)
{
    uint64_t status = 0;
    if (User::IsSyscallError(User::Wait(child, &status)))
    {
        CallerEnd(CallerWait);
    }
    return status;
}

void EnvironmentBlock(char (&block)[User::MaximumEnvironmentSize])
{
    size_t length = 0;
    for (char** entry = environ; *entry != nullptr; ++entry)
    {
        const size_t size = strlen(*entry) + 1;
        if (length + size + 1 > sizeof(block))
        {
            CallerEnd(CallerSetup);
        }
        memcpy(block + length, *entry, size);
        length += size;
    }
    block[length] = '\0';
}

[[noreturn]] void SetIdCaller(const char* variant, const char* path)
{
    CallerSetState();
    char line[200];
    char environment[User::MaximumEnvironmentSize];
    EnvironmentBlock(environment);
    uint64_t child = 0;
    if (strcmp(variant, "chosen") == 0)
    {
        struct feather_credentials own = {};
        User::SpawnRequest request = {};
        request.flags = User::SpawnSetRights;
        request.rights = feather_credentials(&own) == 0 ? own.rights : 0;
        snprintf(line, sizeof(line), "%s report %s", path, SettestReport);
        child = User::SpawnWith(line, &request, environment);
    }
    else if (strcmp(variant, "dir") == 0)
    {
        User::SpawnRequest request = {};
        request.flags = User::SpawnSetDirectory;
        request.working_directory = reinterpret_cast<uint64_t>(ClosedDirectory);
        snprintf(line, sizeof(line), "%s report %s", path, SettestReport);
        child = User::SpawnWith(line, &request, environment);
        struct stat information;
        if (child != User::SyscallErrorAccessDenied || stat(SettestReport, &information) == 0)
        {
            if (!User::IsSyscallError(child))
            {
                CallerWaitStatus(child);
            }
            CallerEnd(CallerDirectory);
        }
        // The control: the same request with a directory the caller may search starts it.
        request.working_directory = reinterpret_cast<uint64_t>(OpenDirectory);
        child = User::SpawnWith(line, &request, environment);
    }
    else
    {
        if (strcmp(variant, "nest") == 0)
        {
            snprintf(line, sizeof(line), "%s nest %s %s %s", path, SettestReport, path,
                     SettestPlain);
        }
        else if (strcmp(variant, "hold") == 0)
        {
            snprintf(line, sizeof(line), "%s hold %s %s", path, SettestReport, SettestGo);
        }
        else
        {
            const bool named = strcmp(variant, "drop") == 0 || strcmp(variant, "restrict") == 0;
            snprintf(line, sizeof(line), "%s %s %s", path, named ? variant : "report",
                     SettestReport);
        }
        child = User::Spawn(line, 0, environment);
    }
    if (User::IsSyscallError(child))
    {
        CallerEnd(CallerSpawn);
    }
    if (strcmp(variant, "hold") == 0)
    {
        struct stat information;
        for (int poll = 0; poll < CallerKillPolls && stat(SettestReport, &information) != 0; ++poll)
        {
            User::Sleep(25);
        }
        if ((kill(static_cast<pid_t>(child), SIGTERM) != -1 || errno != EPERM) ||
            (kill(static_cast<pid_t>(child), 0) != -1 || errno != EPERM))
        {
            kill(static_cast<pid_t>(child), SIGKILL);
            CallerWaitStatus(child);
            CallerEnd(CallerKill);
        }
        const int go = open(SettestGo, O_WRONLY | O_CREAT, 0644);
        if (go < 0)
        {
            CallerEnd(CallerSetup);
        }
        close(go);
    }
    const uint64_t status = CallerWaitStatus(child);
    exit(status == 0 ? 0 : CallerSettestStatus + static_cast<int>(status < 20 ? status : 19));
}

const char* FieldValue(const char* text, const char* key)
{
    const size_t length = strlen(key);
    for (const char* line = text; line != nullptr && *line != '\0';)
    {
        if (strncmp(line, key, length) == 0 && line[length] == '=')
        {
            return line + length + 1;
        }
        line = strchr(line, '\n');
        line = line != nullptr ? line + 1 : nullptr;
    }
    return nullptr;
}

void FieldIs(const char* where, const char* text, const char* key, const char* expected)
{
    const char* value = FieldValue(text, key);
    const size_t length = strlen(expected);
    const bool prefix = length > 0 && expected[length - 1] == ',';
    if (value == nullptr || strncmp(value, expected, length) != 0 ||
        (!prefix && value[length] != '\n' && value[length] != '\0'))
    {
        char shown[48] = "missing";
        if (value != nullptr)
        {
            snprintf(shown, sizeof(shown), "%.*s", static_cast<int>(strcspn(value, "\n")), value);
        }
        printf("sectest: t20: %s: %s is %s, wanted %s\n", where, key, shown, expected);
        exit(1);
    }
}

long FieldNumber(const char* text, const char* key, int index)
{
    const char* value = FieldValue(text, key);
    for (; value != nullptr && index > 0; --index)
    {
        value = strchr(value, ',');
        value = value != nullptr ? value + 1 : nullptr;
    }
    return value != nullptr ? strtol(value, nullptr, 10) : -1;
}

void LoadReport(const char* where, const char* path, char* text, size_t capacity)
{
    if (!ReadText(path, text, capacity))
    {
        printf("sectest: t20: %s: settest wrote no %s\n", where, path);
        exit(1);
    }
}

void Wanted(const char* where, const char* text, const char* key, const char* format, ...)
    __attribute__((format(printf, 4, 5)));

void Wanted(const char* where, const char* text, const char* key, const char* format, ...)
{
    char expected[96];
    va_list arguments;
    va_start(arguments, format);
    vsnprintf(expected, sizeof(expected), format, arguments);
    va_end(arguments);
    FieldIs(where, text, key, expected);
}

void CheckSetId(const char* where, const char* path, uint64_t rights = User::RightsAll)
{
    char text[1024];
    LoadReport(where, path, text, sizeof(text));
    Wanted(where, text, "ids", "%u,0,0,%u,%u,%u", TestUser, TestUser, TestUser, TestUser);
    Wanted(where, text, "rights", "%llu", static_cast<unsigned long long>(rights));
    Wanted(where, text, "setid", "1");
    Wanted(where, text, "env", "1,0,/bin:/sbin:/system");
    Wanted(where, text, "fds", "1110000000000000,1");
    Wanted(where, text, "signals", "0,0");
    Wanted(where, text, "limits", "256,1024,");
    Wanted(where, text, "umask", "22");
    Wanted(where, text, "issetugid", "1");
}

void CheckAsCaller(const char* where, uint64_t rights)
{
    char text[1024];
    LoadReport(where, SettestReport, text, sizeof(text));
    Wanted(where, text, "ids", "%u,%u,%u,%u,%u,%u", TestUser, TestUser, TestUser, TestUser,
           TestUser, TestUser);
    Wanted(where, text, "rights", "%llu", static_cast<unsigned long long>(rights));
    Wanted(where, text, "setid", "0");
    if (FieldNumber(text, "env", 1) != CallerVariables)
    {
        FieldIs(where, text, "env", "the caller's full environment");
    }
    Wanted(where, text, "fds", "0000000001000000,0");
    if (FieldNumber(text, "signals", 0) < 20 || FieldNumber(text, "signals", 1) < 20)
    {
        FieldIs(where, text, "signals", "the caller's blocked and ignored signals");
    }
    Wanted(where, text, "limits", "%d,1024,", CallerLimit);
    Wanted(where, text, "umask", "0");
    Wanted(where, text, "issetugid", "0");
}

void Wipe()
{
    unlink(SettestReport);
    unlink(SettestSecond);
    unlink(SettestThird);
    unlink(SettestGo);
}

void RunCaller(const char* where, const char* variant, const char* path, uint64_t rights)
{
    Wipe();
    char line[160];
    snprintf(line, sizeof(line), "sectest child t20 %s %s", variant, path);
    const uint64_t child = StartAsUser(line, rights);
    if (User::IsSyscallError(child))
    {
        printf("sectest: t20: %s: could not start the caller\n", where);
        exit(1);
    }
    const uint64_t status = WaitFor(child);
    if (status != 0)
    {
        if (status >= CallerSettestStatus)
        {
            printf("sectest: t20: %s: settest ended with status %llu\n", where,
                   static_cast<unsigned long long>(status - CallerSettestStatus));
            exit(1);
        }
        const bool known = status >= CallerSetup && status < CallerSetup + 5;
        printf("sectest: t20: %s: %s (status %llu)\n", where,
               known ? CallerMessages[status - CallerSetup] : "the caller failed",
               static_cast<unsigned long long>(status));
        exit(1);
    }
}

void CheckPlace(const char* name, const char* path, bool bits_count, bool all_variants)
{
    char where[96];
    snprintf(where, sizeof(where), "%s, plain", name);
    RunCaller(where, "plain", path, CallerRights);
    if (bits_count)
    {
        CheckSetId(where, SettestReport);
    }
    else
    {
        CheckAsCaller(where, CallerRights);
    }
    if (!all_variants)
    {
        return;
    }
    snprintf(where, sizeof(where), "%s, caller without Elevate", name);
    RunCaller(where, "noelevate", path, WithoutElevate);
    CheckAsCaller(where, WithoutElevate);
    snprintf(where, sizeof(where), "%s, SpawnWith with rights", name);
    RunCaller(where, "chosen", path, CallerRights);
    CheckAsCaller(where, CallerRights);
    snprintf(where, sizeof(where), "%s, settest started by settest", name);
    RunCaller(where, "nest", path, CallerRights);
    CheckSetId(where, SettestReport);
    CheckSetId(where, SettestSecond, User::RightsAll & ~Dropped);
    char text[1024];
    LoadReport(where, SettestThird, text, sizeof(text));
    Wanted(where, text, "ids", "%u,0,0,%u,%u,%u", TestUser, TestUser, TestUser, TestUser);
    Wanted(where, text, "rights", "%llu",
           static_cast<unsigned long long>(User::RightsAll & ~Dropped));
    Wanted(where, text, "setid", "1");
    Wanted(where, text, "issetugid", "1");
    snprintf(where, sizeof(where), "%s, kill of a setuid process", name);
    RunCaller(where, "hold", path, CallerRights);
    CheckSetId(where, SettestReport);
    snprintf(where, sizeof(where), "%s, a directory the caller cannot search", name);
    RunCaller(where, "dir", path, CallerRights);
    CheckSetId(where, SettestReport);
    snprintf(where, sizeof(where), "%s, setuid(getuid())", name);
    RunCaller(where, "drop", path, CallerRights);
    LoadReport(where, SettestReport, text, sizeof(text));
    Wanted(where, text, "drop", "0,-1,%d", EPERM);
    Wanted(where, text, "ids", "%u,%u,%u,%u,%u,%u", TestUser, TestUser, TestUser, TestUser,
           TestUser, TestUser);
    Wanted(where, text, "rights", "%llu", static_cast<unsigned long long>(CallerRights));
    snprintf(where, sizeof(where), "%s, Restrict", name);
    RunCaller(where, "restrict", path, CallerRights);
    LoadReport(where, SettestReport, text, sizeof(text));
    Wanted(where, text, "restrict", "0,0,0");
    Wanted(where, text, "ids", "%u,0,0,%u,%u,%u", TestUser, TestUser, TestUser, TestUser);
    Wanted(where, text, "rights", "%llu", static_cast<unsigned long long>(RestrictedRights));
}

bool CopyProgram(const char* to)
{
    const int from_descriptor = open(SettestPlain, O_RDONLY);
    const int to_descriptor = open(to, O_WRONLY | O_CREAT | O_TRUNC, 0755);
    bool done = from_descriptor >= 0 && to_descriptor >= 0;
    char block[4096];
    for (ssize_t length = 0; done && (length = read(from_descriptor, block, sizeof(block))) != 0;)
    {
        done = length > 0 && write(to_descriptor, block, static_cast<size_t>(length)) == length;
    }
    if (from_descriptor >= 0)
    {
        close(from_descriptor);
    }
    if (to_descriptor >= 0)
    {
        close(to_descriptor);
    }
    return done;
}

bool SetBits(const char* path)
{
    return chown(path, 0, 0) == 0 && chmod(path, 04755) == 0;
}

void Mount(const char* type, const char* source, unsigned long flags, const void* data,
           const char* what)
{
    if (mount(source, "/mnt", type, flags, data) != 0)
    {
        printf("sectest: t20: could not mount %s (errno %d)\n", what, errno);
        exit(1);
    }
}

void Unmount(const char* what)
{
    if (umount("/mnt") != 0)
    {
        printf("sectest: t20: could not unmount %s (errno %d)\n", what, errno);
        exit(1);
    }
}

void CheckT20()
{
    command = "t20";
    umount("/mnt");
    unlink(SettestRoot);
    unlink(SettestTmp);
    rmdir(ClosedDirectory);
    Wipe();
    Require(mkdir(ClosedDirectory, 0700) == 0, "could not make the closed directory");

    Mount("ext2", "vda6", MS_SETUID, nullptr, "the ext2 partition with MountSetuid");
    Require(CopyProgram(SettestMounted) && SetBits(SettestMounted),
            "could not copy settest to the ext2 partition");
    CheckPlace("ext2 with MountSetuid", SettestMounted, true, true);
    Unmount("the ext2 partition with MountSetuid");

    Mount("ext2", "vda6", 0, nullptr, "the ext2 partition");
    CheckPlace("ext2 mounted plainly", SettestMounted, false, false);
    Unmount("the ext2 partition");

    Mount("ext2", "vda6", 0, "owner=1000", "the squashed ext2 partition");
    CheckPlace("ext2 squashed", SettestMounted, false, false);
    Unmount("the squashed ext2 partition");

    Mount("ext2", "vda6", 0, nullptr, "the ext2 partition");
    const bool removed = unlink(SettestMounted) == 0;
    Unmount("the ext2 partition");
    Require(removed, "could not remove settest from the ext2 partition");

    Mount("fat16", "vda2", 0, nullptr, "the FAT16 partition");
    const bool copied = CopyProgram(SettestMounted);
    if (copied)
    {
        // FAT16 has no owners or modes and may refuse; the copy then runs as the caller.
        SetBits(SettestMounted);
        CheckPlace("FAT16", SettestMounted, false, false);
    }
    unlink(SettestMounted);
    Unmount("the FAT16 partition");
    Require(copied, "could not copy settest to the FAT16 partition");

    Require(CopyProgram(SettestRoot) && SetBits(SettestRoot), "could not copy settest to the root");
    CheckPlace("the root", SettestRoot, false, false);
    Require(unlink(SettestRoot) == 0, "could not remove settest from the root");

    Require(CopyProgram(SettestTmp) && SetBits(SettestTmp), "could not copy settest to /tmp");
    CheckPlace("/tmp", SettestTmp, false, false);
    Require(unlink(SettestTmp) == 0, "could not remove settest from /tmp");

    Wipe();
    rmdir(ClosedDirectory);
    puts("sectest: t20 ok, a setuid settest on an ext2 mounted with MountSetuid starts reset and "
         "out of its caller's reach, and copies on the root, FAT16, /tmp and a plain or squashed "
         "ext2 run as the caller");
}

void CheckList()
{
    puts("sectest: covered T16 file refusals and a user's own file, T17 refusals without a right "
         "(shutdown also through setsid and a session-leader child, clock, mounts, network "
         "settings, /dev/fb0 and /dev/mouse, names, IP sockets, kill, WriteCharacter), T18 "
         "generations, T19 SpawnLimitDescriptors, T20 setuid programs, T20b the three set-id "
         "programs, T21 the /tmp link swap, T22 "
         "hard links, T23 "
         "process IDs, pages SpawnWith's page limit and a full environment (views, descriptors "
         "passed across views, a link swapped during a walk and a "
         "set-id program run by a confined caller are in viewtest)");
    puts("sectest: not covered /proc/1/maps, the image after shutdown (T16), a directory renamed "
         "during a walk (viewtest swaps a link, not a directory), Force "
         "Quit (S7), another session's pty as descriptor 0 (EIO), "
         "/proc/<pid>/maps of a setuid process also after setuid(getuid()), a kill of a uid 0 "
         "process after seteuid(1000), no /dev/null for a missing descriptor 0");
}

constexpr char Help[] =
    "usage: sectest t16|t17|t18|t19|t20|t20b|t21|t22|t23|pages|headroom|list\n"
    "Runs checks of the security design as user 1000, started with SpawnWith: t16 file rules,\n"
    "t21 a uid 0 open raced against a user's link swap in /tmp, t22 hard links, t17 the calls a\n"
    "right guards are refused without it, t18 three generations of narrower rights, t19 the\n"
    "descriptors a limited child gets, t23 a thousand spawns with rising process IDs, pages the\n"
    "page limit SpawnWith asks for and the largest environment, headroom a deep stack, a large\n"
    "heap and long environments and command lines as uid 0; list names\n"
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
        if (strcmp(kind, "arguments") == 0 && argc >= 5)
        {
            ArgumentsChild(argc, argv);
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
        if (strcmp(kind, "pagelimit") == 0 && argc == 5)
        {
            PageLimitChild(strtoull(argv[3], nullptr, 10), strcmp(argv[4], "1") == 0);
        }
        if (strcmp(kind, "pageuser") == 0)
        {
            PageUserChild();
        }
        if (strcmp(kind, "pagespawn") == 0)
        {
            PageSpawnChild();
        }
        if (strcmp(kind, "largeheap") == 0 && argc == 4)
        {
            LargeHeapChild(strcmp(argv[3], "1") == 0);
        }
        if (strcmp(kind, "largerefused") == 0)
        {
            LargeHeapRefusedChild();
        }
        if (strcmp(kind, "environment") == 0 && argc == 5)
        {
            EnvironmentChild(strtol(argv[3], nullptr, 10), strtol(argv[4], nullptr, 10));
        }
        if (strcmp(kind, "files") == 0)
        {
            FilesChild();
            return 0;
        }
        if (strcmp(kind, "links") == 0)
        {
            LinksChild();
            return 0;
        }
        if (strcmp(kind, "swap") == 0)
        {
            SwapChild();
        }
        if (strcmp(kind, "t20b") == 0)
        {
            T20bChild();
            return 0;
        }
        if (strcmp(kind, "t20") == 0 && argc == 5)
        {
            SetIdCaller(argv[3], argv[4]);
        }
        puts("usage: sectest t16|t17|t18|t19|t20|t20b|t21|t22|t23|pages|headroom|list");
        return 1;
    }
    if (argc == 2 && strcmp(argv[1], "t16") == 0)
    {
        CheckT16();
        return 0;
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
    if (argc == 2 && strcmp(argv[1], "t20") == 0)
    {
        CheckT20();
        return 0;
    }
    if (argc == 2 && strcmp(argv[1], "t20b") == 0)
    {
        CheckT20b();
        return 0;
    }
    if (argc == 2 && strcmp(argv[1], "t21") == 0)
    {
        CheckT21();
        return 0;
    }
    if (argc == 2 && strcmp(argv[1], "t22") == 0)
    {
        CheckT22();
        return 0;
    }
    if (argc == 2 && strcmp(argv[1], "t23") == 0)
    {
        CheckT23();
        return 0;
    }
    if (argc == 2 && strcmp(argv[1], "pages") == 0)
    {
        CheckPages();
        return 0;
    }
    if (argc == 2 && strcmp(argv[1], "headroom") == 0)
    {
        CheckHeadroom();
        return 0;
    }
    if (argc == 2 && strcmp(argv[1], "list") == 0)
    {
        CheckList();
        return 0;
    }
    puts("usage: sectest t16|t17|t18|t19|t20|t20b|t21|t22|t23|pages|headroom|list");
    return 1;
}
