#include "synaptics.h"

#include "i8042.h"

namespace FeatherOS::Arch::X86_64::Synaptics
{
namespace
{

constexpr uint8_t Magic = 0x47;
constexpr uint8_t CapabilityExtended = 0x80;    // First capability byte.
constexpr uint8_t CapabilityMiddle = 0x04;      // First capability byte.
constexpr uint8_t CapabilityPassThrough = 0x80; // Third capability byte.
constexpr uint8_t CapabilityMultiFinger = 0x02; // Third capability byte.

// A finger is down above the first pressure and up below the second.
constexpr int32_t TouchPressure = 30;
constexpr int32_t ReleasePressure = 25;
constexpr uint32_t PalmWidth = 12;
constexpr uint32_t ResyncMs = 100;
constexpr uint32_t TapMs = 180;
// How long after a tap a second touch still turns it into a drag.
constexpr uint32_t TapDragMs = 200;
// Distances in tenths of a millimetre.
constexpr int32_t TapDistance = 20;
constexpr int32_t ClickDistance = 15;
constexpr int32_t LeftoverFingerDistance = 20;
// More than this between two packets is another finger, not movement.
constexpr int32_t JumpDistance = 200;
constexpr int32_t ScrollNotch = 50;
// The bottom of a clickpad, in percent of its height, whose right half is the right button.
constexpr int32_t ButtonAreaPercent = 18;
// Pointer pixels per millimetre, rising with speed (hundredths of a millimetre per packet).
constexpr int32_t SlowGain = 8;
constexpr int32_t FastGain = 20;
constexpr int32_t SlowSpeed = 40;
constexpr int32_t FastSpeed = 250;
constexpr int32_t GainUnit = 256;

constexpr uint8_t ScrollUndecided = 0;
constexpr uint8_t ScrollVertical = 1;
constexpr uint8_t ScrollHorizontal = 2;

int32_t Absolute(int32_t value)
{
    return value < 0 ? -value : value;
}

// Follows value only once it leaves a band of +-margin, so a resting finger does not tremble.
int32_t Follow(int32_t reference, int32_t value, int32_t margin)
{
    if (value > reference + margin)
    {
        return value - margin;
    }
    return value < reference - margin ? value + margin : reference;
}

int32_t Dimension(uint8_t high, uint8_t low)
{
    return (high << 5) | (low << 1);
}

} // namespace

bool SupportsAbsolute(const Queries& queries)
{
    // The 6-byte format of this decoder came with firmware 4.
    return queries.identity[1] == Magic && (queries.identity[2] & 0x0FU) >= 4 &&
           (queries.capabilities[0] & CapabilityExtended) != 0 &&
           (queries.capabilities[2] & CapabilityMultiFinger) != 0;
}

uint32_t ExtendedQueries(const Queries& queries)
{
    return (queries.capabilities[0] >> 4) & 0x07U;
}

bool HasMaxDimensions(const Queries& queries)
{
    return (queries.continued[0] & 0x02U) != 0;
}

bool HasMinDimensions(const Queries& queries)
{
    return (queries.continued[1] & 0x20U) != 0;
}

Config MakeConfig(const Queries& queries)
{
    Config config;
    config.middle_button = (queries.capabilities[0] & CapabilityMiddle) != 0;
    config.pass_through = (queries.capabilities[2] & CapabilityPassThrough) != 0;
    config.extended_buttons = static_cast<uint8_t>(queries.extended[1] >> 4);
    config.clickpad = (queries.continued[0] & 0x10U) != 0 || (queries.continued[1] & 0x01U) != 0;
    if ((queries.resolution[1] & 0x80U) != 0 && queries.resolution[0] != 0 &&
        queries.resolution[2] != 0)
    {
        config.x_resolution = queries.resolution[0];
        config.y_resolution = queries.resolution[2];
    }
    const uint8_t (&high)[3] = queries.max_dimensions;
    const int32_t x_max = Dimension(high[0], high[1] & 0x0FU);
    const int32_t y_max = Dimension(high[2], high[1] >> 4);
    if (x_max > config.x_min && y_max > config.y_min)
    {
        config.x_max = x_max;
        config.y_max = y_max;
    }
    const uint8_t (&low)[3] = queries.min_dimensions;
    const int32_t x_min = Dimension(low[0], low[1] & 0x0FU);
    const int32_t y_min = Dimension(low[2], low[1] >> 4);
    if (x_min > 0 && y_min > 0 && x_min < config.x_max && y_min < config.y_max)
    {
        config.x_min = x_min;
        config.y_min = y_min;
    }
    return config;
}

void Touchpad::Reset(const Config& config)
{
    *this = Touchpad();
    config_ = config;
}

bool Touchpad::Frame(uint8_t byte, uint32_t time_ms)
{
    if (count_ != 0 && time_ms - last_byte_ms_ > ResyncMs)
    {
        count_ = 0;
    }
    last_byte_ms_ = time_ms;
    bytes_[count_++] = byte;
    // Bytes 0 and 3 have fixed bits. Dropping leading bytes until both fit finds the boundary.
    while (count_ != 0 &&
           ((bytes_[0] & 0xC8U) != 0x80U || (count_ > 3 && (bytes_[3] & 0xC8U) != 0xC0U)))
    {
        --count_;
        for (uint32_t index = 0; index < count_; ++index)
        {
            bytes_[index] = bytes_[index + 1];
        }
    }
    if (count_ < PacketSize)
    {
        return false;
    }
    count_ = 0;
    return true;
}

bool Touchpad::Feed(uint8_t byte, uint32_t time_ms, Output* output)
{
    if (!Frame(byte, time_ms))
    {
        return false;
    }
    *output = {};
    ExpireTap(time_ms);
    // W is 3 in a packet that carries one of the device behind the pad.
    if (config_.pass_through && (bytes_[0] & 0xFCU) == 0x84U && (bytes_[3] & 0xCCU) == 0xC4U)
    {
        GuestPacket(output);
        if (guest_buttons_ != 0 || output->dx != 0 || output->dy != 0)
        {
            DropTapButton(output);
        }
    }
    else
    {
        PadPacket(time_ms, output);
    }
    output->buttons = Buttons();
    return true;
}

bool Touchpad::Tick(uint32_t time_ms, Output* output)
{
    const bool held = tap_held_;
    ExpireTap(time_ms);
    if (held == tap_held_)
    {
        return false;
    }
    *output = {};
    output->buttons = Buttons();
    return true;
}

uint8_t Touchpad::Buttons() const
{
    return static_cast<uint8_t>(pad_buttons_ | guest_buttons_ | (tap_held_ ? LeftButton : 0));
}

void Touchpad::ExpireTap(uint32_t time_ms)
{
    if (fingers_ == 0 && time_ms - held_ms_ >= TapDragMs)
    {
        tap_held_ = false;
    }
}

// Other input ends a tap's button first, unless the finger is already dragging with it.
void Touchpad::DropTapButton(Output* output)
{
    if (tap_held_ && (fingers_ == 0 || may_tap_))
    {
        tap_held_ = false;
        output->release_first = true;
    }
}

void Touchpad::GuestPacket(Output* output)
{
    const uint8_t guest[3] = {bytes_[1], bytes_[4], bytes_[5]};
    // 0xFA is a late acknowledgement from the guest, not movement.
    if ((guest[0] & 0x08U) == 0 || guest[0] == 0xFA)
    {
        return;
    }
    I8042::MouseDecoder decoder;
    I8042::MouseMotion motion{};
    for (const uint8_t byte : guest)
    {
        if (decoder.Feed(byte, &motion))
        {
            guest_buttons_ = motion.buttons;
            output->dx = motion.dx;
            output->dy = motion.dy;
        }
    }
}

uint8_t Touchpad::TakeExtendedButtons()
{
    // Extended buttons (a TrackPoint's, on some machines) take over the low bits of X and Y.
    if (config_.extended_buttons == 0 || ((bytes_[0] ^ bytes_[3]) & 0x02U) == 0)
    {
        return 0;
    }
    const uint32_t bits = (config_.extended_buttons + 1U) / 2U;
    const uint32_t mask = (1U << (bits < 8 ? bits : 8)) - 1U;
    uint8_t buttons = 0;
    // Even buttons come in byte 4, odd ones in byte 5.
    if ((bytes_[4] & mask & 0x01U) != 0)
    {
        buttons |= LeftButton;
    }
    if ((bytes_[5] & mask & 0x01U) != 0)
    {
        buttons |= RightButton;
    }
    if ((bytes_[4] & mask & 0x02U) != 0)
    {
        buttons |= MiddleButton;
    }
    bytes_[4] = static_cast<uint8_t>(bytes_[4] & ~mask);
    bytes_[5] = static_cast<uint8_t>(bytes_[5] & ~mask);
    return buttons;
}

void Touchpad::UpdateButtons()
{
    const uint8_t extended = TakeExtendedButtons();
    const bool toggled = ((bytes_[0] ^ bytes_[3]) & 0x01U) != 0;
    uint8_t buttons = 0;
    if (config_.clickpad)
    {
        // The pad's one button; PlaceClick makes it the right one.
        if (!toggled)
        {
            click_button_ = 0;
        }
        else if (click_button_ == 0)
        {
            click_button_ = LeftButton;
        }
        buttons = click_button_;
    }
    else
    {
        buttons = bytes_[0] & (LeftButton | RightButton);
        if (config_.middle_button && toggled)
        {
            buttons |= MiddleButton;
        }
    }
    pad_buttons_ = static_cast<uint8_t>(buttons | extended);
    extended_buttons_ = extended;
}

// The fingers on a clickpad and where they are when it goes down decide the button.
void Touchpad::PlaceClick(bool touching, uint32_t fingers, Position position)
{
    const Position at = touching ? position : last_;
    const int32_t area_top =
        config_.y_min + (config_.y_max - config_.y_min) * ButtonAreaPercent / 100;
    const bool bottom_right = (touching || fingers_ != 0) && at.y < area_top &&
                              at.x > (config_.x_min + config_.x_max) / 2;
    if (bottom_right || (touching ? fingers : fingers_) == 2)
    {
        click_button_ = RightButton;
        pad_buttons_ = static_cast<uint8_t>(RightButton | extended_buttons_);
    }
    if (touching)
    {
        Lock(position, ClickDistance);
    }
}

Touchpad::Position Touchpad::ReadPosition() const
{
    Position position;
    position.x = ((bytes_[3] & 0x10) << 8) | ((bytes_[1] & 0x0F) << 8) | bytes_[4];
    position.y = ((bytes_[3] & 0x20) << 7) | ((bytes_[1] & 0xF0) << 4) | bytes_[5];
    // 13-bit coordinates; the top of the range stands for small negative values.
    position.x = position.x > 8176 ? position.x - 8192 : position.x;
    position.y = position.y > 8176 ? position.y - 8192 : position.y;
    return position;
}

bool Touchpad::Further(Position from, Position to, int32_t tenths_of_mm) const
{
    return Absolute(to.x - from.x) * 10 > tenths_of_mm * config_.x_resolution ||
           Absolute(to.y - from.y) * 10 > tenths_of_mm * config_.y_resolution;
}

void Touchpad::Lock(Position anchor, int32_t tenths_of_mm)
{
    anchor_ = anchor;
    lock_distance_ = tenths_of_mm;
}

void Touchpad::PadPacket(uint32_t time_ms, Output* output)
{
    const uint32_t width =
        ((bytes_[0] & 0x30U) >> 2) | ((bytes_[0] & 0x04U) >> 1) | ((bytes_[3] & 0x04U) >> 2);
    // Extended W packets, which no mode asked for here sends.
    if (width == 2)
    {
        return;
    }
    const int32_t pressure = bytes_[2];
    const bool touching = fingers_ != 0 ? pressure >= ReleasePressure : pressure > TouchPressure;
    // W 0 is two fingers, 1 three or more, 4 and up the width of one.
    const uint32_t fingers = !touching ? 0 : width == 0 ? 2 : width == 1 ? 3 : 1;
    const bool had_click = click_button_ != 0;
    // Cuts the extended buttons out of X and Y, so it comes before the position is read.
    UpdateButtons();
    const Position position = ReadPosition();
    if (click_button_ != 0 && !had_click)
    {
        PlaceClick(touching, fingers, position);
    }
    if (pad_buttons_ != 0)
    {
        DropTapButton(output);
        may_tap_ = false;
    }

    if (fingers == 0)
    {
        EndTouch(time_ms, output);
        return;
    }
    last_ = position;
    TrackTap(fingers, width, time_ms, position);
    if (fingers != fingers_)
    {
        // The reported position may now be another finger's: take it as the new reference.
        if (fingers == 1 && fingers_ > 1)
        {
            Lock(position, LeftoverFingerDistance);
        }
        fingers_ = fingers;
        settle_ = 1;
        reference_ = position;
        scroll_rest_ = {};
        scroll_axis_ = ScrollUndecided;
        return;
    }
    if (settle_ != 0 || Further(reference_, position, JumpDistance))
    {
        settle_ = 0;
        reference_ = position;
        return;
    }
    const Position next = {Follow(reference_.x, position.x, config_.x_resolution / 12),
                           Follow(reference_.y, position.y, config_.y_resolution / 12)};
    const Position delta = {next.x - reference_.x, reference_.y - next.y};
    reference_ = next;
    if (fingers == 2 && pad_buttons_ == 0)
    {
        Scroll(delta, output);
    }
    else if ((fingers == 1 && !palm_) || pad_buttons_ != 0)
    {
        if (lock_distance_ != 0)
        {
            if (!Further(anchor_, position, lock_distance_))
            {
                return;
            }
            lock_distance_ = 0;
        }
        Move(delta, output);
    }
}

// Called before fingers_ takes the new count.
void Touchpad::TrackTap(uint32_t fingers, uint32_t width, uint32_t time_ms, Position position)
{
    if (fingers_ == 0)
    {
        start_ = position;
        start_ms_ = time_ms;
        most_fingers_ = 0;
        rebase_ = false;
        may_tap_ = pad_buttons_ == 0;
        palm_ = fingers == 1 && width >= PalmWidth;
        tap_held_ = tap_held_ && !palm_;
        pointer_rest_ = {};
        if (pad_buttons_ == 0)
        {
            // A second tap must not drag by a few pixels.
            Lock(position, tap_held_ ? TapDistance : 0);
        }
    }
    most_fingers_ = fingers > most_fingers_ ? fingers : most_fingers_;
    tap_held_ = tap_held_ && fingers == 1;
    // After a change of count the position may be another finger's, so it is no movement.
    if (fingers_ != 0 && fingers != fingers_)
    {
        rebase_ = true;
    }
    else if (rebase_)
    {
        start_ = position;
        rebase_ = false;
    }
    else if (Further(start_, position, TapDistance))
    {
        may_tap_ = false;
    }
    if (fingers > 2)
    {
        may_tap_ = false;
    }
}

void Touchpad::EndTouch(uint32_t time_ms, Output* output)
{
    if (fingers_ == 0)
    {
        return;
    }
    const bool tap = may_tap_ && !palm_ && guest_buttons_ == 0 && time_ms - start_ms_ <= TapMs;
    const bool second = tap_held_;
    tap_held_ = tap && most_fingers_ == 1 && !second;
    held_ms_ = time_ms;
    if (tap && most_fingers_ == 2)
    {
        output->click = RightButton;
    }
    else if (tap && second)
    {
        output->click = LeftButton;
    }
    fingers_ = 0;
    may_tap_ = false;
}

void Touchpad::Move(Position delta, Output* output)
{
    const int32_t x_speed = Absolute(delta.x) * 100 / config_.x_resolution;
    const int32_t y_speed = Absolute(delta.y) * 100 / config_.y_resolution;
    int32_t speed = x_speed > y_speed ? x_speed : y_speed;
    speed = speed < SlowSpeed ? SlowSpeed : speed > FastSpeed ? FastSpeed : speed;
    const int32_t gain = SlowGain * GainUnit + (speed - SlowSpeed) * (FastGain - SlowGain) *
                                                   GainUnit / (FastSpeed - SlowSpeed);
    pointer_rest_.x += delta.x * gain;
    pointer_rest_.y += delta.y * gain;
    output->dx = pointer_rest_.x / (GainUnit * config_.x_resolution);
    output->dy = pointer_rest_.y / (GainUnit * config_.y_resolution);
    pointer_rest_.x -= output->dx * GainUnit * config_.x_resolution;
    pointer_rest_.y -= output->dy * GainUnit * config_.y_resolution;
}

// As a mouse wheel: fingers up or right count up or right. The desktop applies the user's
// direction.
void Touchpad::Scroll(Position delta, Output* output)
{
    const int32_t x_notch = ScrollNotch * config_.x_resolution / 10;
    const int32_t y_notch = ScrollNotch * config_.y_resolution / 10;
    // Turning round starts afresh, or the first notch back would be late.
    const bool turned_x =
        (delta.x < 0 && scroll_rest_.x > 0) || (delta.x > 0 && scroll_rest_.x < 0);
    const bool turned_y =
        (delta.y < 0 && scroll_rest_.y > 0) || (delta.y > 0 && scroll_rest_.y < 0);
    scroll_rest_.x = (turned_x ? 0 : scroll_rest_.x) + delta.x;
    scroll_rest_.y = (turned_y ? 0 : scroll_rest_.y) + delta.y;
    if (scroll_axis_ == ScrollUndecided)
    {
        if (Absolute(scroll_rest_.x) < x_notch && Absolute(scroll_rest_.y) < y_notch)
        {
            return;
        }
        scroll_axis_ = Absolute(scroll_rest_.x) * y_notch > Absolute(scroll_rest_.y) * x_notch
                           ? ScrollHorizontal
                           : ScrollVertical;
    }
    if (scroll_axis_ == ScrollVertical)
    {
        const int32_t notches = scroll_rest_.y / y_notch;
        scroll_rest_.y -= notches * y_notch;
        output->wheel = -notches;
        scroll_rest_.x = 0;
    }
    else
    {
        const int32_t notches = scroll_rest_.x / x_notch;
        scroll_rest_.x -= notches * x_notch;
        scroll_rest_.y = 0;
        output->pan = notches;
    }
}

} // namespace FeatherOS::Arch::X86_64::Synaptics
