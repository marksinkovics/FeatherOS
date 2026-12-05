#include "command_line.h"
#include "user/desktop/trash/system_files.h"
#include "user/desktop/trash/trash.h"

#include <errno.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <string>

using namespace FeatherOS::Desktop::Trash;

namespace
{

constexpr char Help[] =
    "usage: trash put <path>...\n"
    "       trash list [count]\n"
    "       trash restore <name>\n"
    "       trash empty\n"
    "Moves files and folders to $HOME/.trash and back. list prints name, date\n"
    "and old place, tab separated, at most 512 entries (the first count). put\n"
    "refuses another file system, mount points, the trash itself and /system,\n"
    "/proc and /dev; restore never replaces a file and adds \" (restored)\" to\n"
    "a name that is taken. empty removes everything for good and stops after\n"
    "the current entry on Ctrl+C.";

volatile sig_atomic_t g_cancelled = 0;

void Cancel(int)
{
    g_cancelled = 1;
}

std::string Date()
{
    const time_t now = time(nullptr);
    struct tm parts;
    gmtime_r(&now, &parts);
    char text[32];
    snprintf(text, sizeof(text), "%04d-%02d-%02dT%02d:%02d:%02d", parts.tm_year + 1900,
             parts.tm_mon + 1, parts.tm_mday, parts.tm_hour, parts.tm_min, parts.tm_sec);
    return text;
}

// The folder of the path resolved through links, so that a link into /system or into the trash
// cannot hide where an item is; the last name is kept as it is, since a link is trashed itself.
bool Absolute(const char* argument, std::string* path)
{
    std::string text = argument;
    while (text.size() > 1 && text.back() == '/')
    {
        text.pop_back();
    }
    const size_t slash = text.rfind('/');
    std::string folder =
        slash == std::string::npos ? "." : (slash == 0 ? "/" : text.substr(0, slash));
    const std::string base = slash == std::string::npos ? text : text.substr(slash + 1);
    if (text == "/")
    {
        *path = "/";
        return true;
    }
    if (base.empty() || base == "." || base == "..")
    {
        errno = EINVAL;
        return false;
    }
    char resolved[PATH_MAX];
    if (realpath(folder.c_str(), resolved) == nullptr)
    {
        return false;
    }
    *path = std::string(resolved);
    if (path->back() != '/')
    {
        *path += '/';
    }
    *path += base;
    return true;
}

void PrintFailure(const char* subject, Result result)
{
    printf("trash: %s: %s\n", subject, Describe(result.status));
}

std::string Printable(const std::string& text)
{
    std::string shown = text;
    for (char& c : shown)
    {
        if (static_cast<unsigned char>(c) < 0x20 || c == 0x7F)
        {
            c = '?';
        }
    }
    return shown;
}

int List(Trash& trash, const char* count_argument)
{
    unsigned long long count = MaxListEntries;
    if (count_argument != nullptr &&
        (!FeatherOS::User::ParseUnsigned(count_argument, &count) || count == 0))
    {
        puts("usage: trash list [count]");
        return 1;
    }
    std::vector<Entry> entries;
    const Result result = trash.List(static_cast<size_t>(count), &entries);
    for (const Entry& entry : entries)
    {
        printf("%s\t%s\t%s%s\n", Printable(entry.name).c_str(), entry.date.c_str(),
               Printable(entry.origin).c_str(), entry.has_item ? "" : "\t(item missing)");
    }
    if (!result.Ok())
    {
        PrintFailure("list", result);
        return 1;
    }
    return 0;
}

} // namespace

int main(int argc, char** argv)
{
    if (FeatherOS::User::HelpRequested(argc, argv))
    {
        puts(Help);
        return 0;
    }
    if (argc < 2)
    {
        puts("usage: trash put <path>... | list [count] | restore <name> | empty");
        return 1;
    }
    const char* home_argument = getenv("HOME");
    char home[PATH_MAX];
    if (home_argument == nullptr || realpath(home_argument, home) == nullptr)
    {
        puts("trash: HOME is not set to a folder");
        return 1;
    }
    SystemFiles files;
    Trash trash(files, home);
    const std::string command = argv[1];
    if (command == "put" && argc >= 3)
    {
        int status = 0;
        const std::string date = Date();
        for (int i = 2; i < argc; ++i)
        {
            std::string path;
            if (!Absolute(argv[i], &path))
            {
                printf("trash: %s: %s\n", argv[i], strerror(errno));
                status = 1;
                continue;
            }
            std::string name;
            const Result result = trash.Put(path, date, &name);
            if (result.Ok())
            {
                printf("trashed %s\n", Printable(name).c_str());
            }
            else
            {
                PrintFailure(argv[i], result);
                status = 1;
            }
        }
        return status;
    }
    if (command == "list" && argc <= 3)
    {
        return List(trash, argc == 3 ? argv[2] : nullptr);
    }
    if (command == "restore" && argc == 3)
    {
        std::string restored;
        const Result result = trash.Restore(argv[2], &restored);
        if (!result.Ok())
        {
            PrintFailure(argv[2], result);
            return 1;
        }
        printf("restored %s\n", Printable(restored).c_str());
        return 0;
    }
    if (command == "empty" && argc == 2)
    {
        signal(SIGINT, Cancel);
        signal(SIGTERM, Cancel);
        EmptyReport report;
        const Result result = trash.Empty([] { return g_cancelled != 0; }, &report);
        printf("emptied %zu\n", report.removed);
        if (!result.Ok())
        {
            PrintFailure("empty", result);
            return 1;
        }
        return 0;
    }
    puts("usage: trash put <path>... | list [count] | restore <name> | empty");
    return 1;
}
