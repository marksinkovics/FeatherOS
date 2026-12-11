#ifndef FEATHEROS_USER_SCREENSHOT_RUN_H
#define FEATHEROS_USER_SCREENSHOT_RUN_H

#include "user/desktop/client/peer.h"
#include "user/screenshot/saver.h"

#include <string_view>
#include <sys/types.h>
#include <time.h>

namespace FeatherOS::Screenshot
{

constexpr int ExitSaved = 0;
constexpr int ExitNotSaved = 1;
constexpr int ExitNotPermitted = 2;

// How long a Captured may take.
constexpr int CaptureTimeoutMs = 2000;

struct RunRequest
{
    std::string_view note;
    std::string_view home;
    pid_t pid = 0;
    struct tm time = {};
};

// One screenshot over a connected peer. Every run that sends Capture and keeps its connection posts
// exactly one notice. Returns the program's exit status.
int Run(Desktop::Peer& peer, Files& files, const RunRequest& request);

} // namespace FeatherOS::Screenshot

#endif
