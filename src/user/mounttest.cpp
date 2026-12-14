// Security T26 and T30's removable cases (docs/design/removable-mount.md), run as uid 0 from the
// serial shell of SESSION_PART=mount: children of other users ask `desktop` to mount the hostile
// stick, and the mounted volume is checked from both sides.

#include "command_line.h"
#include "user/desktop/session/session_client.h"
#include "user/syscall.h"
#include "user/syscall_abi.h"

#include <errno.h>
#include <fcntl.h>
#include <featheros/security.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <string>
#include <string_view>

namespace
{

namespace Session = FeatherOS::Desktop::Session;
namespace User = FeatherOS::User;

constexpr uint32_t Person = 1000;
constexpr uint32_t Other = 1001;
constexpr char Point[] = "/media/sda1";
constexpr char SetIdCopy[] = "/mounttest-setid";

enum Exit : int
{
    Done = 0,
    Refused = 1,
    Failed = 2,
    NoAnswer = 3,
    NotSetId = 4,
    Bad = 5,
};

void Fail(const char* what)
{
    printf("mounttest: FAIL %s\n", what);
    fflush(stdout);
    exit(Bad);
}

std::string ReadText(const char* path)
{
    std::string text;
    const int descriptor = open(path, O_RDONLY);
    if (descriptor < 0)
    {
        return text;
    }
    char buffer[512];
    ssize_t count = 0;
    while ((count = read(descriptor, buffer, sizeof(buffer))) > 0)
    {
        text.append(buffer, static_cast<size_t>(count));
    }
    close(descriptor);
    return text;
}

bool Mounted()
{
    return ReadText("/proc/mounts").find(" /media/sda1 ") != std::string::npos;
}

int Ask(const char* action, const char* disk)
{
    uint32_t code = Session::RemovableMount;
    if (strcmp(action, "unmount") == 0)
    {
        code = Session::RemovableUnmount;
    }
    else if (strcmp(action, "eject") == 0)
    {
        code = Session::RemovableEject;
    }
    Session::Answer answer;
    const Session::AskError error = Session::AskRemovable(code, disk, &answer);
    if (error != Session::AskError::None)
    {
        return NoAnswer;
    }
    if (answer.status == Session::LaunchStatus::Failed)
    {
        printf("mounttest: %s %s failed: %s\n", action, disk,
               strerror(static_cast<int>(answer.process)));
        return Failed;
    }
    return answer.status == Session::LaunchStatus::Started ? Done : Refused;
}

int AskSetId()
{
    struct feather_credentials credentials;
    if (feather_credentials(&credentials) != 0 ||
        (credentials.flags & FEATHER_CREDENTIAL_SETID) == 0)
    {
        return NotSetId;
    }
    return Ask("mount", "sda1");
}

bool Opens(const char* path)
{
    const int descriptor = open(path, O_RDONLY);
    if (descriptor < 0)
    {
        return false;
    }
    close(descriptor);
    return true;
}

// As the person: every node is theirs, nothing set-id runs, the node is no device, no link leads
// out.
int CheckAsPerson()
{
    struct stat status;
    const std::string base = Point;
    for (const char* name : {"prog", "node", "secret"})
    {
        if (lstat((base + "/" + name).c_str(), &status) != 0 || status.st_uid != Person)
        {
            printf("mounttest: %s is not the person's\n", name);
            return Bad;
        }
        if ((status.st_mode & (S_ISUID | S_ISGID)) != 0 || S_ISCHR(status.st_mode) ||
            S_ISBLK(status.st_mode))
        {
            printf("mounttest: %s keeps a set-id bit or is a device\n", name);
            return Bad;
        }
    }
    if (!Opens((base + "/secret").c_str()))
    {
        printf("mounttest: the person cannot read their own file\n");
        return Bad;
    }
    const int node = open((base + "/node").c_str(), O_RDONLY);
    if (node >= 0)
    {
        const bool device = fstat(node, &status) == 0 && S_ISCHR(status.st_mode);
        close(node);
        if (device)
        {
            printf("mounttest: the node opened as a device\n");
            return Bad;
        }
    }
    pid_t child = 0;
    const std::string program = base + "/prog";
    char* const arguments[] = {const_cast<char*>(program.c_str()), nullptr};
    if (posix_spawn(&child, program.c_str(), nullptr, nullptr, arguments, nullptr) == 0)
    {
        int ended = 0;
        waitpid(child, &ended, 0);
        printf("mounttest: a program of the stick ran\n");
        return Bad;
    }
    for (const char* link : {"shadow", "up"})
    {
        if (Opens((base + "/" + link).c_str()))
        {
            printf("mounttest: the link %s was followed\n", link);
            return Bad;
        }
    }
    return Done;
}

uint64_t Start(const char* line, uint32_t user, uint64_t rights)
{
    User::SpawnRequest request = {};
    request.flags = User::SpawnSetIdentity | User::SpawnSetRights;
    request.user = user;
    request.group = user;
    request.rights = rights;
    return User::SpawnWith(line, &request);
}

int RunAs(const char* line, uint32_t user, uint64_t rights)
{
    const uint64_t child = Start(line, user, rights);
    if (User::IsSyscallError(child))
    {
        Fail("could not start a child");
    }
    uint64_t status = 0;
    if (User::IsSyscallError(User::Wait(child, &status)))
    {
        Fail("could not wait for a child");
    }
    return static_cast<int>(status);
}

void Expect(const char* line, uint32_t user, uint64_t rights, int wanted, const char* what)
{
    const int got = RunAs(line, user, rights);
    printf("mounttest: %s: %d\n", what, got);
    fflush(stdout);
    if (got != wanted)
    {
        Fail(what);
    }
}

bool CopySetId()
{
    const std::string program = ReadText("/system/mounttest");
    const int descriptor = open(SetIdCopy, O_WRONLY | O_CREAT | O_TRUNC, 0755);
    if (program.empty() || descriptor < 0)
    {
        return false;
    }
    const bool written =
        write(descriptor, program.data(), program.size()) == static_cast<ssize_t>(program.size());
    close(descriptor);
    return written && chown(SetIdCopy, 0, 0) == 0 && chmod(SetIdCopy, 04755) == 0;
}

void WaitForStick()
{
    for (int tries = 0; tries < 200; ++tries)
    {
        if (ReadText("/proc/partitions").find("sda1 ") != std::string::npos)
        {
            return;
        }
        const timespec pause = {0, 100'000'000};
        nanosleep(&pause, nullptr);
    }
    Fail("the stick was never listed");
}

int Main()
{
    WaitForStick();
    const std::string etc = ReadText("/etc/shadow");
    if (etc.empty())
    {
        Fail("/etc/shadow is empty before the test");
    }
    // T30: no Power, another uid, a set-id start.
    Expect("mounttest ask mount sda1", Person, User::RightSignal, Refused, "without Power");
    Expect("mounttest ask mount sda1", Other, User::RightPower, NoAnswer, "another uid");
    if (CopySetId())
    {
        const int got =
            RunAs("/mounttest-setid ask-setid", Person, User::RightPower | User::RightSignal);
        printf("mounttest: a set-id start: %d\n", got);
        if (got != NoAnswer && got != NotSetId)
        {
            Fail("a set-id start");
        }
        if (got == NotSetId)
        {
            printf("mounttest: the set-id case did not start set-id here\n");
        }
        unlink(SetIdCopy);
    }
    if (Mounted())
    {
        Fail("a refused caller mounted the stick");
    }
    // T26.
    Expect("mounttest ask mount sda1", Person, User::RightPower, Done, "mount");
    if (!Mounted() || ReadText("/proc/mounts").find("sda1 /etc") != std::string::npos)
    {
        Fail("the stick is not at /media/sda1");
    }
    Expect("mounttest check", Person, 0, Done, "the volume as the person");
    if (Opens("/media/sda1/shadow") || Opens("/media/sda1/up"))
    {
        Fail("uid 0 followed a link of the stick");
    }
    if (ReadText("/etc/shadow") != etc)
    {
        Fail("/etc/shadow changed");
    }
    Expect("mounttest ask mount sda1", Person, User::RightPower, Failed, "a second mount");
    Expect("mounttest ask unmount sda1", Person, User::RightPower, Done, "unmount");
    if (Mounted())
    {
        Fail("the stick is still mounted");
    }
    Expect("mounttest ask mount sda1", Person, User::RightPower, Done, "mount again");
    Expect("mounttest ask eject sda", Person, User::RightPower, Done, "eject");
    if (Mounted() || ReadText("/proc/partitions").find("ejected") == std::string::npos)
    {
        Fail("the stick was not ejected");
    }
    printf("mounttest: passed\n");
    fflush(stdout);
    return 0;
}

} // namespace

int main(int argc, char** argv)
{
    if (FeatherOS::User::HelpRequested(argc, argv))
    {
        puts("usage: mounttest\nAs uid 0 in SESSION_TEST=ON SESSION_PART=mount: security T26 and "
             "T30's\nremovable cases against desktop's mount request.");
        return 0;
    }
    if (argc == 4 && strcmp(argv[1], "ask") == 0)
    {
        return Ask(argv[2], argv[3]);
    }
    if (argc == 2 && strcmp(argv[1], "ask-setid") == 0)
    {
        return AskSetId();
    }
    if (argc == 2 && strcmp(argv[1], "check") == 0)
    {
        return CheckAsPerson();
    }
    if (argc == 1)
    {
        return Main();
    }
    fprintf(stderr, "usage: mounttest\n");
    return Bad;
}
