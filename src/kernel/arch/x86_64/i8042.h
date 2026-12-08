#ifndef FEATHEROS_X86_64_I8042_H
#define FEATHEROS_X86_64_I8042_H

#include "synaptics.h"

#include <stdint.h>

namespace FeatherOS::Arch::X86_64::I8042
{

constexpr uint16_t DataPort = 0x60;
constexpr uint16_t CommandPort = 0x64;

constexpr uint8_t StatusOutputFull = 1U << 0;
constexpr uint8_t StatusInputFull = 1U << 1;
constexpr uint8_t StatusAuxiliaryData = 1U << 5;
constexpr uint8_t StatusNoController = 0xFF;

constexpr uint8_t ConfigFirstPortInterrupt = 1U << 0;
constexpr uint8_t ConfigSecondPortInterrupt = 1U << 1;
constexpr uint8_t ConfigFirstPortClockDisabled = 1U << 4;
constexpr uint8_t ConfigSecondPortClockDisabled = 1U << 5;
constexpr uint8_t ConfigTranslation = 1U << 6;

constexpr uint32_t FlushLimit = 64;
constexpr uint32_t PollLimit = 100000;

class Ports
{
public:
    virtual uint8_t Read8(uint16_t port) = 0;
    virtual void Write8(uint16_t port, uint8_t value) = 0;

protected:
    Ports() = default;
    ~Ports() = default;
    Ports(const Ports&) = default;
    Ports& operator=(const Ports&) = default;
};

enum class Status : uint8_t
{
    Ready,
    NoController,
    TimedOut,
};

struct Setup
{
    Status status;
    uint8_t original;
    uint8_t config;
    uint32_t flushed;
};

Setup Configure(Ports& ports);
bool Flush(Ports& ports, uint32_t* flushed);
bool WaitForInputEmpty(Ports& ports);
enum class Mouse : uint8_t
{
    None,
    Plain,
    // A Synaptics touchpad with a second device, a TrackPoint, behind it.
    PassThrough,
};

// After Configure, with IRQ 1 and 12 masked. With touchpad, a Synaptics pad that can is put into
// absolute mode (touchpad->absolute); after any failed command it stays a relative mouse.
Mouse EnableMouse(Ports& ports, Synaptics::Queries* touchpad = nullptr);

// Stops and resets the mouse, if any, before the machine restarts or powers off. Interrupts off;
// every wait is bounded.
void Quiesce(Ports& ports, bool mouse);

struct MouseMotion
{
    int32_t dx;
    // Downwards, as the input events count it.
    int32_t dy;
    uint8_t buttons; // Bits 0 to 2: left, right, middle.
};

// The standard 3-byte PS/2 mouse packet.
class MouseDecoder
{
public:
    // True when byte completes a packet.
    bool Feed(uint8_t byte, MouseMotion* motion);

private:
    uint8_t bytes_[3] = {};
    uint32_t count_ = 0;
};

} // namespace FeatherOS::Arch::X86_64::I8042

#endif
