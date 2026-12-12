#include "command_line.h"
#include "libc/tz.h"

#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <string>
#include <vector>

namespace
{

constexpr char Help[] = "usage: timezone [list | NAME]\n"
                        "Prints the system's time zone, lists the names, or sets the zone\n"
                        "(written to /etc/timezone; the owner of /etc may do it, so use sudo).";
constexpr char ZoneDirectory[] = "/system/zoneinfo";
constexpr char ZoneFile[] = "/etc/timezone";
constexpr char ZoneTemporary[] = "/etc/timezone.new";

void Collect(const std::string& directory, const std::string& prefix,
             std::vector<std::string>* names)
{
    DIR* stream = opendir(directory.c_str());
    if (stream == nullptr)
    {
        return;
    }
    while (const dirent* entry = readdir(stream))
    {
        const std::string name = entry->d_name;
        if (name == "." || name == ".." || name == "VERSION" || name == "SHA256SUMS")
        {
            continue;
        }
        std::string path = directory;
        path += '/';
        path += name;
        struct stat status;
        if (stat(path.c_str(), &status) != 0)
        {
            continue;
        }
        if (S_ISDIR(status.st_mode))
        {
            Collect(path, prefix + name + '/', names);
        }
        else
        {
            names->push_back(prefix + name);
        }
    }
    closedir(stream);
}

int Show()
{
    tzset();
    time_t now = time(nullptr);
    struct tm local;
    char text[64] = "";
    if (localtime_r(&now, &local) != nullptr)
    {
        strftime(text, sizeof(text), "%Z %z", &local);
    }
    char name[128] = "UTC";
    const char* environment = getenv("TZ");
    if (environment != nullptr)
    {
        snprintf(name, sizeof(name), "%s", environment);
    }
    else if (FILE* file = fopen(ZoneFile, "r"))
    {
        if (fgets(name, sizeof(name), file) != nullptr)
        {
            const size_t length = strcspn(name, "\r\n");
            if (length < sizeof(name))
            {
                name[length] = '\0';
            }
        }
        fclose(file);
    }
    printf("%s (%s)\n", name, text);
    return 0;
}

int List()
{
    std::vector<std::string> names;
    Collect(ZoneDirectory, "", &names);
    std::sort(names.begin(), names.end());
    for (const std::string& name : names)
    {
        puts(name.c_str());
    }
    return 0;
}

int Set(const char* name)
{
    char path[160];
    snprintf(path, sizeof(path), "%s/%s", ZoneDirectory, name);
    struct stat status;
    if (!FeatherOS::LibC::Tz::ValidZoneName(name) || stat(path, &status) != 0 ||
        !S_ISREG(status.st_mode))
    {
        fprintf(stderr, "timezone: unknown zone %s (timezone list shows the names)\n", name);
        return 1;
    }
    const int descriptor = open(ZoneTemporary, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (descriptor < 0)
    {
        perror("timezone: /etc/timezone");
        return 1;
    }
    char line[96];
    const int length = snprintf(line, sizeof(line), "%s\n", name);
    const bool written = write(descriptor, line, static_cast<size_t>(length)) == length;
    close(descriptor);
    if (!written || rename(ZoneTemporary, ZoneFile) != 0)
    {
        perror("timezone: /etc/timezone");
        unlink(ZoneTemporary);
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
    if (argc == 1)
    {
        return Show();
    }
    if (argc == 2 && strcmp(argv[1], "list") == 0)
    {
        return List();
    }
    if (argc == 2)
    {
        return Set(argv[1]);
    }
    puts(Help);
    return 1;
}
