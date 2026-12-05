#ifndef FEATHEROS_USER_DESKTOP_SESSION_LAUNCH_PLAN_H
#define FEATHEROS_USER_DESKTOP_SESSION_LAUNCH_PLAN_H

#include "user/desktop/session/registry.h"
#include "user/desktop/session/session_wire.h"

#include <stddef.h>
#include <stdint.h>
#include <string_view>

namespace FeatherOS::Desktop::Session
{

// The kernel's limit on live children of one process (`MaximumChildrenPerProcess`,
// src/kernel/process.cpp) and the size of libc's table of them (`MaximumChildren`,
// src/libc/spawn.cpp): 16. `desktop` counts the compositor, the shell, the readers and the apps
// against it, so a launch is refused when `running` has reached it. Security S1a raises both.
constexpr size_t MaxChildren = 16;

// Documents reach a program through the gate's pipe, from M44 B1 (not the environment): each name
// is cut to 80 bytes, so the eight of them are at most 8 * 81 bytes and `desktop` never blocks on
// writing them. Until then a launch with documents is refused (LaunchStatus::Refused).
constexpr size_t MaxDocumentNameBytes = 80;
constexpr size_t MaxDocumentPipeBytes = MaxDocuments * (MaxDocumentNameBytes + 1);

// out holds MaxDocumentNameBytes + 1 bytes. Bytes that are not UTF-8, controls and bidi characters
// are dropped; a name is cut between characters.
size_t CutDocumentName(std::string_view name, char* out);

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
    // The app runs once: `desktop` answers AlreadyRunning, with the process, when it does.
    bool Single() const;

private:
    friend bool PlanLaunch(const AppEntry&, size_t, size_t, LaunchPlan*, uint32_t*);

    char m_command[MaxCommandBytes + 1] = {};
    uint16_t m_offsets[MaxCommandWords] = {};
    size_t m_words = 0;
    char m_app_id[MaxIdLength + 1] = {};
    uint32_t m_roles = 0;
    bool m_single = false;
};

// documents is how many the request brings; running is how many children `desktop` has now.
// True with *status LaunchStatus::Started and the plan made; otherwise false, *status says why
// and the plan is left as it was: Refused (any document, until M44 B1, or an entry whose command
// does not split), NoScreen (a full-screen app), TooManyPrograms (running has reached
// MaxChildren). Whether a `single` app runs already is `desktop`'s to know (Single).
bool PlanLaunch(const AppEntry& entry, size_t documents, size_t running, LaunchPlan* plan,
                uint32_t* status);

} // namespace FeatherOS::Desktop::Session

#endif
