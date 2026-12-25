#include "command_line.h"
#include "syscall.h"

#include <errno.h>
#include <fcntl.h>
#include <featheros/security.h>
#include <signal.h>
#include <spawn.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

// Security design T24 (docs/design/security-S5.md): as user 1000, fill each of the user's
// accounts to its limit, then check that the next request is refused, that uid 0 and a second user
// are not, and that everything comes back when the holder ends. A holder is started by the
// uid 0 "t24" run with SpawnWith, so it is a "helped" process; what it starts is not.

namespace
{

namespace User = FeatherOS::User;

constexpr uint32_t TestUser = 1000;
constexpr uint32_t OtherUser = 1001;
constexpr int ProcessLimit = 128;
constexpr int ConnectionPairs = 64;
constexpr int NameLimit = 32;
constexpr int PtyLimit = 4;
constexpr int EntryLimit = 32;
constexpr size_t ByteLimit = 1024 * 1024;
constexpr int RegionLimit = 256;
constexpr size_t PageBytes = 4096;
constexpr size_t ObjectPages = 16000;
// Below the 128-process limit; 120 holders reach half the frames of a machine up to about 7 GiB.
constexpr int ObjectChildren = 120;
constexpr int WaitSteps = 200;
constexpr long MemoryToleranceKb = 16384;

const char* command = "";

[[noreturn]] void Fail(const char* what)
{
    fprintf(stderr, "limittest: %s: %s (errno %d)\n", command, what, errno);
    exit(1);
}

void Require(bool condition, const char* what)
{
    if (!condition)
    {
        Fail(what);
    }
}

void RequireCount(long got, long wanted, const char* what)
{
    if (got != wanted)
    {
        fprintf(stderr, "limittest: %s: %s (%ld, wanted %ld)\n", command, what, got, wanted);
        exit(1);
    }
}

void RequireRefusal(int error, int wanted, const char* what)
{
    if (error != wanted)
    {
        fprintf(stderr, "limittest: %s: %s (errno %d, wanted %d)\n", command, what, error, wanted);
        exit(1);
    }
}

struct Account
{
    bool found;
    uint64_t processes;
    uint64_t pages;
    uint64_t bytes;
};

Account ReadAccount(uint32_t user)
{
    Account account = {};
    FILE* file = fopen("/proc/accounts", "r");
    if (file == nullptr)
    {
        Fail("could not open /proc/accounts");
    }
    char text[128];
    while (fgets(text, sizeof(text), file) != nullptr)
    {
        char* end = text;
        unsigned long long fields[4];
        for (unsigned long long& field : fields)
        {
            field = strtoull(end, &end, 10);
        }
        if (fields[0] == user)
        {
            account = {true, fields[1], fields[2], fields[3]};
        }
    }
    fclose(file);
    return account;
}

long MemoryKb(const char* key)
{
    FILE* file = fopen("/proc/meminfo", "r");
    if (file == nullptr)
    {
        Fail("could not open /proc/meminfo");
    }
    char text[96];
    long value = -1;
    const size_t length = strlen(key);
    while (fgets(text, sizeof(text), file) != nullptr)
    {
        if (strncmp(text, key, length) == 0 && text[length] == ':')
        {
            value = strtol(text + length + 1, nullptr, 10);
        }
    }
    fclose(file);
    Require(value >= 0, "meminfo has no such line");
    return value;
}

socklen_t LocalAddress(sockaddr_un* address, const char* name)
{
    memset(address, 0, sizeof(*address));
    address->sun_family = AF_UNIX;
    const size_t length = strlen(name);
    memcpy(address->sun_path + 1, name, length);
    return static_cast<socklen_t>(offsetof(sockaddr_un, sun_path) + 1 + length);
}

void TmpName(char (&path)[48], int index)
{
    snprintf(path, sizeof(path), "/tmp/limittest-%d", index);
}

void RemoveTmp()
{
    char path[48];
    for (int index = 0; index <= EntryLimit + 8; ++index)
    {
        TmpName(path, index);
        unlink(path);
    }
}

void ReadyAndHold()
{
    Require(write(1, "R", 1) == 1, "could not tell the test the holder is ready");
    char byte;
    while (read(0, &byte, 1) > 0)
    {
    }
}

void RaiseChildLimit()
{
    const rlimit limit = {ProcessLimit, ProcessLimit};
    Require(setrlimit(RLIMIT_NPROC, &limit) == 0, "could not raise RLIMIT_NPROC");
}

void FillNames()
{
    int sockets[NameLimit + 1];
    int count = 0;
    int error = 0;
    for (; count <= NameLimit; ++count)
    {
        sockets[count] = socket(AF_UNIX, SOCK_STREAM, 0);
        Require(sockets[count] >= 0, "socket failed before the names ran out");
        char name[32];
        snprintf(name, sizeof(name), "limittest-%d-%d", static_cast<int>(getpid()), count);
        sockaddr_un address;
        const socklen_t length = LocalAddress(&address, name);
        if (bind(sockets[count], reinterpret_cast<sockaddr*>(&address), length) != 0)
        {
            error = errno;
            break;
        }
    }
    RequireCount(count, NameLimit, "names bound before the refusal");
    RequireRefusal(error, ENOBUFS, "the refused name");
}

void FillConnections()
{
    int pairs[ConnectionPairs + 1][2];
    int count = 0;
    int error = 0;
    for (; count <= ConnectionPairs; ++count)
    {
        if (socketpair(AF_UNIX, SOCK_STREAM, 0, pairs[count]) != 0)
        {
            error = errno;
            break;
        }
    }
    RequireCount(count, ConnectionPairs, "socket pairs made before the refusal");
    RequireRefusal(error, ENOBUFS, "the refused socket pair");
}

void FillPtys()
{
    int masters[PtyLimit + 1];
    int count = 0;
    int error = 0;
    for (; count <= PtyLimit; ++count)
    {
        masters[count] = posix_openpt(O_RDWR | O_NOCTTY);
        if (masters[count] < 0)
        {
            error = errno;
            break;
        }
    }
    RequireCount(count, PtyLimit, "pseudo-terminals opened before the refusal");
    RequireRefusal(error, ENXIO, "the refused pseudo-terminal");
}

void FillRegions()
{
    const Account before = ReadAccount(TestUser);
    const int object = memfd_create("limittest", 0);
    Require(object >= 0, "memfd_create failed");
    Require(ftruncate(object, PageBytes) == 0, "ftruncate of the object failed");
    int count = 0;
    int error = 0;
    for (; count <= RegionLimit; ++count)
    {
        if (mmap(nullptr, PageBytes, PROT_READ | PROT_WRITE, MAP_SHARED, object, 0) == MAP_FAILED)
        {
            error = errno;
            break;
        }
    }
    RequireCount(count, RegionLimit, "regions mapped before the refusal");
    RequireRefusal(error, ENOMEM, "the refused region");
    const Account after = ReadAccount(TestUser);
    Require(after.pages > before.pages, "mapping 256 regions of an object charged no pages");
}

// A process of its own, since a process holds at most 16384 pages of objects.
void ObjectChild()
{
    const int object = memfd_create("limittest", 0);
    Require(object >= 0, "memfd_create failed");
    if (ftruncate(object, ObjectPages * PageBytes) != 0)
    {
        exit(errno == ENOMEM ? 2 : 3);
    }
    ReadyAndHold();
    exit(0);
}

int StartPlain(const char* path, const char* const* arguments, int input, int output, bool silent,
               pid_t* child)
{
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_adddup2(&actions, input, 0);
    if (silent)
    {
        posix_spawn_file_actions_addopen(&actions, 1, "/dev/null", O_WRONLY, 0);
        posix_spawn_file_actions_addopen(&actions, 2, "/dev/null", O_WRONLY, 0);
    }
    else
    {
        posix_spawn_file_actions_adddup2(&actions, output, 1);
    }
    const int error =
        posix_spawn(child, path, &actions, nullptr, const_cast<char* const*>(arguments), environ);
    posix_spawn_file_actions_destroy(&actions);
    return error;
}

pid_t object_children[ObjectChildren];
int object_count = 0;

void ReleaseObjects()
{
    for (int index = 0; index < object_count; ++index)
    {
        kill(object_children[index], SIGKILL);
    }
    for (int index = 0; index < object_count; ++index)
    {
        waitpid(object_children[index], nullptr, 0);
    }
    object_count = 0;
}

uint64_t HalfFramePages()
{
    return static_cast<uint64_t>(MemoryKb("MemTotal")) / 4 / 2;
}

bool ObjectLimitReachable()
{
    return HalfFramePages() + 2 * ObjectPages <= ObjectChildren * ObjectPages;
}

int FillObjects(int limit)
{
    int made = 0;
    for (int index = 0; index < (limit < 0 ? ObjectChildren : limit); ++index)
    {
        int ack[2];
        Require(pipe(ack) == 0, "could not make a pipe");
        const char* const arguments[] = {"limittest", "child", "object", nullptr};
        pid_t child = 0;
        Require(StartPlain("/system/limittest", arguments, 0, ack[1], false, &child) == 0,
                "could not start an object holder");
        close(ack[1]);
        char byte = 0;
        if (read(ack[0], &byte, 1) == 1)
        {
            object_children[object_count++] = child;
            ++made;
            close(ack[0]);
            continue;
        }
        close(ack[0]);
        int status = 0;
        Require(waitpid(child, &status, 0) == child, "could not wait for an object holder");
        RequireCount(WIFEXITED(status) ? WEXITSTATUS(status) : 255, 2,
                     "the object holder's status when its object was refused");
        Require(limit < 0, "an object was refused before the limit");
        return made;
    }
    Require(limit >= 0 || !ObjectLimitReachable(), "no object was refused");
    return made;
}

void CheckObjectPages(int made)
{
    const uint64_t half = HalfFramePages();
    const Account account = ReadAccount(TestUser);
    Require(made >= 8, "fewer than 8 object holders fit under the limit");
    Require(account.pages <= half, "the user holds more pages than half the frames");
    Require(!ObjectLimitReachable() || account.pages + 2 * ObjectPages > half,
            "the refusal came well below half the frames");
}

void FillProcesses()
{
    RaiseChildLimit();
    pid_t children[ProcessLimit];
    int count = 0;
    int error = 0;
    for (; count < ProcessLimit; ++count)
    {
        const bool waiting_sudo = count < 3;
        const char* const sudo[] = {"sudo", "-S", "-u", "root", "/system/whoami", nullptr};
        const char* const sleeper[] = {"sleep", "60", nullptr};
        error = StartPlain(waiting_sudo ? "/system/sudo" : "/system/sleep",
                           waiting_sudo ? sudo : sleeper, 0, 1, true, &children[count]);
        if (error != 0)
        {
            break;
        }
    }
    RequireRefusal(error, EAGAIN, "the spawn past the limit");
    RequireCount(static_cast<long>(ReadAccount(TestUser).processes), ProcessLimit,
                 "processes of the user when the spawn was refused");
    ReadyAndHold();
    ReleaseObjects();
    for (int index = 0; index < count; ++index)
    {
        kill(children[index], SIGKILL);
    }
    for (int index = 0; index < count; ++index)
    {
        waitpid(children[index], nullptr, 0);
    }
}

void FillEntries()
{
    char path[48];
    int count = 0;
    int error = 0;
    for (; count <= EntryLimit; ++count)
    {
        TmpName(path, count);
        const int file = open(path, O_WRONLY | O_CREAT | O_EXCL, 0600);
        if (file < 0)
        {
            error = errno;
            break;
        }
        close(file);
    }
    RequireCount(count, EntryLimit, "files made in /tmp before the refusal");
    RequireRefusal(error, EIO, "the refused entry");
    ReadyAndHold();
    RemoveTmp();
}

void FillBytes()
{
    char path[48];
    TmpName(path, 0);
    const int file = open(path, O_WRONLY | O_CREAT | O_EXCL, 0600);
    Require(file >= 0, "could not make the /tmp file");
    static char block[PageBytes];
    size_t written = 0;
    int error = 0;
    for (;;)
    {
        const ssize_t got = write(file, block, sizeof(block));
        if (got > 0)
        {
            written += static_cast<size_t>(got);
        }
        if (got < static_cast<ssize_t>(sizeof(block)))
        {
            error = got < 0 ? errno : EIO;
            break;
        }
    }
    Require(written <= ByteLimit && written + 2 * PageBytes > ByteLimit,
            "the user did not write about a quarter of /tmp's bytes");
    RequireRefusal(error, EIO, "the refused write");
    ReadyAndHold();
    close(file);
    RemoveTmp();
}

void Everything()
{
    RaiseChildLimit();
    FillNames();
    FillConnections();
    FillPtys();
    FillRegions();
    FillObjects(4);
    FillProcesses();
}

// What a user not at its limits does: one of each charged thing.
void Probe()
{
    int pair[2];
    Require(socketpair(AF_UNIX, SOCK_STREAM, 0, pair) == 0, "socketpair was refused");
    const int named = socket(AF_UNIX, SOCK_STREAM, 0);
    Require(named >= 0, "socket was refused");
    char name[32];
    snprintf(name, sizeof(name), "limittest-probe-%d", static_cast<int>(getpid()));
    sockaddr_un address;
    const socklen_t length = LocalAddress(&address, name);
    Require(bind(named, reinterpret_cast<sockaddr*>(&address), length) == 0, "bind was refused");
    Require(posix_openpt(O_RDWR | O_NOCTTY) >= 0, "posix_openpt was refused");
    char path[48];
    snprintf(path, sizeof(path), "/tmp/limittest-probe-%d", static_cast<int>(getpid()));
    const int file = open(path, O_WRONLY | O_CREAT | O_EXCL, 0600);
    Require(file >= 0, "a file in /tmp was refused");
    Require(write(file, "probe", 5) == 5, "a write in /tmp was refused");
    close(file);
    unlink(path);
    const int object = memfd_create("limittest", 0);
    Require(object >= 0 && ftruncate(object, PageBytes) == 0, "a memory object was refused");
    Require(mmap(nullptr, PageBytes, PROT_READ | PROT_WRITE, MAP_SHARED, object, 0) != MAP_FAILED,
            "mapping an object was refused");
    const char* const arguments[] = {"limittest", "child", "nop", nullptr};
    pid_t child = 0;
    Require(posix_spawn(&child, "/system/limittest", nullptr, nullptr,
                        const_cast<char* const*>(arguments), environ) == 0,
            "a spawn was refused");
    int status = 0;
    Require(waitpid(child, &status, 0) == child && status == 0, "the spawned child failed");
}

struct Holder
{
    pid_t process;
    int release;
    int ready;
};

// A user of 0 or more starts for that user, with all rights, in a new background group.
int RunChild(long user, const char* kind)
{
    posix_spawnattr_t attributes;
    posix_spawnattr_init(&attributes);
    if (user >= 0)
    {
        posix_spawnattr_setcredentials_np(&attributes, static_cast<uid_t>(user),
                                          static_cast<gid_t>(user), nullptr, 0, 022);
        posix_spawnattr_setrights_np(&attributes, FEATHER_RIGHTS_ALL);
    }
    const char* const arguments[] = {"limittest", "child", kind, nullptr};
    pid_t child = 0;
    Require(posix_spawn(&child, "/system/limittest", nullptr, &attributes,
                        const_cast<char* const*>(arguments), environ) == 0,
            "could not start a child");
    posix_spawnattr_destroy(&attributes);
    int status = 0;
    Require(waitpid(child, &status, 0) == child, "could not wait for a child");
    return WIFEXITED(status) ? WEXITSTATUS(status) : 255;
}

Holder StartHolder(const char* kind)
{
    int release[2];
    int ready[2];
    Require(pipe(release) == 0 && pipe(ready) == 0, "could not make pipes");
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_adddup2(&actions, release[0], 0);
    posix_spawn_file_actions_adddup2(&actions, ready[1], 1);
    const int ends[] = {release[0], release[1], ready[0], ready[1]};
    for (const int descriptor : ends)
    {
        posix_spawn_file_actions_addclose(&actions, descriptor);
    }
    posix_spawnattr_t attributes;
    posix_spawnattr_init(&attributes);
    posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETPGROUP | POSIX_SPAWN_BACKGROUND);
    posix_spawnattr_setpgroup(&attributes, 0);
    posix_spawnattr_setcredentials_np(&attributes, TestUser, TestUser, nullptr, 0, 022);
    posix_spawnattr_setrights_np(&attributes, FEATHER_RIGHTS_ALL);
    const char* const arguments[] = {"limittest", "child", kind, nullptr};
    Holder holder = {};
    Require(posix_spawn(&holder.process, "/system/limittest", &actions, &attributes,
                        const_cast<char* const*>(arguments), environ) == 0,
            "could not start the holder");
    posix_spawn_file_actions_destroy(&actions);
    posix_spawnattr_destroy(&attributes);
    close(release[0]);
    close(ready[1]);
    holder.release = release[1];
    holder.ready = ready[0];
    return holder;
}

int Reap(const Holder& holder)
{
    int status = 0;
    Require(waitpid(holder.process, &status, 0) == holder.process, "could not wait for the holder");
    return WIFEXITED(status) ? WEXITSTATUS(status) : 255;
}

void WaitReady(const Holder& holder)
{
    char byte = 0;
    if (read(holder.ready, &byte, 1) != 1 || byte != 'R')
    {
        printf("limittest: %s: the holder ended before it was ready, with status %d\n", command,
               Reap(holder));
        exit(1);
    }
}

int Finish(const Holder& holder)
{
    close(holder.release);
    close(holder.ready);
    return Reap(holder);
}

void WaitGone()
{
    for (int step = 0; step < WaitSteps; ++step)
    {
        if (!ReadAccount(TestUser).found)
        {
            return;
        }
        User::Sleep(50);
    }
    const Account account = ReadAccount(TestUser);
    printf("limittest: %s: user %u still holds %llu processes, %llu pages and %llu bytes\n",
           command, TestUser, static_cast<unsigned long long>(account.processes),
           static_cast<unsigned long long>(account.pages),
           static_cast<unsigned long long>(account.bytes));
    exit(1);
}

struct Kind
{
    const char* name;
    // Whether uid 0 and the second user are tried while the user is at the limit. Not for objects:
    // the pages of all memory objects together are capped at half the frames, for everyone.
    bool probe;
};

void CheckKind(const Kind& kind)
{
    command = kind.name;
    RemoveTmp();
    Require(!ReadAccount(TestUser).found, "user 1000 held something before the check");
    const Holder holder = StartHolder(kind.name);
    WaitReady(holder);
    Require(ReadAccount(TestUser).found, "the holder is not in /proc/accounts");
    if (kind.probe)
    {
        Require(RunChild(-1, "probe") == 0, "uid 0 was refused while user 1000 was at its limit");
        Require(RunChild(OtherUser, "probe") == 0,
                "a second user was refused while user 1000 was at its limit");
    }
    if (strcmp(kind.name, "procs") == 0)
    {
        Require(RunChild(TestUser, "nop") == 0,
                "a login of the full user was refused its sixteenth");
    }
    RequireCount(Finish(holder), 0, "the holder's status");
    WaitGone();
    RemoveTmp();
}

void CheckKill()
{
    command = "kill";
    RemoveTmp();
    const long free_before = MemoryKb("MemFree");
    const Holder holder = StartHolder("all");
    WaitReady(holder);
    const Account held = ReadAccount(TestUser);
    Require(held.found && held.processes == static_cast<uint64_t>(ProcessLimit),
            "the user was not at 128 processes");
    Require(kill(-holder.process, SIGKILL) == 0, "could not kill the holder's group");
    close(holder.release);
    close(holder.ready);
    Reap(holder);
    WaitGone();
    const long free_after = MemoryKb("MemFree");
    if (free_after + MemoryToleranceKb < free_before)
    {
        printf("limittest: kill: MemFree was %ld kB before and %ld kB after the user's group "
               "was killed\n",
               free_before, free_after);
        exit(1);
    }
}

void CheckT24()
{
    static const Kind Kinds[] = {
        {"procs", true},   {"conns", true}, {"names", true},   {"ptys", true},
        {"entries", true}, {"bytes", true}, {"regions", true}, {"objects", false},
    };
    for (const Kind& kind : Kinds)
    {
        CheckKind(kind);
    }
    CheckKill();
    puts("limittest: t24 ok, user 1000 was refused its 128th process (sudos waiting among them), "
         "65th socket pair, 33rd name, 5th pseudo-terminal, 33rd /tmp entry, bytes past a quarter "
         "of /tmp, 257th object region and objects past half the frames, while uid 0 and user "
         "1001 were not, a login of the full user started, and a kill of the user's group gave "
         "back every charge");
}

void CheckList()
{
    puts("limittest: covered T24 limits of processes, local connections, names, pseudo-terminals, "
         "/tmp entries and bytes, object regions and object pages, and what a kill gives back");
    puts("limittest: not covered TCP rings that are never read (QEMU's network has no peer to "
         "fill them), disk files, descriptors in flight, a second user at the object limit");
}

constexpr char Help[] =
    "usage: limittest t24|list\n"
    "Fills user 1000's accounts to their limits (security design T24); list names what is "
    "covered.";

// A holder is started by uid 0 with SpawnWith, so its own charges may pass each limit by a
// sixteenth; the worker it starts is a plain child and meets the limits themselves.
[[noreturn]] void Launch(const char* kind)
{
    const char* const arguments[] = {"limittest", "child", kind, "run", nullptr};
    pid_t worker = 0;
    posix_spawnattr_t attributes;
    posix_spawnattr_init(&attributes);
    posix_spawnattr_setrights_np(&attributes, FEATHER_RIGHTS_ALL);
    Require(posix_spawn(&worker, "/system/limittest", nullptr, &attributes,
                        const_cast<char* const*>(arguments), environ) == 0,
            "could not start the worker");
    int status = 0;
    Require(waitpid(worker, &status, 0) == worker, "could not wait for the worker");
    exit(WIFEXITED(status) ? WEXITSTATUS(status) : 255);
}

[[noreturn]] void Child(const char* kind, bool worker)
{
    command = kind;
    if (!worker && strcmp(kind, "nop") != 0 && strcmp(kind, "probe") != 0 &&
        strcmp(kind, "object") != 0)
    {
        Launch(kind);
    }
    if (strcmp(kind, "nop") == 0)
    {
        exit(0);
    }
    if (strcmp(kind, "probe") == 0)
    {
        Probe();
        exit(0);
    }
    if (strcmp(kind, "object") == 0)
    {
        ObjectChild();
    }
    if (strcmp(kind, "names") == 0)
    {
        FillNames();
    }
    else if (strcmp(kind, "conns") == 0)
    {
        FillConnections();
    }
    else if (strcmp(kind, "ptys") == 0)
    {
        FillPtys();
    }
    else if (strcmp(kind, "regions") == 0)
    {
        FillRegions();
    }
    else if (strcmp(kind, "entries") == 0)
    {
        FillEntries();
        exit(0);
    }
    else if (strcmp(kind, "bytes") == 0)
    {
        FillBytes();
        exit(0);
    }
    else if (strcmp(kind, "procs") == 0)
    {
        FillProcesses();
        exit(0);
    }
    else if (strcmp(kind, "objects") == 0)
    {
        RaiseChildLimit();
        const int made = FillObjects(-1);
        CheckObjectPages(made);
        ReadyAndHold();
        ReleaseObjects();
        exit(0);
    }
    else if (strcmp(kind, "all") == 0)
    {
        Everything();
        exit(0);
    }
    else
    {
        fprintf(stderr, "limittest: no child %s\n", kind);
        exit(1);
    }
    ReadyAndHold();
    exit(0);
}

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
        Child(argv[2], argc >= 4 && strcmp(argv[3], "run") == 0);
    }
    if (argc == 2 && strcmp(argv[1], "t24") == 0)
    {
        CheckT24();
        return 0;
    }
    if (argc == 2 && strcmp(argv[1], "list") == 0)
    {
        CheckList();
        return 0;
    }
    puts(Help);
    return 1;
}
