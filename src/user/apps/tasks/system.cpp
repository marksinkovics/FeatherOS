#include "user/apps/tasks/system.h"

#include "user/process_table.h"

#include <dirent.h>
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <algorithm>
#include <string>

namespace FeatherOS::TasksApp
{

namespace
{

constexpr size_t FileBytes = 4096;
constexpr size_t MaximumFiles = 16;

std::string ReadText(const std::string& path)
{
    char text[FileBytes];
    return User::ReadSmallFile(path.c_str(), text, sizeof(text)) ? std::string(text)
                                                                 : std::string();
}

class Host final : public System
{
public:
    uint64_t UserId() override
    {
        return geteuid();
    }

    int Signal(uint64_t pid, int signal) override
    {
        return kill(static_cast<pid_t>(pid), signal) == 0 ? 0 : errno;
    }

    bool Running(uint64_t pid, uint64_t start_ms) override
    {
        char path[48];
        snprintf(path, sizeof(path), "/proc/%llu/status", static_cast<unsigned long long>(pid));
        char text[FileBytes];
        User::ProcessInfo info = {};
        return User::ReadSmallFile(path, text, sizeof(text)) &&
               User::ParseProcessStatus(text, &info) && info.start_milliseconds == start_ms;
    }

    bool ReadServices(std::vector<ServiceInfo>* services) override
    {
        const std::string built_in = ReadText("/system/init.conf");
        if (built_in.empty())
        {
            return false;
        }
        std::vector<std::string> files;
        if (DIR* directory = opendir("/etc/init.d"))
        {
            std::vector<std::string> names;
            while (const dirent* entry = readdir(directory))
            {
                if (entry->d_name[0] != '.')
                {
                    names.emplace_back(entry->d_name);
                }
            }
            closedir(directory);
            std::sort(names.begin(), names.end());
            for (size_t index = 0; index < names.size() && index < MaximumFiles; ++index)
            {
                files.push_back(ReadText("/etc/init.d/" + names[index]));
            }
        }
        std::vector<User::ProcessInfo> processes;
        User::ReadProcessTable(&processes);
        std::vector<std::string> running;
        running.reserve(processes.size());
        for (const User::ProcessInfo& process : processes)
        {
            running.emplace_back(process.name);
        }
        *services = ListServices(built_in, ReadText("/etc/init.disabled"), files, running);
        return true;
    }
};

} // namespace

System& SystemHost()
{
    static Host host;
    return host;
}

} // namespace FeatherOS::TasksApp
