#include "command_line.h"
#include "sysconf_files.h"
#include "user/auth/account_files.h"
#include "user/auth/accounts.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

using namespace FeatherOS::User;
using namespace FeatherOS::User::Sysconf;

namespace
{

constexpr char Usage[] = "usage: sysconf autologin NAME|off | dns ADDRESS|auto | dhcp on|off | "
                         "scale 100|125|150|200";
constexpr char Help[] =
    "usage: sysconf autologin NAME|off | dns ADDRESS|auto | dhcp on|off | scale 100|125|150|200\n"
    "Changes one system file, for Settings and for the administrator: autologin sets\n"
    "autologin= in /etc/session (NAME is a person of /etc/passwd), dns makes ADDRESS the\n"
    "only nameserver of /etc/resolv.conf (auto removes every nameserver line, so DHCP's\n"
    "answer is used), dhcp off names dhcp in /etc/init.disabled and\n"
    "dhcp on takes it out, scale sets scale= in /etc/session (read when the desktop starts).\n"
    "Needs uid 0 (sudo sysconf ...). Each file is replaced whole,\n"
    "keeping the lines the command does not own.";

char passwd_text[Auth::AccountFileCapacity];

class RealFiles final : public Files
{
public:
    ReadResult Read(const char* path, size_t limit, std::string* text) override
    {
        const int file = open(path, O_RDONLY);
        if (file < 0)
        {
            return errno == ENOENT ? ReadResult::Missing : ReadResult::Failed;
        }
        text->clear();
        char chunk[512];
        for (;;)
        {
            const ssize_t count = read(file, chunk, sizeof(chunk));
            if (count < 0)
            {
                close(file);
                return ReadResult::Failed;
            }
            if (count == 0)
            {
                break;
            }
            text->append(chunk, static_cast<size_t>(count));
            if (text->size() > limit)
            {
                close(file);
                return ReadResult::TooLarge;
            }
        }
        close(file);
        return ReadResult::Done;
    }

    bool WriteNew(const char* path, std::string_view text) override
    {
        const int file = open(path, O_WRONLY | O_CREAT | O_EXCL, 0644);
        if (file < 0)
        {
            return false;
        }
        size_t written = 0;
        while (written < text.size())
        {
            const ssize_t count = write(file, text.data() + written, text.size() - written);
            if (count <= 0)
            {
                close(file);
                return false;
            }
            written += static_cast<size_t>(count);
        }
        return close(file) == 0;
    }

    bool Rename(const char* from, const char* to) override
    {
        return rename(from, to) == 0;
    }

    void Remove(const char* path) override
    {
        unlink(path);
    }
};

bool IsPerson(const char* name)
{
    const Auth::AccountFile passwd = Auth::ReadAccountFile("/etc/passwd", passwd_text, 2000);
    Auth::PasswdEntry entry;
    return passwd.whole && Auth::FindPasswdByName(passwd.text, passwd.length, name, &entry) &&
           entry.uid >= Auth::FirstPersonId;
}

const char* Describe(Outcome outcome)
{
    switch (outcome)
    {
    case Outcome::Done:
        return "done";
    case Outcome::BadValue:
        return "the value is not accepted";
    case Outcome::TooLarge:
        return "the file would be too large";
    case Outcome::Unreadable:
        return "the file could not be read";
    case Outcome::NotWritten:
        return "the file could not be replaced";
    }
    return "failed";
}

} // namespace

int main(int argc, char** argv)
{
    if (HelpRequested(argc, argv))
    {
        puts(Help);
        return 0;
    }
    struct Word
    {
        const char* word;
        Command command;
    };
    const Word words[] = {{"autologin", Command::Autologin},
                          {"dns", Command::Dns},
                          {"dhcp", Command::Dhcp},
                          {"scale", Command::Scale}};
    const Word* chosen = nullptr;
    for (const Word& candidate : words)
    {
        if (argc == 3 && strcmp(argv[1], candidate.word) == 0)
        {
            chosen = &candidate;
        }
    }
    if (chosen == nullptr)
    {
        fprintf(stderr, "%s\n", Usage);
        return 1;
    }
    if (getuid() != 0 || geteuid() != 0)
    {
        fputs("sysconf: needs uid 0 (use sudo)\n", stderr);
        return 1;
    }
    if (chosen->command == Command::Autologin && strcmp(argv[2], "off") != 0 && !IsPerson(argv[2]))
    {
        fprintf(stderr, "sysconf: %s: not a person of /etc/passwd\n", argv[2]);
        return 1;
    }
    RealFiles files;
    const Outcome outcome = Apply(files, chosen->command, argv[2]);
    if (outcome != Outcome::Done)
    {
        fprintf(stderr, "sysconf: %s\n", Describe(outcome));
        return 1;
    }
    return 0;
}
