#ifndef FEATHEROS_USER_UI_CONNECTION_HUB_H
#define FEATHEROS_USER_UI_CONNECTION_HUB_H

#include "event.h"

#include "user/desktop/client/connection.h"
#include "user/desktop/client/shell.h"

#include <stdint.h>

#include <vector>

namespace FeatherOS::UI
{

class WindowHost;

// What a program hears of the desktop outside its windows (M42 1.5, 1.6, 1.9): the shell's
// events too, which only a process that attached is sent. Every method has an empty default and
// is called from inside Dispatch: a handler that opens a window must defer it.
class AppHandler : public Desktop::ShellListener
{
public:
    virtual void OnQuitRequested();
    virtual void OnOpenWindow();
    virtual void OnMenuChosen(uint32_t serial, uint32_t id);
    virtual void OnNotifyActivated(uint32_t id);
    virtual void OnClipboardData(const Desktop::Wire::ClipboardSet& chunk);
    virtual void OnSettingChanged(const Desktop::Wire::SettingValue& value);
};

// The listener of one Connection, shared by the WindowHosts on it (M42 1.10). Each surface's events
// are queued by the host that owns the surface; Wait hands them out one at a time, in the order
// they were read, whichever host they are for. A Configure of a surface is still the first of its
// events, as WindowHost documents. A theme change and the end of the connection are queued for
// every host.
//
// A host registers itself on creation and leaves on destruction; the hub must outlive them.
class ConnectionHub final : private Desktop::Listener
{
public:
    explicit ConnectionHub(Desktop::Connection& connection);
    ~ConnectionHub() override;
    ConnectionHub(const ConnectionHub&) = delete;
    ConnectionHub& operator=(const ConnectionHub&) = delete;

    // The next event of any host, or false once `deadline_ms` has passed without one, after
    // Wake, and once the connection has ended and every host has been told. `host` is the one
    // the event is for.
    bool Wait(uint64_t deadline_ms, WindowHost** host, HostEvent* event);
    // The handler stays registered with the connection until another is set; null clears it.
    void SetAppHandler(AppHandler* handler);
    // Makes the Wait in progress, or the next one, return false at once: for a handler that has
    // something to do outside Dispatch.
    void Wake();

    bool Ended() const;
    Desktop::Connection& GetConnection();
    uint64_t NowMs();

private:
    friend class WindowHost;

    void Register(WindowHost* host);
    void Unregister(WindowHost* host);
    // Wait for one host (`only`) or for any.
    bool WaitFor(uint64_t deadline_ms, WindowHost* only, WindowHost** host, HostEvent* event);
    bool TakeNext(WindowHost* only, WindowHost** host, HostEvent* event);
    uint64_t NextOrder();
    WindowHost* OwnerOf(const Desktop::Window* window) const;

    void OnTheme(uint32_t theme, uint32_t accent, uint32_t flags) override;
    void OnConfigure(Desktop::Window* window, uint32_t serial, uint32_t width, uint32_t height,
                     uint32_t state) override;
    void OnCloseRequest(Desktop::Window* window) override;
    void OnPopupDone(Desktop::Window* popup) override;
    void OnFrame(Desktop::Window* window, uint32_t time_ms) override;
    void OnRelease(Desktop::Window* window) override;
    void OnPointerEnter(Desktop::Window* window, int32_t x, int32_t y) override;
    void OnPointerLeave(Desktop::Window* window) override;
    void OnPointerMotion(Desktop::Window* window, int32_t x, int32_t y, uint32_t time_ms) override;
    void OnPointerButton(Desktop::Window* window, uint32_t button, bool pressed, uint32_t time_ms,
                         uint32_t modifiers) override;
    void OnPointerScroll(Desktop::Window* window, int32_t horizontal, int32_t vertical,
                         uint32_t time_ms) override;
    void OnKeyEnter(Desktop::Window* window, uint32_t modifiers) override;
    void OnKeyLeave(Desktop::Window* window) override;
    void OnKey(Desktop::Window* window, uint32_t code, uint32_t kind, uint32_t modifiers,
               uint32_t time_ms) override;
    void OnQuitRequested() override;
    void OnOpenWindow() override;
    void OnMenuChosen(uint32_t serial, uint32_t id) override;
    void OnNotifyActivated(uint32_t id) override;
    void OnClipboardData(const Desktop::Wire::ClipboardSet& chunk) override;
    void OnSettingChanged(const Desktop::Wire::SettingValue& value) override;
    void OnDisconnected(Desktop::DisconnectReason reason, uint32_t code, const char* text) override;

    Desktop::Connection& m_connection;
    std::vector<WindowHost*> m_hosts;
    AppHandler* m_handler = nullptr;
    uint64_t m_order = 0;
    bool m_ended = false;
    bool m_wake = false;
};

} // namespace FeatherOS::UI

#endif
