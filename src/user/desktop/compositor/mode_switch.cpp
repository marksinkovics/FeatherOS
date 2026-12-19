#include "user/desktop/compositor/mode_switch.h"

#include <string.h>

namespace FeatherOS::Desktop
{

void ModeSwitch::Fill(Wire::Modes* modes) const
{
    memset(modes, 0, sizeof(*modes));
    if (m_control == nullptr)
    {
        return;
    }
    const Wire::ModeEntry current = m_control->Current();
    modes->width = current.width;
    modes->height = current.height;
    modes->count = static_cast<uint32_t>(m_control->Modes(modes->modes, Wire::MaxModes));
    modes->flags =
        (m_control->Changeable() ? Wire::ModesChangeable : 0) | (m_trial ? Wire::ModesTrial : 0);
}

ModeSwitch::Outcome ModeSwitch::Request(uint32_t app, uint32_t width, uint32_t height, int64_t now)
{
    Outcome out;
    out.asker = app;
    out.size = {width, height};
    if (m_control == nullptr || !m_control->Changeable())
    {
        out.status = Wire::ModeRefused;
        return out;
    }
    const Wire::ModeEntry current = m_control->Current();
    out.size = current;
    Wire::ModeEntry listed[Wire::MaxModes];
    const size_t count = m_control->Modes(listed, Wire::MaxModes);
    bool known = false;
    for (size_t index = 0; index < count; ++index)
    {
        known = known || (listed[index].width == width && listed[index].height == height);
    }
    if (!known || (current.width == width && current.height == height))
    {
        out.status = Wire::ModeRefused;
        return out;
    }
    if (m_trial)
    {
        out.status = Wire::ModeBusy;
        return out;
    }
    if (!m_control->Apply(width, height))
    {
        out.status = Wire::ModeFailed;
        return out;
    }
    m_trial = true;
    m_asker = app;
    m_previous = current;
    m_now = {width, height};
    m_due = now + Wire::ModeConfirmMs;
    out.status = Wire::ModeTrial;
    out.size = m_now;
    out.timeout_ms = static_cast<uint32_t>(Wire::ModeConfirmMs);
    return out;
}

ModeSwitch::Outcome ModeSwitch::Answer(uint32_t app, bool keep)
{
    Outcome out;
    if (!m_trial || app != m_asker)
    {
        return out;
    }
    if (keep)
    {
        m_trial = false;
        out.status = Wire::ModeKept;
        out.asker = app;
        out.size = m_now;
        return out;
    }
    return Undo(m_now);
}

ModeSwitch::Outcome ModeSwitch::Expire(int64_t now)
{
    if (!m_trial || now < m_due)
    {
        return {};
    }
    return Undo(m_now);
}

void ModeSwitch::DropClient(uint32_t app)
{
    if (m_trial && app == m_asker)
    {
        Undo(m_now);
    }
}

ModeSwitch::Outcome ModeSwitch::Undo(const Wire::ModeEntry& shown)
{
    Outcome out;
    out.asker = m_asker;
    m_trial = false;
    if (m_control != nullptr && m_control->Apply(m_previous.width, m_previous.height))
    {
        out.status = Wire::ModeReverted;
        out.size = m_previous;
    }
    else
    {
        out.status = Wire::ModeFailed;
        out.size = shown;
    }
    return out;
}

} // namespace FeatherOS::Desktop
