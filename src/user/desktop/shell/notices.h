#ifndef FEATHEROS_USER_DESKTOP_SHELL_NOTICES_H
#define FEATHEROS_USER_DESKTOP_SHELL_NOTICES_H

#include "user/desktop/wire/messages.h"
#include "user/desktop/wire/shell_messages.h"
#include "user/text/foreign.h"

#include <stddef.h>
#include <stdint.h>

#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace FeatherOS::Desktop::Shell
{

// The notices the shell holds (M42 1.9, I17: the list is lost with the shell). Without a view: the
// toasts layer and the popover show Notices() and Toasts().
constexpr size_t MaxNotices = 64;
constexpr size_t MaxToasts = 4;
constexpr size_t NoticeTitleBytes = 96;
// A press on a toast younger than this does nothing, so that a click meant for a window does not
// land on a toast that came under it.
constexpr int64_t ToastPressGuardMs = 400;
// QuitLimit ends of one app within QuitWindowMs: it is not offered again (M45 D24).
constexpr int64_t QuitWindowMs = 60000;
constexpr size_t QuitLimit = 3;

// The one thing a notice offers; only the shell chooses it.
enum class NoticeAction : uint8_t
{
    None,
    Reopen,
    OpenTrash,
    OpenFiles,
    ShowScreenshots,
    // The target is the file's path; a folder is its parent.
    ShowScreenshot,
    Restart,
};

struct Notice
{
    uint64_t serial = 0;
    uint32_t app = 0; // 0 is the shell's own
    uint32_t id = 0;
    uint32_t glyph = 0;
    Text::Foreign title;
    Text::Foreign body;
    int64_t posted_ms = 0;
    // Its toast stays until answered, whatever the setting for how long toasts stay.
    bool sticky = false;
    NoticeAction action = NoticeAction::None;
    std::string target;  // the app id the notice is about, or the folder Show opens
    std::string details; // what the Details button puts into the body; empty for no button
};

struct NoticeAnswer
{
    NoticeAction action = NoticeAction::None;
    std::string target;
};

struct Toast
{
    uint64_t serial = 0; // of the notice in the list
    int64_t shown_ms = 0;
    int64_t expires_ms = -1; // -1: stays until dismissed
};

struct NoticePress
{
    // False: the press was too early, or there is no such toast.
    bool handled = false;
    // True for an app's notice: the shell sends NotifyActivated and activates the app.
    bool activate = false;
    uint32_t app = 0;
    uint32_t id = 0;
};

// The shell's own words (M42 1.9): "No windows", "Moved to Workspace n", "<app> quit
// unexpectedly", else empty. `value` is the workspace for kind 2; `app_name` is for kind 3.
std::string HintNoticeText(uint32_t kind, uint32_t value, std::string_view app_name);
// "<app> cancelled the log out", or restart or shut down, by the Session::End kind asked for.
std::string QuitRefusedText(std::string_view app_name, uint32_t kind);
std::string LaunchFailedText(std::string_view name, std::string_view reason);
std::string KeepsQuittingText(std::string_view name);
// The action's button, empty for None.
const char* NoticeActionText(NoticeAction action);

class QuitHistory final
{
public:
    // True when this end is at least the QuitLimit-th of the app within QuitWindowMs.
    bool Ended(std::string_view app_id, int64_t now_ms);

    // The app's ends in the watch's life.
    size_t Count(std::string_view app_id) const;

private:
    std::vector<std::pair<std::string, int64_t>> m_ends;
    std::vector<std::string> m_all;
};
// The list's time: "now", "5 min ago", "2 h ago", "3 d ago".
std::string NoticeAge(int64_t age_ms);

class NoticeModel final
{
public:
    // 5, 10 or 0 (until dismissed); anything else is 5.
    void SetSeconds(uint32_t seconds);
    // On: no toast is made, and the toasts shown go (the list keeps them).
    void SetDnd(bool on);
    bool Dnd() const;

    // The first line of `text` is the title, the rest the body; a notice with no text at all is
    // dropped. With NoticeReplaces the app's notice of the same id goes first, so the new one is
    // the newest in both lists. True when a toast was made.
    bool Post(uint32_t app, const Wire::Notify& notify, int64_t now_ms,
              NoticeAction action = NoticeAction::None, std::string_view target = {});
    // The shell's own: the same text twice shows once, as the newest.
    bool PostOwn(std::string_view text, int64_t now_ms);
    // The shell's own, sticky, the first line of `text` the title. It takes the place of an earlier
    // one with the same text or about the same target.
    bool PostSticky(std::string_view text, NoticeAction action, std::string_view target,
                    int64_t now_ms, std::string_view details = {});
    // Turns the notice into its details card: the same notice as the newest, its body the
    // details. False without details, and for a toast younger than ToastPressGuardMs.
    bool Expand(uint64_t serial, int64_t now_ms);
    // Adds a sentence to what Details will show; false for a notice without Details.
    bool AppendDetails(uint64_t serial, std::string_view text);
    // The notice's action was used: it is answered and goes. None for a notice without one, and
    // for a toast younger than ToastPressGuardMs.
    NoticeAnswer Act(uint64_t serial, int64_t now_ms);

    // Removes the toasts that are due; true when any went.
    bool Advance(int64_t now_ms);
    // The next time Advance has work, or false.
    bool NextDeadline(int64_t* deadline_ms) const;

    NoticePress Press(size_t toast, int64_t now_ms);
    void DismissToast(size_t toast);
    void Remove(uint64_t serial);
    void Clear();

    // Newest first.
    const std::vector<Notice>& Notices() const;
    // Oldest first.
    const std::vector<Toast>& Toasts() const;
    const Notice* Find(uint64_t serial) const;

private:
    void Add(Notice notice, int64_t now_ms, bool* toasted);
    void Drop(uint64_t serial);
    bool Guarded(uint64_t serial, int64_t now_ms) const;
    template <typename Match> void DropWhere(Match match);

    std::vector<Notice> m_notices;
    std::vector<Toast> m_toasts;
    uint64_t m_serial = 0;
    uint32_t m_seconds = 5;
    bool m_dnd = false;
};

} // namespace FeatherOS::Desktop::Shell

#endif
