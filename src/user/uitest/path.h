#ifndef FEATHEROS_USER_UITEST_PATH_H
#define FEATHEROS_USER_UITEST_PATH_H

#include "user/uitest/backend.h"

#include <string>
#include <vector>

namespace FeatherOS::UITestCore
{

// One step below the app: `Role:Name` (a bare `Role` takes any name) or `#identifier`.
struct Segment
{
    bool by_identifier = false;
    std::string identifier;
    std::string role;
    bool any_name = true;
    std::string name;
};

// `APP/Role:Name/...`. The app is an app id or a window title; it may be empty.
struct Path
{
    std::string app;
    std::vector<Segment> segments;
};

Path ParsePath(const std::string& text);

// Which nodes the segments reach. Each segment is found anywhere below the nodes the one before
// it matched, and the first anywhere in the tree. An empty segment list matches none.
std::vector<bool> MatchPath(const Path& path, const std::vector<Node>& tree);

// The tree as DumpTree prints it, with `with_bounds` as there.
std::string DumpNodes(const std::vector<Node>& tree, bool with_bounds = true);

} // namespace FeatherOS::UITestCore

#endif
