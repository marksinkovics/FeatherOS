#ifndef FEATHEROS_USER_DESKTOP_COMPOSITOR_SHELL_LINK_H
#define FEATHEROS_USER_DESKTOP_COMPOSITOR_SHELL_LINK_H

#include "user/desktop/compositor/desk.h"
#include "user/desktop/compositor/server.h"
#include "user/desktop/compositor/tasks_link.h"
#include "user/desktop/wire/messages.h"

#include <stddef.h>
#include <stdint.h>

#include <deque>
#include <map>
#include <vector>

namespace FeatherOS::Desktop
{

// What the compositor tells the attached shell of its windows and apps (M42 1.5, D7): the newest
// state, as level and never as a list of edges. Each window, each app and the output's state has
// a copy of what it should be and a dirty bit; the bit is cleared when the message goes into the
// shell's queue and by nothing else, so a shell that reads slowly sees fewer steps and is never
// disconnected for volume (I10, I11).
//
// The focused app's menu list goes the same way but item by item (1.6): AppMenuBegin, each item
// while the queue has room, AppMenuEnd, so that one list of 33 KiB never meets a full queue. A
// list that was replaced meanwhile is begun again, at most every MenuIntervalMs. State changes of
// an item that went out are sent as AppMenuState.
//
// Notifications (1.9) wait in the server's ring and go to the shell after the lists, one message
// at a time while the queue has room.
//
// It reads the server and the desk and writes only the shell's queue, through the server.
// Flush is called once per loop round. A new shell connection gets everything again.
class ShellLink
{
public:
    // Below this much queued output state is sent; a message is at most 404 bytes (a
    // notification), so the connection's 64 KiB (Wire::MaxQueuedOutput) is not reached by the link.
    static constexpr size_t QueueLimit = 32 * 1024;
    // An app that left while `desktop` still holds its grant keeps its entry this long, so that an
    // AppEnded that follows its socket's end finds it and ShellHint 3 comes before ShellAppGone.
    static constexpr int64_t DepartedHoldMs = 2000;
    static constexpr size_t MaxHints = 16;
    // The focused app's menus go to the shell this often at most, the newest list then (1.6).
    static constexpr int64_t MenuIntervalMs = 100;

    ShellLink(Server* server, Desk* desk);
    ShellLink(const ShellLink&) = delete;
    ShellLink& operator=(const ShellLink&) = delete;

    // Collects the state and sends what is dirty while the shell's queue has room.
    void Flush(int64_t now);
    // `desktop` says the app's process ended with a status that is not 0: ShellHint 3 for each of
    // its connections that the shell knows, before their ShellAppGone.
    void AppEnded(uint64_t process, uint32_t status = 0);
    // ShellHint 4: the app of `process` cancelled the end of the session.
    void QuitRefused(uint64_t process);
    // Dirty state waits and the queue has room again: the loop must not sleep.
    bool Waiting() const;
    // The end of the nearest hold of a departed app, -1 for none.
    int64_t NextDeadline() const;

    // The Tasks role's list (M44 D35), flushed with the shell's.
    const TasksLink& Tasks() const;

    // Test aids: what the shell has been sent and what is still to go.
    size_t DirtyCount() const;
    size_t KnownWindows() const;
    size_t KnownApps() const;
    size_t Records() const;
    // AppMenuBegin messages sent since the shell attached.
    uint64_t MenuBegins() const;

private:
    struct WindowRecord
    {
        Wire::ShellWindow wanted = {};
        bool dirty = false;
        bool sent = false;
        bool present = false;
    };
    struct AppRecord
    {
        Wire::ShellApp wanted = {};
        uint64_t process = 0;
        bool dirty = false;
        bool sent = false;
        bool present = false;
        bool departed = false;
        int64_t departed_at = 0;
    };
    struct Hint
    {
        uint32_t kind;
        uint32_t value;
    };
    // The order work is looked at in: the output's state, apps, then windows, each by number.
    struct Key
    {
        uint8_t kind;
        uint32_t id;
    };
    static constexpr uint8_t KindState = 0;
    static constexpr uint8_t KindApp = 1;
    static constexpr uint8_t KindWindow = 2;

    void Reset(ClientId shell);
    void Collect(int64_t now);
    void CollectApps(int64_t now);
    void CollectWindows();
    void CollectState();
    void Send();
    bool Room() const;
    bool SendState();
    bool SendApp(uint32_t id, AppRecord* record);
    bool SendWindow(uint32_t id, WindowRecord* record);
    bool SendHint(const Hint& hint);
    bool Put(Wire::Opcode opcode, uint32_t object, const uint8_t* message, size_t size);
    void WorkOf(std::vector<Key>* work) const;
    void SendNotices();
    void SendSettings();
    void SendMenus();
    bool SendMenuItems();
    bool SendMenuStates(const Server::MenuInfo& info);

    // What of the focused app's list the shell has: the list's generation and how far it went.
    struct MenuSend
    {
        enum class Phase : uint8_t
        {
            None,
            Items,
            Done,
        };
        Phase phase = Phase::None;
        ClientId app = 0;
        uint64_t generation = 0;
        uint32_t serial = 0;
        uint32_t count = 0;
        uint32_t next = 0;
        // The server's state count when the list was begun, and the flags as sent per item.
        uint64_t states_seen = 0;
        std::vector<uint32_t> flags;
    };

    Server* m_server;
    Desk* m_desk;
    TasksLink m_tasks;
    ClientId m_shell = 0;
    Wire::ShellState m_state = {};
    bool m_state_dirty = false;
    std::map<uint32_t, WindowRecord> m_windows;
    std::map<uint32_t, AppRecord> m_apps;
    std::deque<Hint> m_hints;
    Key m_cursor = {0, 0};
    bool m_pending = false;
    int64_t m_now = 0;
    MenuSend m_menu;
    int64_t m_menu_begun = INT64_MIN / 4;
    int64_t m_menu_due = -1;
    bool m_menu_busy = false;
    uint64_t m_menu_begins = 0;
    std::vector<Server::AppInfo> m_infos;
    std::vector<Wm::WindowInfo> m_window_infos;
};

} // namespace FeatherOS::Desktop

#endif
