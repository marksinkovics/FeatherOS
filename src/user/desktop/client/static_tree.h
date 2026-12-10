#ifndef FEATHEROS_USER_DESKTOP_CLIENT_STATIC_TREE_H
#define FEATHEROS_USER_DESKTOP_CLIENT_STATIC_TREE_H

#include "user/desktop/client/access_provider.h"

#include <stddef.h>
#include <stdint.h>

#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace FeatherOS::Desktop
{

// A handful of fixed nodes for a program without a toolkit window (design 2.4): a canvas, a score.
// Ids are the program's own, 1 or more; the root (0, 0) lists the nodes with no parent. The
// program changes a node's fields through Find and sends an event or an announcement itself.
class StaticTree final : public AccessProvider
{
public:
    static constexpr size_t MaxNodes = 64;
    static constexpr uint32_t EnabledState = 1U << 0;
    static constexpr uint32_t VisibleState = 1U << 1;

    struct Node
    {
        uint32_t id = 0;
        // 0 for a top node.
        uint32_t parent = 0;
        // The wire's numbers: the toolkit's roles, state bits and action bits.
        uint32_t role = 0;
        uint32_t states = EnabledState | VisibleState;
        uint32_t actions = 0;
        int32_t x = 0;
        int32_t y = 0;
        int32_t width = 0;
        int32_t height = 0;
        std::string name;
        std::string text;
        std::string description;
        std::string shortcut;
        std::string identifier;
    };

    // Called for an action the node lists and is enabled for; true when it ran.
    using ActionHandler =
        std::function<bool(uint32_t id, uint32_t action, int32_t value, std::string_view text)>;

    explicit StaticTree(uint32_t surface);

    uint32_t Surface() const;
    void SetSurface(uint32_t surface);
    // False for an id that is 0 or taken, a parent that is not there, or a full tree.
    bool Add(Node node);
    // Null for no such id; the pointer lasts until the next Add.
    Node* Find(uint32_t id);
    size_t Size() const;
    void SetActionHandler(ActionHandler handler);

protected:
    uint32_t OnNode(uint32_t surface, AccessRef ref, AccessNodeData* data) override;
    uint32_t OnChildren(uint32_t surface, AccessRef ref, uint32_t first, AccessRef* out,
                        uint32_t capacity, uint32_t* count, uint32_t* total) override;
    uint32_t OnNodeAt(uint32_t surface, int32_t x, int32_t y, AccessRef* ref) override;
    uint32_t OnAction(uint32_t surface, AccessRef ref, uint32_t action, int32_t value,
                      std::string_view text) override;

private:
    size_t ChildCount(uint32_t parent) const;

    uint32_t m_surface;
    std::vector<Node> m_nodes;
    ActionHandler m_handler;
};

} // namespace FeatherOS::Desktop

#endif
