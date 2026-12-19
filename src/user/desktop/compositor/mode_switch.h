#ifndef FEATHEROS_USER_DESKTOP_COMPOSITOR_MODE_SWITCH_H
#define FEATHEROS_USER_DESKTOP_COMPOSITOR_MODE_SWITCH_H

#include "user/desktop/compositor/mode_control.h"
#include "user/desktop/wire/messages.h"

#include <stdint.h>

namespace FeatherOS::Desktop
{

// The trial of a new resolution (docs/plans/a4-resolution-menu.md): a mode is applied, and unless
// its asker keeps it within Wire::ModeConfirmMs, or the asker is gone, the previous one is applied
// again. One trial at a time. Pure; time is the loop's milliseconds.
class ModeSwitch
{
public:
    struct Outcome
    {
        // A Wire::Mode* status, 0 when nothing is to be reported.
        uint32_t status = 0;
        uint32_t asker = 0;
        Wire::ModeEntry size = {};
        uint32_t timeout_ms = 0;
    };

    // Null: the display cannot change, and the list is its one mode (or empty).
    void SetControl(ModeControl* control)
    {
        m_control = control;
    }

    void Fill(Wire::Modes* modes) const;
    Outcome Request(uint32_t app, uint32_t width, uint32_t height, int64_t now);
    // Nothing is reported for an answer from anyone but the asker, or with no trial.
    Outcome Answer(uint32_t app, bool keep);
    Outcome Expire(int64_t now);
    // A trial of a client that goes away is undone and reported to no one.
    void DropClient(uint32_t app);
    bool Trial() const
    {
        return m_trial;
    }
    // -1 with no trial.
    int64_t Deadline() const
    {
        return m_trial ? m_due : -1;
    }

private:
    Outcome Undo(const Wire::ModeEntry& shown);

    ModeControl* m_control = nullptr;
    bool m_trial = false;
    uint32_t m_asker = 0;
    Wire::ModeEntry m_previous = {};
    Wire::ModeEntry m_now = {};
    int64_t m_due = 0;
};

} // namespace FeatherOS::Desktop

#endif
