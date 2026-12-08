#include "user/auth/migration_files.h"

#include "user/auth/shadow_file.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <termios.h>
#include <unistd.h>

namespace FeatherOS::User::Auth
{
namespace
{

constexpr char VersionPath[] = "/etc/security-version";
constexpr char VersionTemporary[] = "/etc/security-version.new";
constexpr unsigned BusyMilliseconds = 1000;
constexpr int KeyMilliseconds = 30000;
// Makes the boot splash give way to the console, as a shell waiting for input does.
constexpr char ShowCursor[] = "\033[?25h";

int Result(int status)
{
    return status == 0 ? 0 : errno;
}

class Files final : public MigrationSystem
{
public:
    int Look(const char* path, NodeInfo* info) override
    {
        struct stat status{};
        if (lstat(path, &status) != 0)
        {
            return errno;
        }
        *info = {.mode = static_cast<uint32_t>(status.st_mode),
                 .user = static_cast<uint32_t>(status.st_uid),
                 .group = static_cast<uint32_t>(status.st_gid),
                 .links = static_cast<uint64_t>(status.st_nlink),
                 .device = static_cast<uint64_t>(status.st_dev)};
        return 0;
    }

    int OpenDirectory(const char* path, void** directory) override
    {
        *directory = opendir(path);
        return *directory != nullptr ? 0 : errno;
    }

    int NextName(void* directory, const char** name) override
    {
        errno = 0;
        const struct dirent* entry = readdir(static_cast<DIR*>(directory));
        *name = entry != nullptr ? entry->d_name : nullptr;
        return entry != nullptr ? 0 : errno;
    }

    void CloseDirectory(void* directory) override
    {
        closedir(static_cast<DIR*>(directory));
    }

    int SetOwner(const char* path, uint32_t user, uint32_t group) override
    {
        return Result(lchown(path, user, group));
    }

    int SetMode(const char* path, uint32_t mode) override
    {
        return Result(chmod(path, static_cast<mode_t>(mode)));
    }

    int Remove(const char* path) override
    {
        return Result(unlink(path));
    }

    int MakeDirectory(const char* path, uint32_t mode) override
    {
        if (mkdir(path, static_cast<mode_t>(mode)) != 0)
        {
            return errno;
        }
        // Past the file mask; a volume that stores no modes refuses.
        return chmod(path, static_cast<mode_t>(mode)) == 0 || errno == EPERM ? 0 : errno;
    }

    int ReadVersion(char* text, size_t capacity, size_t* length) override
    {
        struct stat status{};
        if (lstat(VersionPath, &status) != 0)
        {
            return errno;
        }
        if (!S_ISREG(status.st_mode))
        {
            return EINVAL;
        }
        const int descriptor = open(VersionPath, O_RDONLY | O_CLOEXEC);
        if (descriptor < 0)
        {
            return errno;
        }
        const ssize_t count = read(descriptor, text, capacity);
        const int error = count < 0 ? errno : 0;
        close(descriptor);
        *length = count < 0 ? 0 : static_cast<size_t>(count);
        return error;
    }

    int WriteVersion(const char* text) override
    {
        // The name may have been planted as a link, which opening it would follow.
        if (unlink(VersionTemporary) != 0 && errno != ENOENT)
        {
            return errno;
        }
        return CommitFile(VersionPath, VersionTemporary, text, strlen(text), BusyMilliseconds,
                          0644) == Commit::Done
                   ? 0
                   : EIO;
    }

    void Print(const char* line) override
    {
        puts(line);
        fflush(stdout);
    }

    bool WaitForKey(const char* prompt) override
    {
        struct termios found{};
        if (tcgetattr(STDIN_FILENO, &found) != 0)
        {
            return false;
        }
        struct termios raw = found;
        raw.c_lflag &= ~static_cast<tcflag_t>(ICANON | ECHO | ISIG);
        raw.c_cc[VMIN] = 1;
        raw.c_cc[VTIME] = 0;
        if (tcsetattr(STDIN_FILENO, TCSANOW, &raw) != 0)
        {
            return false;
        }
        // A key typed before the list was shown is no answer to it.
        tcflush(STDIN_FILENO, TCIFLUSH);
        fputs(ShowCursor, stdout);
        Print(prompt);
        struct pollfd input = {.fd = STDIN_FILENO, .events = POLLIN, .revents = 0};
        char key = 0;
        const bool pressed =
            poll(&input, 1, KeyMilliseconds) == 1 && read(STDIN_FILENO, &key, 1) == 1;
        tcflush(STDIN_FILENO, TCIFLUSH);
        tcsetattr(STDIN_FILENO, TCSANOW, &found);
        return pressed;
    }
};

} // namespace

Migration MigrateDisk()
{
    Files files;
    return RunMigration(files);
}

} // namespace FeatherOS::User::Auth
