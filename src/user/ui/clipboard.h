#ifndef FEATHEROS_USER_UI_CLIPBOARD_H
#define FEATHEROS_USER_UI_CLIPBOARD_H

#include "user/desktop/wire/messages.h"
#include "user/ui/file_list.h"

#include <stddef.h>

#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace FeatherOS::UI
{

// What the clipboard holds: UTF-8 text, or a file list (UI/file_list.h) that a consumer of text
// sees only as its paths.
struct ClipboardContent
{
    Desktop::Wire::ClipboardKind kind = Desktop::Wire::ClipboardKind::Text;
    std::string bytes;
};

// The program's end of the session's clipboard (M44 design D4). It sends what is set and asks for
// what is pasted; the compositor sends it nowhere else.
class ClipboardRemote
{
public:
    ClipboardRemote() = default;
    ClipboardRemote(const ClipboardRemote&) = delete;
    ClipboardRemote& operator=(const ClipboardRemote&) = delete;
    virtual ~ClipboardRemote() = default;

    // False when the bytes did not all go out.
    virtual bool Send(Desktop::Wire::ClipboardKind kind, std::string_view bytes) = 0;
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
    // False, with the clipboard unchanged, when the list cannot be encoded.
    static bool SetFiles(const std::vector<FileListEntry>& entries);
    // This process's text: what it set last or what a paste fetched last; for a file list, its
    // paths.
    static std::string Get();
    static bool Empty();
    static void Clear();

    // The text at once without a remote, or when this process's last Set did not reach it (too
    // large, or sending gave up: what the user copied last is here) and the keyboard has not left
    // since; else asks it, and `done` gets
    // the answer later, unless Cancel(owner) or another Ask comes first. One ask is open at a time.
    static std::optional<std::string> Ask(const void* owner,
                                          std::function<void(const std::string&)> done);
    // The same with the kind; only a program that reads files uses it.
    static std::optional<ClipboardContent>
    AskContent(const void* owner, std::function<void(const ClipboardContent&)> done);
    static void Cancel(const void* owner);
    // Another program may copy from now on, so an unsent text no longer shadows the session's.
    static void FocusLost();

    // The remote's answer, for Ask. Nothing happens when none is open. A file list that
    // DecodeFileList refuses is delivered as empty text.
    static void Deliver(Desktop::Wire::ClipboardKind kind, const std::string& bytes);
    static void SetRemote(ClipboardRemote* remote);
};

} // namespace FeatherOS::UI

#endif
