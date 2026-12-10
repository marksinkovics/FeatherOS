#ifndef FEATHEROS_USER_UI_WINDOW_ACCESS_H
#define FEATHEROS_USER_UI_WINDOW_ACCESS_H

#include "user/desktop/client/access_provider.h"

#include <stdint.h>

#include <functional>
#include <string_view>

namespace FeatherOS::Desktop
{
class Connection;
}

namespace FeatherOS::UI
{

class Window;

// The toolkit's side of the access protocol (design ui-text-accessibility.md 2.2, 2.3): the
// window's semantic tree as an AccessProvider, and its events sent to the reader while the
// compositor says one wants them. The root (0, 0) lists the content and the layers; the open
// popups are the content's last children, as semantic.h's ListChildren has it.
class WindowAccess final : public Desktop::AccessProvider
{
public:
    // `surface` gives the surface number of the window now (a layer's is set after construction).
    WindowAccess(Window& window, Desktop::Connection& connection, std::function<uint32_t()> surface,
                 std::function<int64_t()> now_ms);

    // True once the window is ending: a query is then answered Gone.
    bool Closing() const;

protected:
    uint32_t OnNode(uint32_t surface, Desktop::AccessRef ref,
                    Desktop::AccessNodeData* data) override;
    uint32_t OnChildren(uint32_t surface, Desktop::AccessRef ref, uint32_t first,
                        Desktop::AccessRef* out, uint32_t capacity, uint32_t* count,
                        uint32_t* total) override;
    uint32_t OnNodeAt(uint32_t surface, int32_t x, int32_t y, Desktop::AccessRef* ref) override;
    uint32_t OnAction(uint32_t surface, Desktop::AccessRef ref, uint32_t action, int32_t value,
                      std::string_view text) override;
    void OnFlags(uint32_t flags) override;

private:
    bool Mine(uint32_t surface) const;

    Window& m_window;
    Desktop::Connection& m_connection;
    std::function<uint32_t()> m_surface;
    std::function<int64_t()> m_now_ms;
};

} // namespace FeatherOS::UI

#endif
