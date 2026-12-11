#ifndef FEATHEROS_USER_APPS_TASKS_SERVICES_H
#define FEATHEROS_USER_APPS_TASKS_SERVICES_H

#include <string>
#include <vector>

namespace FeatherOS::TasksApp
{

struct ServiceInfo
{
    // The program `init` runs, without its directory.
    std::string name;
    // "Once", "Respawn", "Console /dev/tty1" or "Login /dev/tty1".
    std::string kind;
    // "Running" when a process has the program's name, "Ran at start" for a Once service that
    // does not run now, else "Stopped".
    std::string state;
};

// What `init` reads (design M44 1.7: state only, until `init`'s control socket exists): the
// built-in /system/init.conf less the programs named in /etc/init.disabled, then each file of
// /etc/init.d in the order given. `running` is the names of the processes. A file that does not
// parse contributes nothing, as for `init`.
std::vector<ServiceInfo> ListServices(const std::string& built_in, const std::string& disabled,
                                      const std::vector<std::string>& files,
                                      const std::vector<std::string>& running);

} // namespace FeatherOS::TasksApp

#endif
