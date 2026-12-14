#ifndef FEATHEROS_USER_DESKTOP_SESSION_SESSION_CLIENT_H
#define FEATHEROS_USER_DESKTOP_SESSION_SESSION_CLIENT_H

#include "user/desktop/session/session_wire.h"

#include <stddef.h>
#include <stdint.h>

#include <string>
#include <string_view>
#include <vector>

namespace FeatherOS::Desktop::Session
{

// The asking side of `feather-session` (design 1.2): one request, one answer, over a connection
// that is closed afterwards. Blocking, with every wait bounded.
constexpr char DefaultSessionName[] = "feather-session";
constexpr int SessionAnswerMs = 5000;
// How long a program asking waits for `desktop` to take its connection.
constexpr int SessionConnectMs = 2000;

enum class AskError : uint8_t
{
    None,
    NoConnection, // errno says why
    Failed,       // sending or reading failed, or the answer was not a Result
    TimedOut,
};

struct Answer
{
    LaunchStatus status = LaunchStatus::CannotStart;
    uint64_t process = 0;
};

// close-on-exec and not below 16, so that nothing a program starts can hold it by accident.
int ConnectSession(int timeout_ms);

AskError AskOn(int descriptor, SessionOp op, const void* body, size_t body_size, int timeout_ms,
               Answer* answer);

// What a launch carries besides the app (M44 1.1): a note, which only the Shell role may send, and
// up to MaxDocuments absolute paths with an open descriptor each, which stay the caller's.
struct LaunchWithDocument
{
    std::string path;
    int descriptor = -1;
};

struct LaunchWith
{
    bool has_note = false;
    std::string note;
    std::vector<LaunchWithDocument> documents;
};

AskError AskLaunchOn(int descriptor, const Launch& request, const LaunchWith& with, int timeout_ms,
                     Answer* answer);

AskError AskLaunch(const char* app_id, bool new_instance, Answer* answer);
AskError AskLaunchWith(const char* app_id, bool new_instance, const LaunchWith& with,
                       Answer* answer);
AskError AskEndSession(uint32_t kind, Answer* answer);
// docs/design/folder-grants.md 6: only Settings and the portal are answered Started.
AskError AskGrantChange(const GrantChange& change, Answer* answer);
// A RemovableMount, RemovableUnmount or RemovableEject of `disk`; for Failed, the errno is
// answer->process.
AskError AskRemovable(uint32_t action, std::string_view disk, Answer* answer);
// AskRemovable as 0, EPERM for a refusal, ECONNREFUSED for no answer, or the failed call's errno.
int RemovableError(uint32_t action, std::string_view disk);

const char* LaunchStatusText(LaunchStatus status);

} // namespace FeatherOS::Desktop::Session

#endif
