#ifndef FEATHEROS_USER_DESKTOP_SHELL_POPOVER_H
#define FEATHEROS_USER_DESKTOP_SHELL_POPOVER_H

#include "user/desktop/shell/status.h"
#include "user/desktop/shell/notices.h"
#include "user/desktop/sound_device.h"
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
        // A row's button.
        std::function<void(uint64_t serial)> act;
        std::function<void(uint64_t serial)> details;
    };

    explicit NoticePopover(Hooks hooks);
    NoticePopover(const NoticePopover&) = delete;
    NoticePopover& operator=(const NoticePopover&) = delete;

    // Before Open.
    void SetScale(int32_t scale);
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
    int32_t m_scale = 1000;
    UI::Window* m_window = nullptr;
    Wire::SetLayer m_placement = {};
    UI::Size m_size{0, 0};
    int32_t m_right = 6;
};

constexpr int32_t ClockPopoverWidth = 248;

// The clock's popover (M42 1.7): the time, the date and the month with today marked, weeks from
// Monday, as the prototype's `statusPop('clock')`. A layer like the notice list.
class ClockPopover final
{
public:
    struct Hooks
    {
        std::function<UI::Window*(const Wire::SetLayer& placement, UI::Size size)> open;
        std::function<bool(UI::Window* window, const Wire::SetLayer& placement, UI::Size size)>
            resize;
        std::function<void(UI::Window* window)> close;
        // The popover is gone, by Close, Escape or the compositor.
        std::function<void()> closed;
    };

    explicit ClockPopover(Hooks hooks);
    ClockPopover(const ClockPopover&) = delete;
    ClockPopover& operator=(const ClockPopover&) = delete;

    // Before Open.
    void SetScale(int32_t scale);
    void SetTwelveHour(bool twelve_hour);
    // `anchor_right` as in NoticePopover::Open.
    bool Open(int64_t epoch_seconds, int32_t output_width, int32_t anchor_right);
    void Close();
    bool IsOpen() const;
    // The minute changed.
    void Refresh(int64_t epoch_seconds);

    UI::Window* Surface() const;
    const Wire::SetLayer& Placement() const;
    UI::Size BufferSize() const;

private:
    void Build(int64_t epoch_seconds, bool fresh);

    Hooks m_hooks;
    int32_t m_scale = 1000;
    bool m_twelve_hour = false;
    UI::Window* m_window = nullptr;
    Wire::SetLayer m_placement = {};
    UI::Size m_size{0, 0};
    int32_t m_right = 6;
};

constexpr int32_t NetworkPopoverWidth = 240;

// The network item's popover (M42 1.7): the adapter's state and addresses, and the way to the
// Network pane of Settings.
class NetworkPopover final
{
public:
    struct Hooks
    {
        std::function<UI::Window*(const Wire::SetLayer& placement, UI::Size size)> open;
        std::function<bool(UI::Window* window, const Wire::SetLayer& placement, UI::Size size)>
            resize;
        std::function<void(UI::Window* window)> close;
        std::function<void()> closed;
        std::function<void()> settings;
    };

    explicit NetworkPopover(Hooks hooks);
    NetworkPopover(const NetworkPopover&) = delete;
    NetworkPopover& operator=(const NetworkPopover&) = delete;

    void SetScale(int32_t scale);
    // `anchor_right` as in NoticePopover::Open.
    bool Open(const NetworkState& state, int32_t output_width, int32_t anchor_right);
    void Close();
    bool IsOpen() const;
    void Refresh(const NetworkState& state);

    UI::Window* Surface() const;
    UI::Size BufferSize() const;

private:
    void Build(const NetworkState& state, bool fresh);

    Hooks m_hooks;
    int32_t m_scale = 1000;
    UI::Window* m_window = nullptr;
    UI::Size m_size{0, 0};
    int32_t m_right = 6;
};

constexpr int32_t VolumePopoverWidth = 240;

// The sound item's popover: the master's slider and mute, or why there is no sound, and the way to
// the Sound pane of Settings.
class VolumePopover final
{
public:
    struct Hooks
    {
        std::function<UI::Window*(const Wire::SetLayer& placement, UI::Size size)> open;
        std::function<void(UI::Window* window)> close;
        std::function<void()> closed;
        std::function<void()> settings;
        std::function<void(uint32_t volume, bool muted)> change;
    };

    explicit VolumePopover(Hooks hooks);
    VolumePopover(const VolumePopover&) = delete;
    VolumePopover& operator=(const VolumePopover&) = delete;

    void SetScale(int32_t scale);
    // `anchor_right` as in NoticePopover::Open.
    bool Open(const SoundState& state, int32_t output_width, int32_t anchor_right);
    void Close();
    bool IsOpen() const;

    UI::Window* Surface() const;
    UI::Size BufferSize() const;

private:
    void Build(const SoundState& state);

    Hooks m_hooks;
    int32_t m_scale = 1000;
    UI::Window* m_window = nullptr;
    SoundState m_state;
    UI::Size m_size{0, 0};
    int32_t m_right = 6;
};

} // namespace FeatherOS::Desktop::Shell

#endif
