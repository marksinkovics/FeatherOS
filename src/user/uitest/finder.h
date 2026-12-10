#ifndef FEATHEROS_USER_UITEST_FINDER_H
#define FEATHEROS_USER_UITEST_FINDER_H

#include "user/uitest/backend.h"
#include "user/uitest/path.h"

#include <stdint.h>

#include <functional>
#include <string>
#include <vector>

namespace FeatherOS::UITestCore
{

struct Match
{
    WindowInfo window;
    // A path of the app alone names the window itself; `node` then holds only its title.
    bool whole = false;
    Node node;
};

// The trees of the windows named `app` (all of them when none is, with a line saying so), each
// under a `== app "title"` line.
std::string Trees(Backend& backend, const std::string& app);

// Every match in every window the path's app names, in tree order. A node on an ended popup
// never matches.
std::vector<Match> Search(Backend& backend, const std::string& path);
// Exactly one match, else false and `failure` says what was found, with the trees.
bool Find(Backend& backend, const std::string& path, Match* match, std::string* failure);
bool Exists(Backend& backend, const std::string& path);

// Steps the backend until `done` holds. On a limit in the backend's time it returns false and
// puts `what`, the limit and every tree in `failure` (when not null).
bool Wait(Backend& backend, const std::function<bool()>& done, int64_t limit_ms,
          const std::string& what, std::string* failure);
bool WaitFor(Backend& backend, const std::function<bool()>& predicate, int64_t limit_ms,
             std::string* failure);
bool WaitForState(Backend& backend, const std::string& path, UI::State state, int64_t limit_ms,
                  std::string* failure);
// Quiet for two steps in a row, animations included.
bool WaitIdle(Backend& backend, int64_t limit_ms, std::string* failure);

} // namespace FeatherOS::UITestCore

#endif
