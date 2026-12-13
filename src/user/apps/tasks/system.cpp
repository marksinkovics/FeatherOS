#include "user/apps/tasks/system.h"

#include "user/process_table.h"

#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <unistd.h>

namespace FeatherOS::TasksApp
{

namespace
{

constexpr size_t FileBytes = 4096;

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

    User::Init::Lister* Services() override
    {
        return &m_lister;
    }

    UI::AdminRunner* Runner() override
    {
        return &m_runner;
    }

private:
    User::Init::SocketLister m_lister;
    UI::SystemAdminRunner m_runner;
};

} // namespace

System& SystemHost()
{
    static Host host;
    return host;
}

} // namespace FeatherOS::TasksApp
