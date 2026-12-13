#include "user/account_names.h"
#include "user/apps/tasks/app.h"
#include "user/apps/tasks/feed.h"
#include "user/apps/tasks/system.h"
#include "user/command_line.h"
#include "user/desktop/client/connection.h"
#include "user/desktop/client/socket_peer.h"
#include "user/desktop/session/directory_source.h"
#include "user/desktop/session/registry.h"
#include "user/ui/application.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

#include <memory>
#include <string>

namespace
{

namespace D = FeatherOS::Desktop;
namespace UI = FeatherOS::UI;
namespace Tasks = FeatherOS::TasksApp;

constexpr char Usage[] = "usage: taskmanager\n";
constexpr char Help[] =
    "usage: taskmanager\n"
    "The Task Manager in a window of the compositor. Processes lists every process with its user,\n"
    "CPU share, memory and state, sorted by a click on a column title; End Task asks, then sends\n"
    "SIGTERM, and SIGKILL after 2 seconds, to one of your own programs. Performance draws the "
    "last\n"
    "40 seconds of each CPU, of memory, of disk and of network traffic. Services asks init for\n"
    "its list every 5 seconds; Start, Stop and Restart ask for the administrator's password and\n"
    "run service under sudo, and never change a service the system needs. The window reads /proc\n"
    "once a second while it is drawn, and asks init and reads nothing while it is hidden or\n"
    "covered.\n";

constexpr int ConnectTimeoutMs = 2000;
constexpr size_t NameCapacity = 64;

} // namespace

int main(int argc, char** argv)
{
    if (FeatherOS::User::HelpRequested(argc, argv))
    {
        fputs(Help, stdout);
        return 0;
    }
    if (argc > 1)
    {
        fputs(Usage, stderr);
        return 1;
    }
    D::SocketPeer peer;
    if (!peer.Connect(nullptr, ConnectTimeoutMs))
    {
        fprintf(stderr, "taskmanager: cannot connect to the compositor: %s\n", strerror(errno));
        return 1;
    }
    D::Connection connection(&peer);
    if (!connection.Open("tasks"))
    {
        fprintf(stderr, "taskmanager: the compositor did not answer\n");
        return 1;
    }
    UI::Application application(connection);
    const std::unique_ptr<Tasks::View> view = Tasks::Open(
        application, Tasks::SystemSource(),
        [](uint64_t user)
        {
            char name[NameCapacity];
            FeatherOS::User::UserLabel(static_cast<uid_t>(user), name, sizeof(name));
            return std::string(name);
        },
        &Tasks::SystemHost());
    if (view == nullptr)
    {
        fprintf(stderr, "taskmanager: cannot open a window\n");
        return 1;
    }
    D::Session::DirectorySource apps("/system/apps");
    D::Session::Registry registry;
    registry.Load(apps);
    Tasks::Feed feed(*view,
                     [&registry](const std::string& id)
                     {
                         const D::Session::AppEntry* entry = registry.Find(id);
                         return entry == nullptr ? id : entry->name;
                     });
    connection.SetTasksListener(&feed);
    if (!connection.TasksAttach())
    {
        fprintf(stderr, "taskmanager: cannot ask for the list of apps\n");
    }
    return application.Run();
}
