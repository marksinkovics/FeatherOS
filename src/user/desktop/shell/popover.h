#ifndef FEATHEROS_USER_DESKTOP_SHELL_POPOVER_H
#define FEATHEROS_USER_DESKTOP_SHELL_POPOVER_H

#include "user/desktop/shell/notices.h"
#include "user/desktop/wire/shell_messages.h"
#include "user/ui/geometry.h"
#include "user/ui/window.h"

#include <stddef.h>
#include <stdint.h>

#include <functional>

namespace FeatherOS::Desktop::Shell
{

constexpr int32_t PopoverWidth = 290;
constexpr int32_t PopoverPadding = 10;
constexpr int32_t PopoverGap = 8;
// The list scrolls beyond this height.
constexpr int32_t PopoverListMaxHeight = 300;

// The notification list as a popover of the bar (M42 1.7, 1.9): header with Clear All, Do Not
// Disturb, then the notices newest first with the age of each, or "No notifications". It is one
// layer of `Popover`, dismissable, that the compositor ends at a press elsewhere.
class NoticePopover final
{
public:
    struct Hooks
    {
        std::function<UI::Window*(const Wire::SetLayer& placement, UI::Size size)> open;
        std::function<bool(UI::Window* window, const Wire::SetLayer& placement, UI::Size size)>
            resize;
        std::function<void(UI::Window* window)> close;
        std::function<void(uint64_t serial)> remove;
        std::function<void()> clear;
        std::function<void(bool on)> dnd;
        // The popover is gone, by Close, Escape or the compositor.
        std::function<void()> closed;
    };

    explicit NoticePopover(Hooks hooks);
    NoticePopover(const NoticePopover&) = delete;
    NoticePopover& operator=(const NoticePopover&) = delete;

    // `anchor_right` is the right edge of the bell in the output; the popover ends there, but never
    // closer than 6 px to the output's edge.
    bool Open(const NoticeModel& model, int64_t now_ms, int32_t output_width, int32_t anchor_right);
    void Close();
    bool IsOpen() const;
    // The list or the switch changed.
    void Refresh(const NoticeModel& model, int64_t now_ms);

    UI::Window* Surface() const;
    const Wire::SetLayer& Placement() const;
    UI::Size BufferSize() const;

private:
    void Ended();
    void Build(const NoticeModel& model, int64_t now_ms, bool fresh);

    Hooks m_hooks;
    UI::Window* m_window = nullptr;
    Wire::SetLayer m_placement = {};
    UI::Size m_size{0, 0};
    int32_t m_right = 6;
};

} // namespace FeatherOS::Desktop::Shell

#endif
