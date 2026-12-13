#include "user/desktop/compositor/seat.h"

#include "libc/include/featheros/input.h"

#include <algorithm>

namespace FeatherOS::Desktop
{

namespace
{

constexpr int32_t MaxSide = 16384;
constexpr int64_t AbsoluteRange = 32767;
constexpr uint32_t FirstButton = BTN_LEFT;

// The modifiers and the lock keys do not repeat.
bool Repeats(uint16_t code)
{
    switch (code)
    {
    case 29:
    case 42:
    case 54:
    case 56:
    case 58:
    case 69:
    case 70:
    case 97:
    case 100:
    case 125:
    case 126:
        return false;
    default:
        return true;
    }
}

int32_t ClampSide(int32_t side)
{
    return side < 0 ? 0 : (side > MaxSide ? MaxSide : side);
}

int32_t ClampToSide(int64_t value, int32_t side)
{
    if (side <= 0)
    {
        return 0;
    }
    return static_cast<int32_t>(value < 0 ? 0 : (value > side - 1 ? side - 1 : value));
}

int32_t ClampNotches(int64_t value)
{
    return static_cast<int32_t>(value < INT32_MIN ? INT32_MIN
                                                  : (value > INT32_MAX ? INT32_MAX : value));
}

} // namespace

// 0 and 32767 are the edges.
int32_t MapAbsolute(int32_t value, int32_t side)
{
    if (side <= 1)
    {
        return 0;
    }
    const int64_t clamped = value < 0 ? 0 : (value > AbsoluteRange ? AbsoluteRange : value);
    return static_cast<int32_t>((clamped * (side - 1) + 16383) / AbsoluteRange);
}

Seat::Seat(SeatHost* host, bool ctrl_alt_super) : m_host(host), m_ctrl_alt_super(ctrl_alt_super) {}

int32_t Seat::ClampX(int64_t x) const
{
    return ClampToSide(x, m_width);
}

int32_t Seat::ClampY(int64_t y) const
{
    return ClampToSide(y, m_height);
}

void Seat::SetOutput(int32_t width, int32_t height)
{
    const bool first = m_width == 0 && m_height == 0;
    m_width = ClampSide(width);
    m_height = ClampSide(height);
    if (first)
    {
        m_x = ClampX(m_width / 2);
        m_y = ClampY(m_height / 2);
        return;
    }
    MovePointer(ClampX(m_x), ClampY(m_y), m_time);
}

bool Seat::SuperHeld() const
{
    return (m_modifiers & ModSuper) != 0 ||
           (m_ctrl_alt_super && (m_modifiers & ModControl) != 0 && (m_modifiers & ModAlt) != 0);
}

bool Seat::Local(SurfaceId surface, int32_t* x, int32_t* y)
{
    int32_t origin_x = 0;
    int32_t origin_y = 0;
    if (!m_host->SurfaceOrigin(surface, &origin_x, &origin_y))
    {
        return false;
    }
    *x = static_cast<int32_t>(static_cast<int64_t>(m_x) - origin_x);
    *y = static_cast<int32_t>(static_cast<int64_t>(m_y) - origin_y);
    return true;
}

bool Seat::Retarget()
{
    if (!m_seen)
    {
        return false;
    }
    SurfaceId target = m_host->SurfaceAt(m_x, m_y);
    int32_t local_x = 0;
    int32_t local_y = 0;
    if (target != 0 && !Local(target, &local_x, &local_y))
    {
        target = 0;
    }
    if (target == m_over)
    {
        if (target == 0 && !m_capture)
        {
            m_host->Hover(m_x, m_y);
        }
        return false;
    }
    if (m_over != 0)
    {
        m_host->PointerLeave(m_over);
    }
    m_over = target;
    if (target != 0)
    {
        m_host->PointerEnter(target, local_x, local_y);
    }
    else if (!m_capture)
    {
        m_host->Hover(m_x, m_y);
    }
    return true;
}

void Seat::MovePointer(int32_t x, int32_t y, uint32_t time_ms)
{
    if (x == m_x && y == m_y)
    {
        return;
    }
    m_x = x;
    m_y = y;
    if (m_grab)
    {
        m_host->GrabMotion(x, y, time_ms);
        return;
    }
    const bool entered = !m_capture && Retarget();
    if (m_over == 0 || entered || m_swallow)
    {
        return;
    }
    int32_t local_x = 0;
    int32_t local_y = 0;
    if (!Local(m_over, &local_x, &local_y))
    {
        SurfaceRemoved(m_over);
        return;
    }
    m_host->PointerMotion(m_over, local_x, local_y, time_ms);
}

void Seat::EndGrab(bool cancelled, uint32_t time_ms)
{
    m_grab = false;
    m_host->GrabEnd(cancelled, time_ms);
}

void Seat::ApplyButton(uint32_t index, bool pressed, uint32_t time_ms)
{
    const uint32_t bit = 1U << index;
    const uint32_t code = FirstButton + index;
    if (pressed)
    {
        if ((m_buttons & bit) != 0)
        {
            return;
        }
        if (!m_capture)
        {
            Retarget();
        }
        m_buttons |= bit;
        if (!m_capture)
        {
            m_capture = true;
            const PressResult result = m_host->Press(m_x, m_y, code, m_modifiers, time_ms);
            if (result.set_focus)
            {
                SetFocus(result.focus);
            }
            if (result.action != PressAction::Deliver)
            {
                m_swallow = true;
                if (result.action == PressAction::Grab)
                {
                    m_grab = true;
                    m_grab_button = index;
                }
                return;
            }
        }
        if (m_swallow || m_over == 0)
        {
            return;
        }
        m_sent |= bit;
        m_host->PointerButton(m_over, code, true, time_ms, m_modifiers);
        return;
    }
    if ((m_buttons & bit) == 0)
    {
        return;
    }
    m_buttons &= ~bit;
    if ((m_sent & bit) != 0)
    {
        m_sent &= ~bit;
        m_host->PointerButton(m_over, code, false, time_ms, m_modifiers);
    }
    if (m_grab && index == m_grab_button)
    {
        EndGrab(false, time_ms);
    }
    if (m_buttons == 0)
    {
        m_capture = false;
        m_swallow = false;
        Retarget();
    }
}

void Seat::SetNaturalScroll(bool natural)
{
    m_natural_scroll = natural;
}

void Seat::SetSwapButtons(bool swapped)
{
    m_swap_wanted = swapped;
}

void Seat::SetPointerSpeed(uint32_t percent)
{
    m_speed = percent == 0 ? 100 : percent;
    m_rest_x = 0;
    m_rest_y = 0;
}

void Seat::SetKeyRepeat(uint32_t delay_ms, uint32_t rate)
{
    m_repeat_delay = delay_ms;
    m_repeat_rate = rate == 0 ? 1 : rate;
    m_repeat_code = 0;
    m_repeat_arm = false;
    m_repeat_next = -1;
}

int64_t Seat::NextRepeat() const
{
    if (m_repeat_code == 0)
    {
        return -1;
    }
    return m_repeat_arm ? 0 : m_repeat_next;
}

void Seat::Tick(int64_t now_ms)
{
    if (m_repeat_code == 0)
    {
        return;
    }
    bool held = false;
    for (uint32_t index = 0; index < m_key_count; ++index)
    {
        held = held || (m_keys[index].code == m_repeat_code && !m_keys[index].taken);
    }
    if (!held || m_hidden || m_focus == 0)
    {
        m_repeat_code = 0;
        return;
    }
    if (m_repeat_arm)
    {
        m_repeat_arm = false;
        m_repeat_next = now_ms + m_repeat_delay;
        return;
    }
    if (now_ms >= m_repeat_next)
    {
        m_host->Key(m_focus, m_repeat_code, KeyKind::Repeat, m_modifiers,
                    static_cast<uint32_t>(now_ms));
        const int64_t interval = 1000 / m_repeat_rate;
        m_repeat_next = std::max(m_repeat_next + interval, now_ms + 1);
    }
}

void Seat::ClearPending()
{
    m_rel_x = 0;
    m_rel_y = 0;
    m_wheel_horizontal = 0;
    m_wheel_vertical = 0;
    m_has_abs_x = false;
    m_has_abs_y = false;
    m_change_count = 0;
}

void Seat::FlushReport(uint32_t time_ms)
{
    const bool any = m_rel_x != 0 || m_rel_y != 0 || m_wheel_horizontal != 0 ||
                     m_wheel_vertical != 0 || m_has_abs_x || m_has_abs_y || m_change_count != 0;
    if (!any)
    {
        return;
    }
    m_seen = true;
    int64_t x = m_x;
    int64_t y = m_y;
    if (m_has_abs_x)
    {
        x = MapAbsolute(m_abs_x, m_width);
    }
    if (m_has_abs_y)
    {
        y = MapAbsolute(m_abs_y, m_height);
    }
    m_rest_x += m_rel_x * m_speed;
    m_rest_y += m_rel_y * m_speed;
    x += m_rest_x / 100;
    y += m_rest_y / 100;
    m_rest_x %= 100;
    m_rest_y %= 100;
    ButtonChange changes[MaxChanges];
    const uint32_t change_count = m_change_count;
    for (uint32_t index = 0; index < change_count; ++index)
    {
        changes[index] = m_changes[index];
    }
    const int64_t direction = m_natural_scroll ? -1 : 1;
    const int32_t horizontal = ClampNotches(direction * m_wheel_horizontal);
    const int32_t vertical = ClampNotches(direction * m_wheel_vertical);
    ClearPending();

    MovePointer(ClampX(x), ClampY(y), time_ms);
    if (m_over == 0 && !m_capture)
    {
        Retarget();
    }
    for (uint32_t index = 0; index < change_count; ++index)
    {
        ApplyButton(changes[index].index, changes[index].pressed, time_ms);
    }
    if ((horizontal != 0 || vertical != 0) && !m_swallow)
    {
        if (m_over != 0)
        {
            m_host->PointerScroll(m_over, horizontal, vertical, time_ms);
        }
        else if (!m_capture)
        {
            m_host->Wheel(m_x, m_y, horizontal, vertical, time_ms);
        }
    }
}

void Seat::MouseRecord(uint16_t type, uint16_t code, int32_t value, uint32_t time_ms)
{
    if (m_hidden)
    {
        return;
    }
    m_time = time_ms;
    switch (type)
    {
    case EV_REL:
        if (code == REL_X)
        {
            m_rel_x += value;
        }
        else if (code == REL_Y)
        {
            m_rel_y += value;
        }
        else if (code == REL_WHEEL)
        {
            m_wheel_vertical += value;
        }
        else if (code == REL_HWHEEL)
        {
            m_wheel_horizontal += value;
        }
        break;
    case EV_ABS:
        if (code == ABS_X)
        {
            m_abs_x = value;
            m_has_abs_x = true;
        }
        else if (code == ABS_Y)
        {
            m_abs_y = value;
            m_has_abs_y = true;
        }
        break;
    case EV_KEY:
        if (code >= FirstButton && code < FirstButton + ButtonCount && (value == 0 || value == 1))
        {
            if (m_change_count == MaxChanges)
            {
                FlushReport(time_ms);
            }
            // A change while a button is down would leave its release on the other button.
            if (m_buttons == 0 && m_change_count == 0)
            {
                m_swapped = m_swap_wanted;
            }
            auto index = static_cast<uint8_t>(code - FirstButton);
            if (m_swapped && index <= BTN_RIGHT - FirstButton)
            {
                index ^= 1U;
            }
            m_changes[m_change_count++] = {index, value == 1};
        }
        break;
    case EV_SYN:
        if (code == SYN_REPORT)
        {
            FlushReport(time_ms);
        }
        else if (code == SYN_DROPPED)
        {
            LostInput(time_ms);
        }
        break;
    default:
        break;
    }
}

void Seat::KeyEvent(uint16_t code, KeyKind kind, uint32_t modifiers, uint32_t time_ms)
{
    if (m_hidden)
    {
        return;
    }
    m_time = time_ms;
    m_modifiers = modifiers;
    m_host->ModifiersChanged(modifiers, SuperHeld());
    uint32_t slot = m_key_count;
    for (uint32_t index = 0; index < m_key_count; ++index)
    {
        if (m_keys[index].code == code)
        {
            slot = index;
            break;
        }
    }
    const bool held = slot < m_key_count;
    const bool own_repeat = m_repeat_delay != 0;
    if (own_repeat && kind == KeyKind::Repeat)
    {
        return;
    }
    if (held && m_keys[slot].taken)
    {
        m_host->TakeKey(code, kind, modifiers, time_ms);
        if (kind == KeyKind::Release)
        {
            m_keys[slot] = m_keys[--m_key_count];
        }
        return;
    }
    switch (kind)
    {
    case KeyKind::Press:
        if (held)
        {
            if (!own_repeat)
            {
                m_host->Key(m_focus, code, KeyKind::Repeat, modifiers, time_ms);
            }
        }
        else if (m_host->TakeKey(code, kind, modifiers, time_ms))
        {
            if (m_key_count < MaxKeys)
            {
                m_keys[m_key_count++] = {code, true};
            }
        }
        else if (m_focus != 0 && m_key_count < MaxKeys)
        {
            m_keys[m_key_count++] = {code, false};
            m_host->Key(m_focus, code, KeyKind::Press, modifiers, time_ms);
            if (own_repeat && Repeats(code))
            {
                m_repeat_code = code;
                m_repeat_arm = true;
            }
        }
        break;
    case KeyKind::Repeat:
        if (held)
        {
            m_host->Key(m_focus, code, KeyKind::Repeat, modifiers, time_ms);
        }
        break;
    case KeyKind::Release:
        if (held)
        {
            m_keys[slot] = m_keys[--m_key_count];
            if (code == m_repeat_code)
            {
                m_repeat_code = 0;
            }
            m_host->Key(m_focus, code, KeyKind::Release, modifiers, time_ms);
        }
        break;
    }
}

void Seat::DropClientKeys()
{
    uint32_t kept = 0;
    for (uint32_t index = 0; index < m_key_count; ++index)
    {
        if (m_keys[index].taken)
        {
            m_keys[kept++] = m_keys[index];
        }
    }
    m_key_count = kept;
}

void Seat::ReleaseHeld(uint32_t time_ms)
{
    m_host->InputReset();
    const bool had_modifiers = m_modifiers != 0;
    m_modifiers = 0;
    if (had_modifiers)
    {
        m_host->ModifiersChanged(0, false);
    }
    if (m_grab)
    {
        EndGrab(true, time_ms);
    }
    for (uint32_t index = 0; index < ButtonCount; ++index)
    {
        if ((m_sent & (1U << index)) != 0)
        {
            m_host->PointerButton(m_over, FirstButton + index, false, time_ms, 0);
        }
    }
    m_sent = 0;
    m_buttons = 0;
    m_capture = false;
    m_swallow = false;
    HeldKey keys[MaxKeys];
    const uint32_t key_count = m_key_count;
    for (uint32_t index = 0; index < key_count; ++index)
    {
        keys[index] = m_keys[index];
    }
    m_key_count = 0;
    for (uint32_t index = 0; index < key_count; ++index)
    {
        if (!keys[index].taken)
        {
            m_host->Key(m_focus, keys[index].code, KeyKind::Release, 0, time_ms);
        }
    }
}

void Seat::Hidden(uint32_t time_ms)
{
    if (m_hidden)
    {
        return;
    }
    m_time = time_ms;
    ReleaseHeld(time_ms);
    ClearPending();
    m_hidden = true;
}

void Seat::Shown()
{
    if (!m_hidden)
    {
        return;
    }
    m_hidden = false;
    Retarget();
}

void Seat::LostInput(uint32_t time_ms)
{
    m_time = time_ms;
    ReleaseHeld(time_ms);
    ClearPending();
    if (!m_hidden)
    {
        Retarget();
    }
}

void Seat::Refresh()
{
    if (!m_capture)
    {
        Retarget();
    }
}

void Seat::SurfaceRemoved(SurfaceId surface)
{
    if (surface == 0)
    {
        return;
    }
    if (m_focus == surface)
    {
        m_focus = 0;
        DropClientKeys();
    }
    if (m_over == surface)
    {
        m_over = 0;
        m_sent = 0;
        if (!m_grab && !m_swallow)
        {
            m_capture = false;
            Retarget();
        }
    }
}

void Seat::CancelGrab(uint32_t time_ms)
{
    if (!m_grab)
    {
        return;
    }
    m_time = time_ms;
    EndGrab(true, time_ms);
}

SurfaceId Seat::PressSurface(uint32_t button) const
{
    const uint32_t index = button - FirstButton;
    return index < ButtonCount && !m_swallow && (m_sent & (1U << index)) != 0 ? m_over : 0;
}

bool Seat::TakeGrab(SurfaceId surface, uint32_t button, uint32_t time_ms)
{
    if (surface == 0 || PressSurface(button) != surface)
    {
        return false;
    }
    m_time = time_ms;
    m_swallow = true;
    m_grab = true;
    m_grab_button = button - FirstButton;
    m_sent = 0;
    m_over = 0;
    m_host->PointerLeave(surface);
    return true;
}

void Seat::SetFocus(SurfaceId surface)
{
    if (surface == m_focus)
    {
        return;
    }
    if (m_focus != 0)
    {
        const SurfaceId left = m_focus;
        DropClientKeys();
        m_focus = 0;
        m_host->KeyLeave(left);
    }
    m_focus = surface;
    if (surface != 0)
    {
        m_host->KeyEnter(surface, m_modifiers);
    }
}

int32_t Seat::X() const
{
    return m_x;
}

int32_t Seat::Y() const
{
    return m_y;
}

bool Seat::PointerSeen() const
{
    return m_seen;
}

SurfaceId Seat::Over() const
{
    return m_over;
}

SurfaceId Seat::Focus() const
{
    return m_focus;
}

uint32_t Seat::Modifiers() const
{
    return m_modifiers;
}

bool Seat::IsHidden() const
{
    return m_hidden;
}

bool Seat::IsGrabbing() const
{
    return m_grab;
}

uint32_t Seat::ButtonsDown() const
{
    return m_buttons;
}

} // namespace FeatherOS::Desktop
