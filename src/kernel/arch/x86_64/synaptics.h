#ifndef FEATHEROS_X86_64_SYNAPTICS_H
#define FEATHEROS_X86_64_SYNAPTICS_H

#include <stdint.h>

// Synaptics PS/2 touchpads in absolute mode with W mode: 6-byte packets to pointer, scroll, tap
// and button events. No port access.
namespace FeatherOS::Arch::X86_64::Synaptics
{

constexpr uint32_t PacketSize = 6;

// Bits of Output::buttons, in the order of the PS/2 mouse packet.
constexpr uint8_t LeftButton = 1U << 0;
constexpr uint8_t RightButton = 1U << 1;
constexpr uint8_t MiddleButton = 1U << 2;

// The 3-byte answers to the information queries, zero where one was not asked.
struct Queries
{
    // Set once the pad has taken the absolute mode.
    bool absolute = false;
    uint8_t identity[3] = {};
    uint8_t capabilities[3] = {};
    uint8_t resolution[3] = {};
    uint8_t extended[3] = {};       // Query 0x09.
    uint8_t continued[3] = {};      // Query 0x0C.
    uint8_t max_dimensions[3] = {}; // Query 0x0D.
    uint8_t min_dimensions[3] = {}; // Query 0x0F.
};

struct Config
{
    // Device units, y upwards. The defaults are the interface guide's typical area.
    int32_t x_min = 1472;
    int32_t x_max = 5472;
    int32_t y_min = 1408;
    int32_t y_max = 4448;
    // Units per millimetre.
    int32_t x_resolution = 40;
    int32_t y_resolution = 40;
    bool clickpad = false;
    bool middle_button = false;
    bool pass_through = false;
    uint8_t extended_buttons = 0;
};

// Whether identity and capabilities promise 6-byte packets, W mode and finger counting.
bool SupportsAbsolute(const Queries& queries);
// How many extended capability queries the pad answers, counted from 0x09.
uint32_t ExtendedQueries(const Queries& queries);
bool HasMaxDimensions(const Queries& queries);
bool HasMinDimensions(const Queries& queries);
Config MakeConfig(const Queries& queries);

struct Output
{
    int32_t dx;
    int32_t dy; // Downwards.
    int32_t wheel;
    int32_t pan;
    uint8_t buttons;
    // Buttons to press and release after buttons has been applied.
    uint8_t click;
    // The left button of a tap goes up before anything else here is applied.
    bool release_first;
};

class Touchpad
{
public:
    void Reset(const Config& config);
    // True when byte completes a valid packet; output then holds what it changed.
    bool Feed(uint8_t byte, uint32_t time_ms, Output* output);
    // A tap holds the left button for a while, and the pad need not send anything meanwhile: call
    // this on every tick. True when output holds a change of buttons.
    bool Tick(uint32_t time_ms, Output* output);

private:
    struct Position
    {
        int32_t x = 0;
        int32_t y = 0;
    };

    bool Frame(uint8_t byte, uint32_t time_ms);
    void GuestPacket(Output* output);
    void PadPacket(uint32_t time_ms, Output* output);
    uint8_t TakeExtendedButtons();
    void UpdateButtons();
    void PlaceClick(bool touching, uint32_t fingers, Position position);
    void TrackTap(uint32_t fingers, uint32_t width, uint32_t time_ms, Position position);
    void EndTouch(uint32_t time_ms, Output* output);
    void ExpireTap(uint32_t time_ms);
    void DropTapButton(Output* output);
    uint8_t Buttons() const;
    Position ReadPosition() const;
    void Move(Position delta, Output* output);
    void Scroll(Position delta, Output* output);
    bool Further(Position from, Position to, int32_t tenths_of_mm) const;
    void Lock(Position anchor, int32_t tenths_of_mm);

    Config config_;
    uint8_t bytes_[PacketSize] = {};
    uint32_t count_ = 0;
    uint32_t last_byte_ms_ = 0;

    uint8_t pad_buttons_ = 0;
    uint8_t guest_buttons_ = 0;
    uint8_t click_button_ = 0;
    uint8_t extended_buttons_ = 0;

    uint32_t fingers_ = 0;
    uint32_t settle_ = 0;
    Position reference_;
    Position last_;
    // The pointer holds still until the finger is lock_distance_ away from anchor_.
    Position anchor_;
    int32_t lock_distance_ = 0;
    Position start_;
    uint32_t start_ms_ = 0;
    bool may_tap_ = false;
    bool palm_ = false;
    uint32_t most_fingers_ = 0;
    // The finger count changed, so start_ is to be taken again.
    bool rebase_ = false;
    // The left button of a tap, still down: a touch before it is let go drags with it.
    bool tap_held_ = false;
    uint32_t held_ms_ = 0;
    // Parts of a pixel and of a wheel notch not yet reported.
    Position pointer_rest_;
    Position scroll_rest_;
    uint8_t scroll_axis_ = 0;
};

} // namespace FeatherOS::Arch::X86_64::Synaptics

#endif
