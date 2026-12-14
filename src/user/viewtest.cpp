#include "command_line.h"
#include "process_table.h"
#include "syscall.h"

#include <atomic>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <featheros/security.h>
#include <initializer_list>
#include <pthread.h>
#include <spawn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

namespace
{

namespace User = FeatherOS::User;

constexpr uint32_t TestUser = 1000;
constexpr uint32_t OtherUser = 1001;
constexpr int RaceRounds = 10000;
constexpr int StandardEntries = 8;

constexpr char Base[] = "/home/feather/viewtest";
constexpr char InDirectory[] = "/home/feather/viewtest/v";
constexpr char InFile[] = "/home/feather/viewtest/v/file";
constexpr char InNew[] = "/home/feather/viewtest/v/new";
constexpr char InMoved[] = "/home/feather/viewtest/v/moved";
constexpr char InSub[] = "/home/feather/viewtest/v/sub";
constexpr char InLink[] = "/home/feather/viewtest/v/link";
constexpr char InHard[] = "/home/feather/viewtest/v/hard";
constexpr char InLocked[] = "/home/feather/viewtest/v/locked";
constexpr char InToOut[] = "/home/feather/viewtest/v/to-out";
constexpr char InNarrow[] = "/home/feather/viewtest/v/dir";
constexpr char InNarrowFile[] = "/home/feather/viewtest/v/dir/inner";
constexpr char Climb[] = "/home/feather/viewtest/v/../out/file";
constexpr char RoDirectory[] = "/home/feather/viewtest/ro";
constexpr char RoFile[] = "/home/feather/viewtest/ro/file";
constexpr char RoNew[] = "/home/feather/viewtest/ro/new";
constexpr char FileEntry[] = "/home/feather/viewtest/f";
constexpr char Beside[] = "/home/feather/viewtest/g";
constexpr char Renamed[] = "/home/feather/viewtest/v2";
constexpr char OutDirectory[] = "/home/feather/viewtest/out";
constexpr char OutFile[] = "/home/feather/viewtest/out/file";
constexpr char OutNew[] = "/home/feather/viewtest/out/new";
constexpr char OutToIn[] = "/home/feather/viewtest/out/to-in";
constexpr char PrivDirectory[] = "/home/feather/viewtest/priv";
constexpr char PrivFile[] = "/home/feather/viewtest/priv/secret";
constexpr char Alias[] = "/home/feather/viewtest/lnk";
constexpr char RaceIn[] = "/home/feather/viewtest/rv/in";
constexpr char RaceOut[] = "/home/feather/viewtest/rv/out";
constexpr char RaceLink[] = "/home/feather/viewtest/rv/in/l";
constexpr char RaceStage[] = "/home/feather/viewtest/rv/in/t";
constexpr char RaceRead[] = "/home/feather/viewtest/rv/in/l/f";
constexpr char RaceInside[] = "/home/feather/viewtest/rv/in/ok";
constexpr char RaceOutside[] = "/home/feather/viewtest/rv/out/secret";
constexpr char InsideText[] = "inside";
constexpr char RaceInText[] = "IN";
constexpr char RaceOutText[] = "OUT";
constexpr char OutsideText[] = "OUTSIDE";

const char* command = "";

[[noreturn]] void Fail(const char* what)
{
    printf("viewtest: %s: %s (errno %d)\n", command, what, errno);
    exit(1);
}

void Require(bool condition, const char* what)
{
    if (!condition)
    {
        Fail(what);
    }
}

void RequireErrno(long result, int error, const char* what)
{
    if (result != -1 || errno != error)
    {
        printf("viewtest: %s: %s (result %ld, errno %d, wanted %d)\n", command, what, result, errno,
               error);
        exit(1);
    }
}

void RequireError(uint64_t result, uint64_t error, const char* what)
{
    if (result != error)
    {
        printf("viewtest: %s: %s (result %llu, wanted %llu)\n", command, what,
               static_cast<unsigned long long>(result), static_cast<unsigned long long>(error));
        exit(1);
    }
}

void RequireSpawn(int error, int wanted, const char* what)
{
    if (error != wanted)
    {
        printf("viewtest: %s: %s (posix_spawn gave %d, wanted %d)\n", command, what, error, wanted);
        exit(1);
    }
}

void RequireContent(const char* path, const char* text, const char* what)
{
    char buffer[32] = {};
    const int descriptor = open(path, O_RDONLY);
    Require(descriptor >= 0, what);
    const ssize_t length = read(descriptor, buffer, sizeof(buffer) - 1);
    close(descriptor);
    Require(length == static_cast<ssize_t>(strlen(text)) && memcmp(buffer, text, strlen(text)) == 0,
            what);
}

void RequireDirectoryRefused(const char* path, int error, const char* what)
{
    DIR* directory = opendir(path);
    if (directory != nullptr)
    {
        closedir(directory);
        Fail(what);
    }
    RequireErrno(-1, error, what);
}

void RemoveTree(const char* path)
{
    struct stat information;
    if (lstat(path, &information) != 0)
    {
        return;
    }
    if (!S_ISDIR(information.st_mode))
    {
        unlink(path);
        return;
    }
    DIR* directory = opendir(path);
    if (directory != nullptr)
    {
        while (const dirent* entry = readdir(directory))
        {
            if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0)
            {
                continue;
            }
            char child[256];
            snprintf(child, sizeof(child), "%s/%s", path, entry->d_name);
            RemoveTree(child);
        }
        closedir(directory);
    }
    rmdir(path);
}

void Directory(const char* path, uid_t owner, mode_t mode)
{
    Require(mkdir(path, mode) == 0 && chown(path, owner, owner) == 0 && chmod(path, mode) == 0,
            "could not make a fixture directory");
}

void File(const char* path, const char* text, uid_t owner, mode_t mode)
{
    const int descriptor = open(path, O_WRONLY | O_CREAT | O_TRUNC, mode);
    Require(descriptor >= 0, "could not make a fixture file");
    Require(write(descriptor, text, strlen(text)) == static_cast<ssize_t>(strlen(text)),
            "could not fill a fixture file");
    close(descriptor);
    Require(chown(path, owner, owner) == 0 && chmod(path, mode) == 0,
            "could not set a fixture file's owner");
}

void Symlink(const char* target, const char* path)
{
    Require(symlink(target, path) == 0, "could not make a fixture link");
}

void MakeFixture()
{
    RemoveTree(Base);
    Directory(Base, TestUser, 0755);
    Directory(InDirectory, TestUser, 0755);
    File(InFile, InsideText, TestUser, 0644);
    File(InLocked, "locked", 0, 0600);
    Directory(InNarrow, TestUser, 0755);
    File(InNarrowFile, "narrow", TestUser, 0644);
    Symlink(OutFile, InToOut);
    Directory(RoDirectory, TestUser, 0755);
    File(RoFile, "readonly", TestUser, 0644);
    File(FileEntry, "entry", TestUser, 0644);
    Directory(OutDirectory, TestUser, 0755);
    File(OutFile, OutsideText, TestUser, 0644);
    Symlink(InFile, OutToIn);
    Directory(PrivDirectory, 0, 0700);
    File(PrivFile, "secret", 0, 0600);
    Symlink(InDirectory, Alias);
    char path[64];
    snprintf(path, sizeof(path), "%s/rv", Base);
    Directory(path, TestUser, 0755);
    Directory(RaceIn, TestUser, 0755);
    Directory(RaceOut, TestUser, 0755);
    Directory(RaceInside, TestUser, 0755);
    Directory(RaceOutside, TestUser, 0755);
    snprintf(path, sizeof(path), "%s/f", RaceInside);
    File(path, RaceInText, TestUser, 0644);
    snprintf(path, sizeof(path), "%s/f", RaceOutside);
    File(path, RaceOutText, TestUser, 0644);
}

// The caller's view of /system and the test folders, then libc's four devices.
int StandardView(feather_view_entry* out)
{
    static const feather_view_entry entries[] = {
        {"/system", FEATHER_VIEW_READ | FEATHER_VIEW_EXECUTE},
        {InDirectory, FEATHER_VIEW_READ | FEATHER_VIEW_WRITE},
        {RoDirectory, FEATHER_VIEW_READ},
        {FileEntry, FEATHER_VIEW_READ | FEATHER_VIEW_WRITE},
    };
    return feather_view_with_devices(entries, 4, out, FEATHER_VIEW_MAXIMUM);
}

struct Run
{
    uint32_t user = 0;
    unsigned long long rights = 0;
    const feather_view_entry* view = nullptr;
    int view_count = 0;
};

int Start(const char* const* arguments, const Run& run, pid_t* child)
{
    posix_spawnattr_t attributes;
    posix_spawnattr_init(&attributes);
    if (run.user != 0)
    {
        posix_spawnattr_setcredentials_np(&attributes, run.user, run.user, nullptr, 0, 022);
        posix_spawnattr_setrights_np(&attributes, run.rights);
    }
    if (run.view != nullptr)
    {
        posix_spawnattr_setview_np(&attributes, run.view, run.view_count);
    }
    const int error = posix_spawn(child, "/system/viewtest", nullptr, &attributes,
                                  const_cast<char* const*>(arguments), environ);
    posix_spawnattr_destroy(&attributes);
    return error;
}

int Finish(pid_t child)
{
    int status = 0;
    Require(waitpid(child, &status, 0) == child, "could not wait for a child");
    return WIFEXITED(status) ? WEXITSTATUS(status) : 255;
}

void RunConfinedAsUser(const char* kind, const char* argument, uint32_t user,
                       unsigned long long rights, const char* what)
{
    feather_view_entry view[FEATHER_VIEW_MAXIMUM];
    const int count = StandardView(view);
    Require(count == StandardEntries, "the standard view did not build");
    Run run;
    run.user = user;
    run.rights = rights;
    run.view = view;
    run.view_count = count;
    const char* const arguments[] = {"viewtest", "child", kind, argument, nullptr};
    pid_t child = 0;
    RequireSpawn(Start(arguments, run, &child), 0, "could not start the confined child");
    const int status = Finish(child);
    if (status != 0)
    {
        printf("viewtest: %s: %s ended with status %d\n", command, what, status);
        exit(1);
    }
}

void CheckConfinement()
{
    struct feather_credentials credentials;
    Require(feather_credentials(&credentials) == 0, "feather_credentials failed");
    Require((credentials.flags & FEATHER_CREDENTIAL_CONFINED) != 0 && credentials.view_count != 0,
            "the child does not report a view");
}

void Outside()
{
    struct stat information;
    char text[64];
    RequireErrno(open(OutFile, O_RDONLY), ENOENT, "an existing file outside the view opened");
    RequireErrno(open(OutNew, O_RDONLY), ENOENT, "a missing file outside the view is not ENOENT");
    RequireErrno(open("/etc/passwd", O_RDONLY), ENOENT, "/etc/passwd opened");
    RequireErrno(stat(OutFile, &information), ENOENT, "stat outside the view");
    RequireErrno(access(OutFile, F_OK), ENOENT, "access outside the view");
    RequireErrno(open(OutNew, O_WRONLY | O_CREAT, 0644), ENOENT, "created a file outside");
    RequireErrno(mkdir(OutNew, 0755), ENOENT, "made a directory outside");
    RequireErrno(unlink(OutFile), ENOENT, "unlinked a file outside");
    RequireErrno(symlink("x", OutNew), ENOENT, "made a link outside");
    RequireErrno(link(InFile, OutNew), ENOENT, "linked a file to outside");
    RequireErrno(link(OutFile, InNew), ENOENT, "linked a file from outside");
    RequireErrno(rename(InFile, OutNew), ENOENT, "renamed a file to outside");
    RequireErrno(rename(OutFile, InNew), ENOENT, "renamed a file from outside");
    RequireErrno(chmod(OutFile, 0600), ENOENT, "chmod outside");
    RequireErrno(chown(OutFile, TestUser, TestUser), ENOENT, "chown outside");
    RequireErrno(readlink(OutToIn, text, sizeof(text)), ENOENT, "read a link outside");
    RequireErrno(chdir(OutDirectory), ENOENT, "chdir outside");
    RequireDirectoryRefused(OutDirectory, ENOENT, "listed a directory outside");
    RequireErrno(open(Climb, O_RDONLY), ENOENT, "left the view by .. and opened a file");
    RequireErrno(open(InToOut, O_RDONLY), ENOENT, "followed a link inside to a file outside");
    RequireErrno(open(OutToIn, O_RDONLY), ENOENT, "opened a file by a link outside the view");
    RequireErrno(stat(PrivDirectory, &information), ENOENT,
                 "an unsearchable directory outside is not ENOENT");
    RequireErrno(open(PrivFile, O_RDONLY), ENOENT,
                 "the view did not come before the mode outside the view");
    // A name beside a file entry is outside the view, so S4-2 answers ENOENT where the design's
    // table says EACCES.
    RequireErrno(open(Beside, O_WRONLY | O_CREAT, 0644), ENOENT, "created beside a file entry");
    RequireErrno(mkdir(Beside, 0755), ENOENT, "made a directory beside a file entry");
}

void Denied()
{
    RequireErrno(open(RoFile, O_WRONLY), EACCES, "opened a read-only entry's file for writing");
    RequireErrno(open(RoNew, O_WRONLY | O_CREAT, 0644), EACCES, "created in a read-only entry");
    RequireErrno(mkdir(RoNew, 0755), EACCES, "made a directory in a read-only entry");
    RequireErrno(unlink(RoFile), EACCES, "unlinked in a read-only entry");
    RequireErrno(rename(RoFile, RoNew), EACCES, "renamed inside a read-only entry");
    RequireErrno(rename(RoFile, InMoved), EACCES, "renamed out of a read-only entry");
    RequireErrno(rename(InFile, RoNew), EACCES, "renamed into a read-only entry");
    RequireErrno(chmod(RoFile, 0600), EACCES, "chmod in a read-only entry");
    RequireErrno(chown(RoFile, TestUser, TestUser), EACCES, "chown in a read-only entry");
    RequireErrno(symlink("x", RoNew), EACCES, "made a link in a read-only entry");
    RequireErrno(link(InFile, RoNew), EACCES, "linked into a read-only entry");
    RequireErrno(link(RoFile, InHard), EACCES, "linked a read-only file into a writable entry");
    RequireErrno(open("/dev/zero", O_WRONLY), EACCES, "wrote /dev/zero");
    RequireErrno(open(InLocked, O_RDONLY), EACCES, "a mode refusal inside the view is not EACCES");

    RequireErrno(rmdir(InDirectory), EACCES, "removed the entry itself");
    RequireErrno(rename(InDirectory, Renamed), EACCES, "renamed the entry itself");
    RequireErrno(rmdir(RoDirectory), EACCES, "removed a read-only entry itself");
    RequireErrno(unlink(FileEntry), EACCES, "unlinked a file entry");
}

void Above()
{
    struct stat information;
    Require(stat("/", &information) == 0, "stat of / was refused");
    Require(stat("/home", &information) == 0, "stat of /home was refused");
    Require(stat(Base, &information) == 0, "stat above an entry was refused");
    DIR* above = opendir(Base);
    if (above != nullptr)
    {
        errno = 0;
        Require(readdir(above) == nullptr && errno == EACCES, "listed a directory above an entry");
        closedir(above);
    }
    else
    {
        RequireErrno(-1, EACCES, "opened a directory above an entry");
    }
    Require(chdir(Base) == 0, "chdir above an entry was refused");
    RequireContent("v/file", InsideText, "a relative path into an entry");
    RequireErrno(open("out/file", O_RDONLY), ENOENT, "a relative path outside the view opened");
    Require(chdir("/") == 0, "chdir to / was refused");
}

void Inside()
{
    struct stat information;
    char text[64];
    RequireContent(InFile, InsideText, "could not read a file in a read-write entry");
    int descriptor = open(InFile, O_RDWR);
    Require(descriptor >= 0 && write(descriptor, InsideText, sizeof(InsideText) - 1) ==
                                   static_cast<ssize_t>(sizeof(InsideText) - 1),
            "could not write a file in a read-write entry");
    close(descriptor);
    descriptor = open(InNew, O_WRONLY | O_CREAT | O_EXCL, 0644);
    Require(descriptor >= 0, "could not create a file in a read-write entry");
    close(descriptor);
    Require(chmod(InNew, 0600) == 0, "chmod in a read-write entry");
    Require(chown(InNew, TestUser, TestUser) == 0, "chown in a read-write entry");
    Require(rename(InNew, InMoved) == 0, "rename inside an entry");
    Require(unlink(InMoved) == 0, "unlink in an entry");
    Require(mkdir(InSub, 0755) == 0 && rmdir(InSub) == 0, "mkdir and rmdir in an entry");
    Require(symlink("file", InLink) == 0, "symlink in an entry");
    Require(readlink(InLink, text, sizeof(text)) == 4, "readlink in an entry");
    RequireContent(InLink, InsideText, "followed a link inside an entry");
    Require(unlink(InLink) == 0, "unlink of a link");
    Require(link(InFile, InHard) == 0, "link inside an entry");
    Require(unlink(InHard) == 0, "unlink of a hard link inside an entry");
    Require(stat(InFile, &information) == 0 && access(InFile, F_OK) == 0, "stat inside an entry");
    Require(readlink(InToOut, text, sizeof(text)) > 0, "read the text of a link inside the view");
    DIR* directory = opendir(InDirectory);
    Require(directory != nullptr, "listed an entry");
    closedir(directory);

    RequireContent(RoFile, "readonly", "could not read a read-only entry");
    directory = opendir(RoDirectory);
    Require(directory != nullptr, "listed a read-only entry");
    closedir(directory);

    descriptor = open(FileEntry, O_RDWR);
    Require(descriptor >= 0 && write(descriptor, "entry", 5) == 5, "could not write a file entry");
    close(descriptor);

    descriptor = open("/dev/null", O_RDWR);
    Require(descriptor >= 0 && write(descriptor, "x", 1) == 1, "could not write /dev/null");
    close(descriptor);
    descriptor = open("/dev/zero", O_RDONLY);
    Require(descriptor >= 0 && read(descriptor, text, 4) == 4, "could not read /dev/zero");
    close(descriptor);
    descriptor = open("/dev/random", O_RDONLY);
    Require(descriptor >= 0 && read(descriptor, text, 4) == 4, "could not read /dev/random");
    close(descriptor);
}

void Programs()
{
    pid_t child = 0;
    const char* const outside[] = {"/bin/ls", nullptr};
    RequireSpawn(posix_spawn(&child, "/bin/ls", nullptr, nullptr, const_cast<char* const*>(outside),
                             environ),
                 ENOENT, "started a program outside the view");
    const char* const data[] = {InFile, nullptr};
    RequireSpawn(
        posix_spawn(&child, InFile, nullptr, nullptr, const_cast<char* const*>(data), environ),
        EACCES, "started a file in an entry without x");
    const char* const nop[] = {"viewtest", "child", "nop", nullptr};
    RequireSpawn(posix_spawn(&child, "/system/viewtest", nullptr, nullptr,
                             const_cast<char* const*>(nop), environ),
                 0, "could not start a program in an entry with x");
    Require(Finish(child) == 0, "the program in the view failed");
}

void TableChild()
{
    CheckConfinement();
    Outside();
    Denied();
    Above();
    Inside();
    Programs();
}

void NarrowChild()
{
    RequireContent(InNarrowFile, "narrow", "could not read the narrower entry");
    RequireErrno(open(InNarrowFile, O_WRONLY), EACCES, "wrote below a read-only narrower entry");
    RequireErrno(open(InFile, O_RDONLY), ENOENT, "read a file beside the narrower entry");
    RequireErrno(open(OutFile, O_RDONLY), ENOENT, "read a file outside the narrower entry");
}

void ReadOnlyChild()
{
    RequireContent(InFile, InsideText, "could not read an entry narrowed to read");
    RequireErrno(open(InFile, O_WRONLY), EACCES, "wrote an entry narrowed to read");
}

void InheritChild()
{
    CheckConfinement();
    RequireErrno(open(OutFile, O_RDONLY), ENOENT, "a child without its own view left its parent's");
    RequireContent(InFile, InsideText, "a child without its own view lost its parent's entries");
}

bool Captured(const char* const* arguments, char* output, size_t capacity, int* status)
{
    int out[2];
    Require(pipe(out) == 0, "could not make a pipe");
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_addopen(&actions, 0, "/dev/null", O_RDONLY, 0);
    posix_spawn_file_actions_adddup2(&actions, out[1], 1);
    posix_spawn_file_actions_adddup2(&actions, out[1], 2);
    posix_spawn_file_actions_addclose(&actions, out[0]);
    posix_spawn_file_actions_addclose(&actions, out[1]);
    pid_t child = 0;
    const int error = posix_spawn(&child, arguments[0], &actions, nullptr,
                                  const_cast<char* const*>(arguments), environ);
    posix_spawn_file_actions_destroy(&actions);
    close(out[1]);
    if (error != 0)
    {
        close(out[0]);
        return false;
    }
    size_t used = 0;
    for (ssize_t got = 0; (got = read(out[0], output + used, capacity - 1 - used)) > 0;)
    {
        used += static_cast<size_t>(got);
    }
    output[used] = '\0';
    close(out[0]);
    *status = Finish(child);
    return true;
}

constexpr char NotSetId[] = "not set-user-ID root here";

// confined: the caller's view must make the set-user-ID bit count for nothing, so sudo runs as the
// caller and says so; the open run is the control, which gets past that check.
void SetIdChild(bool confined)
{
    if (confined)
    {
        CheckConfinement();
    }
    const char* const arguments[] = {"/system/sudo", "-S", "true", nullptr};
    char output[512];
    int status = 0;
    Require(Captured(arguments, output, sizeof(output), &status), "could not start sudo");
    const bool ran_as_caller = strstr(output, NotSetId) != nullptr;
    if (ran_as_caller != confined)
    {
        printf("viewtest: %s: sudo %s as the caller (output: %s)\n", command,
               ran_as_caller ? "ran" : "did not run", output);
        exit(1);
    }
}

void NestChild()
{
    CheckConfinement();
    pid_t child = 0;
    constexpr unsigned int Rx = FEATHER_VIEW_READ | FEATHER_VIEW_EXECUTE;
    constexpr unsigned int Rw = FEATHER_VIEW_READ | FEATHER_VIEW_WRITE;
    struct Attempt
    {
        const char* what;
        feather_view_entry entries[2];
        int wanted;
    };
    const Attempt attempts[] = {
        {"a wider path", {{"/system", Rx}, {"/home", FEATHER_VIEW_READ}}, EPERM},
        {"the root", {{"/system", Rx}, {"/", FEATHER_VIEW_READ}}, EPERM},
        {"more bits", {{"/system", Rx}, {InDirectory, Rw | FEATHER_VIEW_EXECUTE}}, EPERM},
        {"write on a read-only entry", {{"/system", Rx}, {RoDirectory, Rw}}, EPERM},
        {"a path it cannot name", {{"/system", Rx}, {OutDirectory, FEATHER_VIEW_READ}}, ENOENT},
    };
    for (const Attempt& attempt : attempts)
    {
        feather_view_entry view[FEATHER_VIEW_MAXIMUM];
        const int count = feather_view_with_devices(attempt.entries, 2, view, FEATHER_VIEW_MAXIMUM);
        Run run;
        run.view = view;
        run.view_count = count;
        const char* const arguments[] = {"viewtest", "child", "nop", nullptr};
        RequireSpawn(Start(arguments, run, &child), attempt.wanted, attempt.what);
    }

    const feather_view_entry narrower_entries[] = {{"/system", Rx}, {InNarrow, FEATHER_VIEW_READ}};
    const feather_view_entry fewer_entries[] = {{"/system", Rx}, {InDirectory, FEATHER_VIEW_READ}};
    const struct
    {
        const char* kind;
        const feather_view_entry* entries;
    } narrower[] = {{"narrow", narrower_entries}, {"readonly", fewer_entries}};
    for (const auto& item : narrower)
    {
        feather_view_entry view[FEATHER_VIEW_MAXIMUM];
        const int count = feather_view_with_devices(item.entries, 2, view, FEATHER_VIEW_MAXIMUM);
        Run run;
        run.view = view;
        run.view_count = count;
        const char* const arguments[] = {"viewtest", "child", item.kind, nullptr};
        RequireSpawn(Start(arguments, run, &child), 0, "a narrower view was refused");
        Require(Finish(child) == 0, "the grandchild with a narrower view failed");
    }

    const char* const inherit[] = {"viewtest", "child", "inherit", nullptr};
    RequireSpawn(Start(inherit, Run(), &child), 0, "a spawn without a view failed");
    Require(Finish(child) == 0, "a grandchild without its own view did not share its parent's");
}

struct Race
{
    std::atomic<bool> stop{false};
};

void* Swapper(void* argument)
{
    Race* race = static_cast<Race*>(argument);
    for (unsigned round = 0; !race->stop.load(); round += 1)
    {
        unlink(RaceStage);
        if (symlink((round & 1) != 0 ? RaceOutside : RaceInside, RaceStage) == 0)
        {
            rename(RaceStage, RaceLink);
        }
    }
    return nullptr;
}

void RaceChild()
{
    CheckConfinement();
    Require(symlink(RaceInside, RaceLink) == 0, "could not make the swapped link");
    Race race;
    pthread_t thread;
    Require(pthread_create(&thread, nullptr, Swapper, &race) == 0, "could not start the swapper");
    int seen = 0;
    int refused = 0;
    const char* failure = nullptr;
    for (int round = 0; round < RaceRounds && failure == nullptr; round += 1)
    {
        const int descriptor = open(RaceRead, O_RDONLY);
        if (descriptor < 0)
        {
            if (errno == ENOENT)
            {
                refused += 1;
            }
            else
            {
                failure = "an open failed in an unexpected way";
            }
            continue;
        }
        char text[8] = {};
        const ssize_t length = read(descriptor, text, sizeof(text) - 1);
        close(descriptor);
        if (length == static_cast<ssize_t>(sizeof(RaceInText) - 1) &&
            memcmp(text, RaceInText, sizeof(RaceInText) - 1) == 0)
        {
            seen += 1;
        }
        else
        {
            failure = "read a file outside the view";
        }
    }
    race.stop.store(true);
    pthread_join(thread, nullptr);
    if (failure != nullptr)
    {
        Fail(failure);
    }
    if (seen == 0 || refused == 0)
    {
        printf("viewtest: %s: the swap never showed both names (seen %d, refused %d)\n", command,
               seen, refused);
        exit(1);
    }
}

void PassChild(int socket)
{
    CheckConfinement();
    RequireErrno(open(OutFile, O_RDONLY), ENOENT, "the child could open the file by name");
    alignas(8) char control[CMSG_SPACE(sizeof(int))] = {};
    char byte = 0;
    iovec vector = {&byte, 1};
    msghdr message = {};
    message.msg_iov = &vector;
    message.msg_iovlen = 1;
    message.msg_control = control;
    message.msg_controllen = sizeof(control);
    Require(recvmsg(socket, &message, 0) == 1, "no descriptor arrived");
    const cmsghdr* header = CMSG_FIRSTHDR(&message);
    Require(header != nullptr && header->cmsg_type == SCM_RIGHTS, "the message had no descriptor");
    int descriptor = -1;
    memcpy(&descriptor, CMSG_DATA(header), sizeof(descriptor));
    char text[16] = {};
    Require(read(descriptor, text, sizeof(text) - 1) == static_cast<ssize_t>(strlen(OutsideText)) &&
                strcmp(text, OutsideText) == 0,
            "could not read the passed descriptor");
    RequireErrno(write(descriptor, "x", 1), EBADF, "wrote a descriptor opened for reading");
}

void HoldChild(int pipe_end)
{
    char byte = 0;
    while (read(pipe_end, &byte, 1) > 0)
    {
    }
}

long ViewOriginOf(pid_t process)
{
    char path[48];
    snprintf(path, sizeof(path), "/proc/%d/status", static_cast<int>(process));
    char text[1024] = {};
    const int descriptor = open(path, O_RDONLY);
    if (descriptor < 0)
    {
        return -1;
    }
    const ssize_t length = read(descriptor, text, sizeof(text) - 1);
    close(descriptor);
    const char* line = length > 0 ? strstr(text, "ViewOrigin:\t") : nullptr;
    return line != nullptr ? strtol(line + strlen("ViewOrigin:\t"), nullptr, 10) : -1;
}

// A confined child that starts a narrower grandchild, sends its pid over `report`, and holds
// `pipe_end` as the grandchild does (docs/design/folder-grants.md D9).
void RelayChild(int pipe_end, int report)
{
    const feather_view_entry entries[] = {
        {"/system", FEATHER_VIEW_READ | FEATHER_VIEW_EXECUTE},
        {FileEntry, FEATHER_VIEW_READ},
    };
    feather_view_entry view[FEATHER_VIEW_MAXIMUM];
    Run run;
    run.view = view;
    run.view_count = feather_view_with_devices(entries, 2, view, FEATHER_VIEW_MAXIMUM);
    char number[16];
    snprintf(number, sizeof(number), "%d", pipe_end);
    const char* const arguments[] = {"viewtest", "child", "hold", number, nullptr};
    pid_t child = 0;
    RequireSpawn(Start(arguments, run, &child), 0, "could not start a narrower held grandchild");
    Require(write(report, &child, sizeof(child)) == static_cast<ssize_t>(sizeof(child)),
            "could not report the grandchild");
    HoldChild(pipe_end);
}

void OtherChild(const char* process)
{
    char path[48];
    snprintf(path, sizeof(path), "/proc/%s/view", process);
    RequireErrno(open(path, O_RDONLY), EACCES, "another user read /proc/<pid>/view");
}

void EntriesChild()
{
    User::ViewEntry good[FEATHER_VIEW_MAXIMUM + 1];
    for (User::ViewEntry& entry : good)
    {
        entry = {reinterpret_cast<uint64_t>(InDirectory), User::ViewRead, 0};
    }
    good[0] = {reinterpret_cast<uint64_t>("/system"), User::ViewRead | User::ViewExecute, 0};
    char long_path[1200];
    memset(long_path, 'a', sizeof(long_path));
    long_path[0] = '/';
    long_path[sizeof(long_path) - 1] = '\0';
    char priv_inner[64];
    snprintf(priv_inner, sizeof(priv_inner), "%s/x", PrivDirectory);

    auto spawn = [](uint64_t view, uint32_t count, bool flag)
    {
        User::SpawnRequest request = {};
        request.flags = flag ? User::SpawnSetView : 0;
        request.view = view;
        request.view_count = count;
        return User::SpawnWith("viewtest child nop", &request);
    };
    auto with = [&](const User::ViewEntry& entry)
    { return spawn(reinterpret_cast<uint64_t>(&entry), 1, true); };
    auto at = [](const char* path, uint32_t access, uint32_t reserved = 0)
    { return User::ViewEntry{reinterpret_cast<uint64_t>(path), access, reserved}; };

    RequireError(spawn(0x10, 1, true), User::SyscallErrorBadAddress, "a bad view address");
    User::ViewEntry bad_path = {0x10, User::ViewRead, 0};
    RequireError(with(bad_path), User::SyscallErrorBadAddress, "a bad path address");
    RequireError(with(at("/home/feather/viewtest/missing", User::ViewRead)),
                 User::SyscallErrorNotFound, "an entry that does not exist");
    RequireError(with(at(priv_inner, User::ViewRead)), User::SyscallErrorAccessDenied,
                 "an entry the caller may not search to");
    RequireError(with(at(long_path, User::ViewRead)), User::SyscallErrorNameTooLong,
                 "a path of 1199 characters");
    RequireError(with(at("tmp/viewtest/v", User::ViewRead)), User::SyscallErrorInvalidArgument,
                 "a relative path");
    RequireError(with(at(InDirectory, 0)), User::SyscallErrorInvalidArgument, "an access of 0");
    RequireError(with(at(InDirectory, 32)), User::SyscallErrorInvalidArgument, "an access of 32");
    RequireError(with(at(InDirectory, User::ViewHide | User::ViewRead)),
                 User::SyscallErrorInvalidArgument, "a hide with r");
    RequireError(with(at(InDirectory, User::ViewLift)), User::SyscallErrorInvalidArgument,
                 "a lift alone");
    RequireError(with(at(InDirectory, User::ViewRead, 1)), User::SyscallErrorInvalidArgument,
                 "a reserved field that is not 0");
    RequireError(spawn(reinterpret_cast<uint64_t>(good), 0, true),
                 User::SyscallErrorInvalidArgument, "no entries");
    RequireError(spawn(reinterpret_cast<uint64_t>(good), FEATHER_VIEW_MAXIMUM + 1, true),
                 User::SyscallErrorInvalidArgument, "17 entries");
    RequireError(spawn(reinterpret_cast<uint64_t>(good), 1, false),
                 User::SyscallErrorInvalidArgument, "a view without the flag");
    RequireError(spawn(0, 1, true), User::SyscallErrorInvalidArgument, "the flag with a null view");
    RequireError(spawn(0, 0, true), User::SyscallErrorInvalidArgument,
                 "the flag with a null view and no entries");

    for (const uint32_t count : {1U, 16U})
    {
        const uint64_t child = spawn(reinterpret_cast<uint64_t>(good), count, true);
        Require(!User::IsSyscallError(child), "a valid view was refused");
        uint64_t status = 1;
        Require(!User::IsSyscallError(User::Wait(child, &status)) && status == 0,
                "the child of a valid view failed");
    }
}

void NopChild() {}

void CheckEntries()
{
    command = "entries";
    MakeFixture();
    const char* const arguments[] = {"viewtest", "child", "entries", nullptr};
    Run run;
    run.user = TestUser;
    pid_t child = 0;
    RequireSpawn(Start(arguments, run, &child), 0, "could not start the child");
    const int status = Finish(child);
    RemoveTree(Base);
    if (status != 0)
    {
        printf("viewtest: entries: the child of the entry checks ended with status %d\n", status);
        exit(1);
    }
    puts("viewtest: entries ok, SpawnWith with a view gave EFAULT for a bad view or path address, "
         "ENOENT, EACCES and ENAMETOOLONG for an entry the caller cannot name, EINVAL for "
         "the malformed ones, and started a child for 1 and 16 entries");
}

void CheckT18()
{
    command = "t18";
    MakeFixture();
    RunConfinedAsUser("table", nullptr, TestUser, 0, "the child of the table");
    RemoveTree(Base);
    puts("viewtest: t18 ok, a child of user 1000 confined to /system, three folders, a file "
         "and libc's devices got ENOENT outside the view, EACCES inside without the bit, "
         "and could do its work inside");
}

void CheckT19()
{
    command = "t19";
    MakeFixture();
    RunConfinedAsUser("nest", nullptr, TestUser, 0, "the child that spawns children");
    feather_view_entry view[FEATHER_VIEW_MAXIMUM];
    const int count = StandardView(view);
    for (const bool confined : {true, false})
    {
        Run run;
        run.user = TestUser;
        run.rights = User::RightsAll;
        run.view = confined ? view : nullptr;
        run.view_count = confined ? count : 0;
        const char* const arguments[] = {"viewtest", "child", confined ? "setid-confined" : "setid",
                                         nullptr};
        pid_t child = 0;
        RequireSpawn(Start(arguments, run, &child), 0, "could not start the set-id check");
        const int status = Finish(child);
        if (status != 0)
        {
            printf("viewtest: t19: the set-id check %s ended with status %d\n",
                   confined ? "of the confined caller" : "of the control", status);
            exit(1);
        }
    }
    RemoveTree(Base);
    puts("viewtest: t19 ok, a confined child could start a child with a narrower view and "
         "was refused a wider one with EPERM, a child without a view shared its parent's, and "
         "a set-user-ID program ran as its confined caller");
}

void CheckT20()
{
    command = "t20";
    MakeFixture();
    feather_view_entry view[FEATHER_VIEW_MAXIMUM];
    static const feather_view_entry entries[] = {
        {"/system", FEATHER_VIEW_READ | FEATHER_VIEW_EXECUTE},
        {RaceIn, FEATHER_VIEW_READ | FEATHER_VIEW_WRITE},
    };
    const int count = feather_view_with_devices(entries, 2, view, FEATHER_VIEW_MAXIMUM);
    Run run;
    run.user = TestUser;
    run.view = view;
    run.view_count = count;
    const char* const arguments[] = {"viewtest", "child", "race", nullptr};
    pid_t child = 0;
    RequireSpawn(Start(arguments, run, &child), 0, "could not start the race child");
    const int status = Finish(child);
    RemoveTree(Base);
    if (status != 0)
    {
        printf("viewtest: t20: the racing child ended with status %d\n", status);
        exit(1);
    }
    puts("viewtest: t20 ok, 10000 opens below a link that another thread of the confined process "
         "swapped between a folder in the view and one outside it never read a file outside");
}

void CheckT21()
{
    command = "t21";
    MakeFixture();
    int sockets[2];
    Require(socketpair(AF_UNIX, SOCK_STREAM, 0, sockets) == 0, "could not make a socket pair");
    const int descriptor = open(OutFile, O_RDONLY);
    Require(descriptor >= 0, "could not open the outside file");

    feather_view_entry view[FEATHER_VIEW_MAXIMUM];
    Run run;
    run.user = TestUser;
    run.view = view;
    run.view_count = StandardView(view);
    char number[16];
    snprintf(number, sizeof(number), "%d", sockets[1]);
    const char* const arguments[] = {"viewtest", "child", "pass", number, nullptr};
    pid_t child = 0;
    RequireSpawn(Start(arguments, run, &child), 0, "could not start the receiving child");

    alignas(8) char control[CMSG_SPACE(sizeof(int))] = {};
    char byte = 'x';
    iovec vector = {&byte, 1};
    msghdr message = {};
    message.msg_iov = &vector;
    message.msg_iovlen = 1;
    message.msg_control = control;
    message.msg_controllen = sizeof(control);
    cmsghdr* header = CMSG_FIRSTHDR(&message);
    header->cmsg_level = SOL_SOCKET;
    header->cmsg_type = SCM_RIGHTS;
    header->cmsg_len = CMSG_LEN(sizeof(int));
    memcpy(CMSG_DATA(header), &descriptor, sizeof(descriptor));
    Require(sendmsg(sockets[0], &message, 0) == 1, "could not send the descriptor");
    const int status = Finish(child);
    RemoveTree(Base);
    if (status != 0)
    {
        printf("viewtest: t21: the receiving child ended with status %d\n", status);
        exit(1);
    }
    puts("viewtest: t21 ok, a confined child read a file outside its view through a descriptor "
         "passed over a socket pair, and a write on that read-only descriptor was EBADF");
}

constexpr char ExpectedView[] = "r-x /system\n"
                                "rw- /home/feather/viewtest/v\n"
                                "r-- /home/feather/viewtest/f\n"
                                "rw- /dev/null\n"
                                "r-- /dev/zero\n"
                                "r-- /dev/random\n"
                                "rw- /dev/tty\n";

void CheckProc()
{
    command = "proc";
    MakeFixture();
    static const feather_view_entry entries[] = {
        {"/system", FEATHER_VIEW_READ | FEATHER_VIEW_EXECUTE},
        {Alias, FEATHER_VIEW_READ | FEATHER_VIEW_WRITE},
        {FileEntry, FEATHER_VIEW_READ},
    };
    feather_view_entry view[FEATHER_VIEW_MAXIMUM];
    Run run;
    run.user = TestUser;
    run.view = view;
    run.view_count = feather_view_with_devices(entries, 3, view, FEATHER_VIEW_MAXIMUM);
    int gate[2];
    Require(pipe(gate) == 0, "could not make a pipe");
    // The child must not hold the write end, or closing it here would never end its read.
    fcntl(gate[1], F_SETFD, FD_CLOEXEC);
    char number[16];
    snprintf(number, sizeof(number), "%d", gate[0]);
    const char* const arguments[] = {"viewtest", "child", "hold", number, nullptr};
    pid_t child = 0;
    RequireSpawn(Start(arguments, run, &child), 0, "could not start the held child");

    char path[48];
    snprintf(path, sizeof(path), "/proc/%d/view", static_cast<int>(child));
    char text[512] = {};
    const int descriptor = open(path, O_RDONLY);
    Require(descriptor >= 0, "could not open /proc/<pid>/view of a live child");
    const ssize_t length = read(descriptor, text, sizeof(text) - 1);
    close(descriptor);
    struct stat information;
    const bool stated = stat(path, &information) == 0;

    char other[16];
    snprintf(other, sizeof(other), "%d", static_cast<int>(child));
    Run stranger;
    stranger.user = OtherUser;
    const char* const other_arguments[] = {"viewtest", "child", "other", other, nullptr};
    pid_t reader = 0;
    const int started = Start(other_arguments, stranger, &reader);
    const int other_status = started == 0 ? Finish(reader) : 255;

    // A grandchild with a narrower view keeps the origin of the confined process an unconfined
    // parent started.
    int report[2];
    Require(pipe(report) == 0, "could not make a pipe");
    fcntl(report[0], F_SETFD, FD_CLOEXEC);
    char report_number[16];
    snprintf(report_number, sizeof(report_number), "%d", report[1]);
    const char* const relay_arguments[] = {"viewtest", "child",       "relay",
                                           number,     report_number, nullptr};
    pid_t relay = 0;
    RequireSpawn(Start(relay_arguments, run, &relay), 0, "could not start the relay child");
    close(report[1]);
    pid_t grandchild = 0;
    const bool reported = read(report[0], &grandchild, sizeof(grandchild)) ==
                          static_cast<ssize_t>(sizeof(grandchild));
    close(report[0]);
    const long child_origin = ViewOriginOf(child);
    const long grandchild_origin = reported ? ViewOriginOf(grandchild) : -1;
    const long own_origin = ViewOriginOf(getpid());

    close(gate[1]);
    const int relay_status = Finish(relay);
    const int status = Finish(child);
    close(gate[0]);
    RemoveTree(Base);

    Require(relay_status == 0 && reported, "the relay child failed");
    if (child_origin != child || grandchild_origin != relay || own_origin != 0)
    {
        printf("viewtest: proc: view origins %ld (child %d), %ld (relay %d), %ld (self)\n",
               child_origin, static_cast<int>(child), grandchild_origin, static_cast<int>(relay),
               own_origin);
        exit(1);
    }

    if (length != static_cast<ssize_t>(sizeof(ExpectedView) - 1) || strcmp(text, ExpectedView) != 0)
    {
        printf("viewtest: proc: /proc/<pid>/view was \"%s\"\n", text);
        exit(1);
    }
    Require(stated && (information.st_mode & 07777) == 0400 && information.st_uid == TestUser,
            "/proc/<pid>/view is not mode 0400 and owned by the process's user");
    Require(started == 0 && other_status == 0, "another user could read /proc/<pid>/view");
    Require(status == 0, "the held child failed");

    const int own = open("/proc/self/view", O_RDONLY);
    Require(own >= 0 && read(own, text, sizeof(text)) == 0,
            "the view file of an unconfined process is not empty");
    close(own);
    puts("viewtest: proc ok, /proc/<pid>/view of a live confined child listed the resolved "
         "entries and the devices, is 0400 and the user's, was refused to another user and "
         "is empty for a process without a view, and a narrower grandchild kept its "
         "parent's view origin");
}

// init confines dhcp with the view= of its line (docs/design/security-S4.md 9); the paths are what
// init resolved, which differ between boots, so the check is on the bits and the text is printed.
void CheckDhcp()
{
    User::ProcessInfo table[User::MaximumListedProcesses];
    const size_t count = User::ReadProcessTable(table, sizeof(table) / sizeof(table[0]));
    unsigned long long process = 0;
    for (size_t index = 0; index < count; ++index)
    {
        if (strcmp(table[index].name, "dhcp") == 0)
        {
            process = table[index].pid;
        }
    }
    Require(process != 0, "no dhcp process is running");
    char path[48];
    snprintf(path, sizeof(path), "/proc/%llu/view", process);
    char text[512] = {};
    const int descriptor = open(path, O_RDONLY);
    Require(descriptor >= 0, "could not open /proc/<pid>/view of dhcp");
    const ssize_t length = read(descriptor, text, sizeof(text) - 1);
    close(descriptor);
    Require(length > 0, "dhcp has no view");

    static const char* const Bits[] = {"r-x", "r-x", "r--", "r--", "rw-", "r--", "r--", "rw-"};
    char shown[512] = {};
    size_t lines = 0;
    bool matches = true;
    for (const char* line = text; *line != '\0' && lines < 8;)
    {
        const char* end = strchr(line, '\n');
        matches = matches && end != nullptr && end - line > 4 &&
                  strncmp(line, Bits[lines], 3) == 0 && line[3] == ' ';
        const size_t size = end != nullptr ? static_cast<size_t>(end - line) : strlen(line);
        snprintf(shown + strlen(shown), sizeof(shown) - strlen(shown), "%s%.*s",
                 lines > 0 ? ", " : "", static_cast<int>(size), line);
        ++lines;
        line = end != nullptr ? end + 1 : line + size;
    }
    printf("viewtest: dhcp view: %s\n", shown);
    Require(lines == 8 && matches && text[length - 1] == '\n',
            "dhcp's view is not /system and /sbin rx, /etc and /dev/random r and the four devices");
    puts(
        "viewtest: dhcp ok, init gave dhcp a view of /system and /sbin (r-x), /etc and /dev/random "
        "(r--) and libc's four devices");
}

constexpr char Help[] =
    "usage: viewtest entries|t18|t19|t20|t21|proc|dhcp\n"
    "Checks the views of docs/design/security-S4.md on the machine, with children confined to\n"
    "folders of /home/feather/viewtest: entries the errors of SpawnWith's view, t18 every file "
    "call\n"
    "outside, inside without the bit and inside, t19 views within views and a set-user-ID\n"
    "program, t20 a link swapped between the view and outside, t21 a descriptor of a file\n"
    "outside passed over a socket pair, proc /proc/<pid>/view, dhcp the view init gave dhcp. Other "
    "arguments are the children\n"
    "these start.";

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
        const bool has_argument = argc >= 4;
        if (strcmp(kind, "nop") == 0)
        {
            NopChild();
        }
        else if (strcmp(kind, "table") == 0)
        {
            TableChild();
        }
        else if (strcmp(kind, "nest") == 0)
        {
            NestChild();
        }
        else if (strcmp(kind, "narrow") == 0)
        {
            NarrowChild();
        }
        else if (strcmp(kind, "readonly") == 0)
        {
            ReadOnlyChild();
        }
        else if (strcmp(kind, "inherit") == 0)
        {
            InheritChild();
        }
        else if (strcmp(kind, "setid") == 0 || strcmp(kind, "setid-confined") == 0)
        {
            SetIdChild(strcmp(kind, "setid-confined") == 0);
        }
        else if (strcmp(kind, "race") == 0)
        {
            RaceChild();
        }
        else if (strcmp(kind, "entries") == 0)
        {
            EntriesChild();
        }
        else if (strcmp(kind, "pass") == 0 && has_argument)
        {
            PassChild(static_cast<int>(strtol(argv[3], nullptr, 10)));
        }
        else if (strcmp(kind, "hold") == 0 && has_argument)
        {
            HoldChild(static_cast<int>(strtol(argv[3], nullptr, 10)));
        }
        else if (strcmp(kind, "relay") == 0 && argc > 4)
        {
            RelayChild(static_cast<int>(strtol(argv[3], nullptr, 10)),
                       static_cast<int>(strtol(argv[4], nullptr, 10)));
        }
        else if (strcmp(kind, "other") == 0 && has_argument)
        {
            OtherChild(argv[3]);
        }
        else
        {
            puts("usage: viewtest entries|t18|t19|t20|t21|proc|dhcp");
            return 1;
        }
        return 0;
    }
    if (argc == 2)
    {
        const char* const name = argv[1];
        if (strcmp(name, "entries") == 0)
        {
            CheckEntries();
        }
        else if (strcmp(name, "t18") == 0)
        {
            CheckT18();
        }
        else if (strcmp(name, "t19") == 0)
        {
            CheckT19();
        }
        else if (strcmp(name, "t20") == 0)
        {
            CheckT20();
        }
        else if (strcmp(name, "t21") == 0)
        {
            CheckT21();
        }
        else if (strcmp(name, "proc") == 0)
        {
            CheckProc();
        }
        else if (strcmp(name, "dhcp") == 0)
        {
            CheckDhcp();
        }
        else
        {
            puts("usage: viewtest entries|t18|t19|t20|t21|proc|dhcp|dhcp");
            return 1;
        }
        return 0;
    }
    puts("usage: viewtest entries|t18|t19|t20|t21|proc|dhcp");
    return 1;
}
