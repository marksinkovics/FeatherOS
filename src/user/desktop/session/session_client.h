#ifndef FEATHEROS_USER_DESKTOP_SESSION_SESSION_CLIENT_H
#define FEATHEROS_USER_DESKTOP_SESSION_SESSION_CLIENT_H

#include "user/desktop/session/session_wire.h"

#include <stddef.h>
#include <stdint.h>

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

AskError AskLaunch(const char* app_id, bool new_instance, Answer* answer);
AskError AskEndSession(uint32_t kind, Answer* answer);

const char* LaunchStatusText(LaunchStatus status);

} // namespace FeatherOS::Desktop::Session

#endif
