#ifndef FEATHEROS_USER_DESKTOP_CLIENT_SHELL_H
#define FEATHEROS_USER_DESKTOP_CLIENT_SHELL_H

#include "user/desktop/wire/messages.h"

#include <stddef.h>
#include <stdint.h>

#include <map>
#include <vector>

namespace FeatherOS::Desktop
{

// What the compositor tells a process that holds the Tasks role and attached (M44 D35): the apps,
// by their connection's number.
class TasksListener
{
public:
    TasksListener() = default;
    TasksListener(const TasksListener&) = delete;
    TasksListener& operator=(const TasksListener&) = delete;
    virtual ~TasksListener() = default;

    virtual void OnTaskApp(uint32_t app, const Wire::TaskApp& body);
    virtual void OnTaskAppGone(uint32_t app);
};

// What the compositor tells a process that holds the Shell role and attached (M42 1.5). Called
// from Connection::Dispatch; every method has an empty default. The numbers are the compositor's:
// a window is its surface's id and an app its connection's, and neither comes back after it went.
class ShellListener
{
public:
    ShellListener() = default;
    ShellListener(const ShellListener&) = delete;
    ShellListener& operator=(const ShellListener&) = delete;
    virtual ~ShellListener() = default;

    virtual void OnShellState(const Wire::ShellState& state);
    virtual void OnShellWindow(uint32_t window, const Wire::ShellWindow& body);
    virtual void OnShellWindowGone(uint32_t window);
    virtual void OnShellApp(uint32_t app, const Wire::ShellApp& body);
    virtual void OnShellAppGone(uint32_t app);
    virtual void OnShellHint(uint32_t kind, uint32_t value);
    // The focused app's menu list (M42 1.6): a Begin, `count` items, an End; or one item's state.
    // The shell keeps the list it has until an End that completes the next.
    virtual void OnAppMenuBegin(uint32_t app, const Wire::MenuBegin& body);
    virtual void OnAppMenuItem(uint32_t app, const Wire::MenuItem& body);
    virtual void OnAppMenuEnd(uint32_t app, const Wire::MenuEnd& body);
    virtual void OnAppMenuState(uint32_t app, const Wire::MenuState& body);
    // An app's notification (M42 1.9): `app` is its connection's number, which the shell may not
    // have been told of when the app has no window. Its text is the app's: `Foreign`.
    virtual void OnNotification(uint32_t app, const Wire::Notify& body);
    // A Settings client's ask (M44 1.6, D23): `app` is its connection's number and body.serial the
    // compositor's number, which the answer (Connection::SettingValue) carries back. The text is a
    // client's: it has passed Wire::ValidSetting and nothing more.
    virtual void OnAppSetting(uint32_t app, const Wire::SettingSet& body);
    // A key the shell registered, once per press (M42 1.4).
    virtual void OnShortcut(uint32_t id, uint32_t time_ms);
    // A press that hit nothing (M42 1.13): the point in output pixels, the button as Linux numbers
    // it, and the modifiers held.
    virtual void OnBackgroundPress(const Wire::BackgroundPress& body);
};

// Hands one of the fourteen shell events to the listener. False when the message is none of them.
bool DeliverShellEvent(const Wire::Message& message, ShellListener* listener);

// A copy of the lists as the compositor last sent them: what a shell keeps, and what a test
// compares with the compositor's own.
class ShellMirror final : public ShellListener
{
public:
    bool has_state = false;
    Wire::ShellState state = {};
    std::map<uint32_t, Wire::ShellWindow> windows;
    std::map<uint32_t, Wire::ShellApp> apps;

    struct Hint
    {
        uint32_t kind;
        uint32_t value;
    };
    // In arrival order, with the app's entry as it was when the hint came: a hint 3 comes before
    // the app is gone, so a shell can name the app that ended badly.
    struct Heard
    {
        Hint hint;
        bool app_known;
        Wire::ShellApp app;
    };
    std::vector<Heard> hints;
    uint64_t messages = 0;

    // The complete list of each app, swapped in at the End that completes the next one; a message
    // that does not follow the one before it drops the list being received and is counted.
    struct Menu
    {
        uint32_t serial = 0;
        std::vector<Wire::MenuItem> items;
    };
    std::map<uint32_t, Menu> menus;
    uint64_t menu_errors = 0;
    uint64_t menu_swaps = 0;

    struct Notice
    {
        uint32_t app;
        Wire::Notify body;
    };
    struct Press
    {
        uint32_t id;
        uint32_t time;
    };
    std::vector<Notice> notices;
    struct Setting
    {
        uint32_t app;
        Wire::SettingSet body;
    };
    std::vector<Setting> settings;
    std::vector<Press> presses;

    void OnShellState(const Wire::ShellState& body) override;
    void OnShellWindow(uint32_t window, const Wire::ShellWindow& body) override;
    void OnShellWindowGone(uint32_t window) override;
    void OnShellApp(uint32_t app, const Wire::ShellApp& body) override;
    void OnShellAppGone(uint32_t app) override;
    void OnShellHint(uint32_t kind, uint32_t value) override;
    void OnAppMenuBegin(uint32_t app, const Wire::MenuBegin& body) override;
    void OnAppMenuItem(uint32_t app, const Wire::MenuItem& body) override;
    void OnAppMenuEnd(uint32_t app, const Wire::MenuEnd& body) override;
    void OnAppMenuState(uint32_t app, const Wire::MenuState& body) override;
    void OnNotification(uint32_t app, const Wire::Notify& body) override;
    void OnAppSetting(uint32_t app, const Wire::SettingSet& body) override;
    void OnShortcut(uint32_t id, uint32_t time_ms) override;

    // A message of the shell events applied to the copy; false for any other.
    bool Apply(const Wire::Message& message);

private:
    struct Receiving
    {
        uint32_t serial = 0;
        uint32_t count = 0;
        std::vector<Wire::MenuItem> items;
    };
    std::map<uint32_t, Receiving> m_receiving;
};

} // namespace FeatherOS::Desktop

#endif
