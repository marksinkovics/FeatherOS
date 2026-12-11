#ifndef FEATHEROS_USER_DESKTOP_COMPOSITOR_TASKS_LINK_H
#define FEATHEROS_USER_DESKTOP_COMPOSITOR_TASKS_LINK_H

#include "user/desktop/compositor/server.h"
#include "user/desktop/wire/messages.h"

#include <stddef.h>
#include <stdint.h>

#include <map>
#include <vector>

namespace FeatherOS::Desktop
{

// What the Tasks role is told (M44 1.7, D35): each app's name and whether it is unresponsive, as
// level with a dirty bit like the shell's lists (M42 D7). Nothing of windows: no title, no count
// (I24). While the desk is closed the list is empty, so a Task Manager left open across a lock
// is told every app is gone and learns nothing new until the desk opens again.
class TasksLink
{
public:
    static constexpr size_t MaxApps = 64;
    static constexpr size_t QueueLimit = 32 * 1024;

    explicit TasksLink(Server* server);
    TasksLink(const TasksLink&) = delete;
    TasksLink& operator=(const TasksLink&) = delete;

    void Flush();
    bool Waiting() const;

    // Test aids.
    size_t Known() const;
    size_t DirtyCount() const;

private:
    struct Record
    {
        Wire::TaskApp wanted = {};
        bool dirty = false;
        bool sent = false;
        bool present = false;
    };

    void Reset(ClientId tasks);
    void Collect();
    void Send();

    Server* m_server;
    ClientId m_tasks = 0;
    std::map<uint32_t, Record> m_apps;
    std::vector<Server::AppInfo> m_infos;
};

} // namespace FeatherOS::Desktop

#endif
