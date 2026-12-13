#ifndef FEATHEROS_USER_DESKTOP_SHELL_DIALOGS_H
#define FEATHEROS_USER_DESKTOP_SHELL_DIALOGS_H

#include "user/desktop/client/shell.h"
#include "user/desktop/session/registry.h"
#include "user/ui/controls/button.h"
#include "user/ui/controls/list_view.h"
#include "user/ui/window.h"

#include <stdint.h>

#include <functional>
#include <string>
#include <vector>

namespace FeatherOS::Desktop::Shell
{

// The name a notice or a list shows for an app: its short name when it was launched, else its ID.
std::string AppLabel(const Wire::ShellApp& app, const Session::Registry& registry);

// One row of the Force Quit list: a connected app and whether it answers.
struct ForceQuitEntry
{
    uint32_t app = 0;
    std::string name;
    bool unresponsive = false;
};

// The apps the compositor listed, by number, named as the bar names them; the text of a row.
std::vector<ForceQuitEntry> ForceQuitEntries(const ShellMirror& mirror,
                                             const Session::Registry& registry);
std::string ForceQuitRowText(const ForceQuitEntry& entry);

// The shell's dialogs (M42 1.7, "Dialogs of the shell"): one at a time, each in a window the shell
// opens on a Modal layer and closes when the dialog is gone. A confirmation names a session end
// (Session::EndRestart, EndShutDown or EndLogOut) and asks before it goes out; About informs;
// the Force Quit list shows the connected apps, live, and its button works only on one that does
// not answer.
class ShellDialogs final
{
public:
    struct Hooks
    {
        // The window of the Modal layer for a dialog; null when it cannot be opened.
        std::function<UI::Window*()> open;
        std::function<void(UI::Window* window)> close;
        std::function<void(uint32_t kind)> end_session;
        std::function<void(uint32_t app)> force_quit;
        // The Trash's question was answered Empty Trash.
        std::function<void()> empty_trash;
        std::function<void(const std::string& line)> say;
    };

    ShellDialogs(const ShellMirror& mirror, const Session::Registry& registry, Hooks hooks);

    bool Open() const;
    bool ForceQuitOpen() const;

    // False while another dialog is open or no window could be opened.
    bool About();
    bool Shortcuts();
    bool Confirm(uint32_t kind);
    // The app that cancelled an end: while it is there, Confirm also offers to end it anyway.
    void SetRefuser(uint32_t app);
    bool ConfirmEmptyTrash();
    bool ForceQuitList();

    // The compositor's lists changed.
    void Refresh();

private:
    bool Begin(UI::Window*& window);
    void Done();
    void Say(const std::string& line) const;
    void UpdateForceButton();

    const ShellMirror& m_mirror;
    const Session::Registry& m_registry;
    Hooks m_hooks;
    UI::Window* m_window = nullptr;
    UI::ListView* m_list = nullptr;
    UI::PushButton* m_force = nullptr;
    std::vector<ForceQuitEntry> m_entries;
    uint32_t m_pending = 0;
    uint32_t m_refuser = 0; // 0: none
};

} // namespace FeatherOS::Desktop::Shell

#endif
