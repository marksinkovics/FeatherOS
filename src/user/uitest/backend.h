#ifndef FEATHEROS_USER_UITEST_BACKEND_H
#define FEATHEROS_USER_UITEST_BACKEND_H

#include "user/ui/geometry.h"
#include "user/ui/semantic.h"

#include <stddef.h>
#include <stdint.h>

#include <string>
#include <vector>

namespace FeatherOS::UITestCore
{

// A top-level window of a program; `handle` is the backend's own number for it.
struct WindowInfo
{
    uint64_t handle = 0;
    std::string app;
    std::string title;
};

// One node of a window's tree as a snapshot, owned strings so a backend over a wire can fill it.
struct Node
{
    UI::NodeId id;
    UI::Role role = UI::Role::Generic;
    std::string name;
    std::string value;
    std::string identifier;
    uint32_t states = 0;
    bool has_range = false;
    int32_t number = 0;
    UI::Rectangle bounds{0, 0, 0, 0};
    size_t depth = 0;
    UI::Relation relation = UI::Relation::None;
    // The window it belongs to.
    uint64_t window = 0;
    // The surface `bounds` is in: the window's, or a popup's own; 0 when that popup has ended.
    uint64_t surface = 0;
};

class Backend
{
public:
    virtual ~Backend() = default;

    // The windows whose app id or title is `app`; every window for an empty `app`.
    virtual std::vector<WindowInfo> WindowsOf(const std::string& app) = 0;
    // The window's nodes in tree order, popups and layers included, each after its parent.
    virtual std::vector<Node> Tree(const WindowInfo& window) = 0;
    // The node's place on the screen now; false when its surface has no place.
    virtual bool ScreenRect(const Node& node, UI::Rectangle* screen) = 0;
    // One round of the programs and the compositor; true when it moved or painted something.
    virtual bool Step() = 0;
    // True while something animates, which Step alone does not tell.
    virtual bool Animating() = 0;
    virtual int64_t Now() = 0;
};

} // namespace FeatherOS::UITestCore

#endif
