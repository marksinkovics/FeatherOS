#ifndef FEATHEROS_USER_UI_CLIPBOARD_H
#define FEATHEROS_USER_UI_CLIPBOARD_H

#include <stddef.h>

#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace FeatherOS::UI
{

// The program's end of the session's clipboard (M44 design D4). It sends what is set and asks for
// what is pasted; the compositor sends it nowhere else.
class ClipboardRemote
{
public:
    ClipboardRemote() = default;
    ClipboardRemote(const ClipboardRemote&) = delete;
    ClipboardRemote& operator=(const ClipboardRemote&) = delete;
    virtual ~ClipboardRemote() = default;

    // False when the text did not all go out.
    virtual bool Send(std::string_view text) = 0;
    virtual void Ask() = 0;
    // The last Set stayed in this process.
    virtual void NotShared() {}
};

// The text Ctrl+X and Ctrl+C leave and Ctrl+V takes. Without a remote (a program that is not an
// application of the desktop, a test) it is one per process, shared by every window and field in
// it, and gone with it. With one, Set also sends the text to the compositor, and Ask fetches the
// session's. Callable from the thread that runs the application; with no remote, from any.
class Clipboard
{
public:
    // Past this a text stays in the process.
    static constexpr size_t RemoteLimit = size_t{64} * 1024;

    static void Set(std::string_view text);
    // This process's text: what it set last or what a paste fetched last.
    static std::string Get();
    static bool Empty();
    static void Clear();

    // The text at once without a remote, or when this process's last Set did not reach it (too
    // large, or sending gave up: what the user copied last is here) and the keyboard has not left
    // since; else asks it, and `done` gets
    // the answer later, unless Cancel(owner) or another Ask comes first. One ask is open at a time.
    static std::optional<std::string> Ask(const void* owner,
                                          std::function<void(const std::string&)> done);
    static void Cancel(const void* owner);
    // Another program may copy from now on, so an unsent text no longer shadows the session's.
    static void FocusLost();

    // The remote's answer, for Ask. Nothing happens when none is open.
    static void Deliver(const std::string& text);
    static void SetRemote(ClipboardRemote* remote);
};

} // namespace FeatherOS::UI

#endif
