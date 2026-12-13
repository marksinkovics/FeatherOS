#include "user/desktop/compositor/injector.h"

#include "libc/include/featheros/framebuffer.h"
#include "libc/include/featheros/input.h"
#include "user/desktop/compositor/seat.h"

#include <algorithm>

namespace FeatherOS::Desktop
{

int32_t PixelToAbsolute(int32_t pixel, int32_t side)
{
    if (side <= 1)
    {
        return 0;
    }
    const int64_t clamped = std::clamp(pixel, 0, side - 1);
    return static_cast<int32_t>((clamped * 32767 + (side - 1) / 2) / (side - 1));
}

bool Injector::Queue(const Wire::InjectKey& key)
{
    if (m_queue.size() >= Wire::MaxInjectQueue)
    {
        return false;
    }
    m_queue.push_back({true, key, {}});
    ++m_queued;
    return true;
}

bool Injector::Queue(const Wire::InjectPointer& pointer)
{
    if (m_queue.size() >= Wire::MaxInjectQueue)
    {
        return false;
    }
    m_queue.push_back({false, {}, pointer});
    ++m_queued;
    return true;
}

bool Injector::Pending() const
{
    return !m_queue.empty();
}

uint64_t Injector::Queued() const
{
    return m_queued;
}

uint64_t Injector::Done() const
{
    return m_done;
}

bool Injector::Holding() const
{
    return !m_keys.empty() || m_buttons != 0;
}

bool Injector::Next(Wire::InjectKey* key, Wire::InjectPointer* pointer) const
{
    const Entry& entry = m_queue.front();
    *key = entry.key;
    *pointer = entry.pointer;
    return entry.is_key;
}

uint32_t Injector::Skip()
{
    const Entry entry = m_queue.front();
    m_queue.pop_front();
    ++m_done;
    return entry.is_key ? entry.key.serial : entry.pointer.serial;
}

bool Injector::HoldsKey(uint16_t code) const
{
    return std::find(m_keys.begin(), m_keys.end(), code) != m_keys.end();
}

uint32_t Injector::Buttons() const
{
    return m_buttons;
}

uint32_t Injector::Apply(Seat& seat, uint32_t time, int32_t width, int32_t height)
{
    const Entry entry = m_queue.front();
    m_queue.pop_front();
    ++m_done;
    if (entry.is_key)
    {
        Key(seat, static_cast<uint16_t>(entry.key.code), entry.key.pressed != 0, time);
        return entry.key.serial;
    }
    const Wire::InjectPointer& report = entry.pointer;
    seat.MouseRecord(EV_ABS, ABS_X, PixelToAbsolute(report.x, width), time);
    seat.MouseRecord(EV_ABS, ABS_Y, PixelToAbsolute(report.y, height), time);
    Buttons(seat, report.buttons, time);
    if (report.wheel_vertical != 0)
    {
        seat.MouseRecord(EV_REL, REL_WHEEL, report.wheel_vertical, time);
    }
    if (report.wheel_horizontal != 0)
    {
        seat.MouseRecord(EV_REL, REL_HWHEEL, report.wheel_horizontal, time);
    }
    seat.MouseRecord(EV_SYN, SYN_REPORT, 0, time);
    return report.serial;
}

void Injector::DropQueue()
{
    m_queue.clear();
    m_done = m_queued;
}

void Injector::Release(Seat& seat, uint32_t time)
{
    while (!m_keys.empty())
    {
        Key(seat, m_keys.back(), false, time);
    }
    if (m_buttons != 0)
    {
        Buttons(seat, 0, time);
        seat.MouseRecord(EV_SYN, SYN_REPORT, 0, time);
    }
}

void Injector::Key(Seat& seat, uint16_t code, bool pressed, uint32_t time)
{
    const auto held = std::find(m_keys.begin(), m_keys.end(), code);
    // A press of a held key would repeat it, and the kernel drops a release of one not held.
    if (pressed == (held != m_keys.end()))
    {
        return;
    }
    if (pressed)
    {
        m_keys.push_back(code);
    }
    else
    {
        m_keys.erase(held);
    }
    seat.KeyEvent(code, pressed ? KeyKind::Press : KeyKind::Release, Modifiers(), time);
}

void Injector::Buttons(Seat& seat, uint32_t buttons, uint32_t time)
{
    for (uint32_t bit = 0; bit < Wire::InjectButtons; ++bit)
    {
        const uint32_t mask = 1U << bit;
        if (((buttons ^ m_buttons) & mask) != 0)
        {
            seat.MouseRecord(EV_KEY, static_cast<uint16_t>(BTN_LEFT + bit),
                             (buttons & mask) != 0 ? 1 : 0, time);
        }
    }
    m_buttons = buttons;
}

// As Keyboard::Modifiers, read after the event changed what is held. No Caps Lock.
uint32_t Injector::Modifiers() const
{
    uint32_t modifiers = 0;
    for (const uint16_t code : m_keys)
    {
        switch (code)
        {
        case KEY_LEFTSHIFT:
        case KEY_RIGHTSHIFT:
            modifiers |= ModShift;
            break;
        case KEY_LEFTCTRL:
        case KEY_RIGHTCTRL:
            modifiers |= ModControl;
            break;
        case KEY_LEFTALT:
        case KEY_RIGHTALT:
            modifiers |= ModAlt;
            break;
        case KEY_LEFTMETA:
        case KEY_RIGHTMETA:
            modifiers |= ModSuper;
            break;
        default:
            break;
        }
    }
    return modifiers;
}

} // namespace FeatherOS::Desktop
