#ifndef FEATHEROS_USER_DESKTOP_SESSION_LAUNCH_PLAN_H
#define FEATHEROS_USER_DESKTOP_SESSION_LAUNCH_PLAN_H

#include "user/desktop/session/grant_store.h"
#include "user/desktop/session/registry.h"
#include "user/desktop/session/session_wire.h"

#include <stddef.h>
#include <stdint.h>
#include <string>
#include <string_view>
#include <vector>

namespace FeatherOS::Desktop::Session
{

// The live children `desktop` may have: the ceiling of `ResourceChildren` that its `Identity`
// reaches (`User::MaximumChildLimit`, also the size of libc's table of them), which `desktop`
// raises its cap to at start (security 5.10, S7-2). It counts the compositor, the shell, the
// readers and the apps against it, so a launch is refused when `running` has reached it.
constexpr size_t MaxChildren = User::MaximumChildLimit;
// /dev/null, /dev/zero, /dev/random and /dev/tty, which libc adds to every view it builds.
constexpr size_t LibcViewDevices = 4;

// What an unconfined app (Terminal, Files, Settings, Task Manager) holds (security 5.10, Q7): the
// session's own rights less `Seat` and `Service`, which only the desktop's parts hold, and the
// identity and administrative ones (`Identity`, `Mount`, `NetAdmin`, `Time`) that `desktop` keeps.
constexpr uint64_t UnconfinedAppRights = User::RightSignal | User::RightNetClient |
                                         User::RightNetServer | User::RightIpc | User::RightPower |
                                         User::RightElevate | User::RightSound;

// Pages is not in it: an entry names it (`rights=...,pages`) and AppRights keeps it only then.
constexpr uint64_t AppRightsCeiling = UnconfinedAppRights | User::RightPages;

// What an app starts with: what its entry asks (all, when it says nothing), at most an
// unconfined app's, and without `Elevate` when the entry is confined (`confined=yes`, or a
// `view=`).
uint64_t AppRights(const AppEntry& entry);

// One entry of a view; access is User::ViewRead, ViewWrite and ViewExecute.
struct ViewGrant
{
    std::string path;
    uint32_t access = 0;
};

// The views of security 5.10 as S4 1.9 corrects them, before libc's four devices.
std::vector<ViewGrant> GreeterView();
// With `tester` (a test build whose compositor starts a tester role) the view also reads /tmp,
// where the smoke tests keep the script the tester runs; the program it starts inherits the view.
std::vector<ViewGrant> CompositorView(bool tester = false);
bool StartsTester(const std::vector<std::string>& compositor_words);

// out holds MaxNoteBytes + 1 bytes. Bytes that are not UTF-8, controls and bidi characters are
// dropped; a note is cut between characters. Returns its length.
size_t CleanNote(std::string_view note, char* out);

// What `desktop` does for one launch, decided from the registry's entry alone: the program's
// words, its identity and the roles it is granted. Holds its own bytes, so a plan outlives the
// entry and the request.
class LaunchPlan
{
public:
    size_t WordCount() const;
    // The program's path first, then its arguments; nullptr past the last.
    const char* Word(size_t index) const;
    const char* AppId() const;
    uint32_t Roles() const;
    uint64_t Rights() const;
    // The entry's `view=`, added to the defaults of a confined app.
    const char* View() const;
    bool Confined() const;
    // The app runs once: `desktop` answers AlreadyRunning, with the process, when it does.
    bool Single() const;
    // Its entry says `flags=files` (folder-grants.md D4).
    bool OpensFiles() const;

private:
    friend bool PlanLaunch(const AppEntry&, size_t, size_t, LaunchPlan*, uint32_t*);

    char m_command[MaxCommandBytes + 1] = {};
    uint16_t m_offsets[MaxCommandWords] = {};
    size_t m_words = 0;
    char m_app_id[MaxIdLength + 1] = {};
    uint32_t m_roles = 0;
    uint64_t m_rights = 0;
    char m_view[MaxViewBytes + 1] = {};
    bool m_confined = false;
    bool m_single = false;
    bool m_opens_files = false;
};

// documents is how many the request brings; running is how many children `desktop` has now.
// True with *status LaunchStatus::Started and the plan made; otherwise false, *status says why
// and the plan is left as it was: Refused (more documents than MaxDocuments, or an entry whose
// command does not split), TooManyPrograms (running has reached MaxChildren). A full-screen entry
// is planned like any other: the app asks the compositor for the screen itself. Whether a `single`
// app runs already is `desktop`'s to know (Single).
bool PlanLaunch(const AppEntry& entry, size_t documents, size_t running, LaunchPlan* plan,
                uint32_t* status);

// What the user granted the app (docs/design/folder-grants.md), only folders that exist now.
struct AppGrants
{
    std::vector<GrantEntry> folders;
    bool full_access = false;
    bool full_changes = false;
    // Those of FullAccessRoots that exist.
    std::vector<std::string> full_roots;
};

// The view of a confined app (folder-grants.md 4): `/system:rx`, its folder
// `<home>/Library/<id>:rw` lifting a hide of `<home>/Library`, the entry's, the folders granted and
// Full Disk Access's roots (only with a home). folders are what `desktop` makes as the user first,
// in order. False for a plan without a view, one whose view does not parse, and one that would pass
// the 16 entries with libc's four devices.
bool AppView(const LaunchPlan& plan, std::string_view home, const AppGrants& grants,
             std::vector<ViewGrant>* view, std::vector<std::string>* folders);

} // namespace FeatherOS::Desktop::Session

#endif
