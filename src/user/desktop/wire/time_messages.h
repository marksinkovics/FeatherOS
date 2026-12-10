#ifndef FEATHEROS_USER_DESKTOP_WIRE_TIME_MESSAGES_H
#define FEATHEROS_USER_DESKTOP_WIRE_TIME_MESSAGES_H

#include <stddef.h>
#include <stdint.h>

// Compositor time (docs/design/compositor-time.md section 3). Included by messages.h after Opcode
// and the constants it uses, and by nothing else. Test builds only: a production compositor
// refuses Wait and Advance and never sends Time.

namespace FeatherOS::Desktop::Wire
{

constexpr uint32_t NoWake = 0xFFFFFFFF; // wake_low and wake_high both
constexpr uint32_t MaxAdvanceMs = 60000;

// Advanced::status
constexpr uint32_t AdvanceDone = 1;
constexpr uint32_t AdvanceStalled = 2;
constexpr uint32_t AdvanceBusy = 3;
constexpr uint32_t AdvanceSteps = 4;
// Advanced::flags
constexpr uint32_t AdvancedWorked = 1;
constexpr uint32_t AdvancedFrameOwed = 2;
constexpr uint32_t AdvancedTransition = 4;

// "I am about to block": the program's ack and its next deadline. Object 0.
struct Wait
{
    static constexpr Opcode Op = Opcode::Wait;
    uint32_t received; // events decoded on this connection so far, mod 2^32 (Time included)
    uint32_t wake_low; // the earliest deadline in compositor ms; NoWake in both for none
    uint32_t wake_high;
};
static_assert(sizeof(Wait) == 12 && offsetof(Wait, received) == 0 &&
              offsetof(Wait, wake_low) == 4 && offsetof(Wait, wake_high) == 8);

// From the Tester (object 0). 0 ms settles only, and takes the hold.
struct Advance
{
    static constexpr Opcode Op = Opcode::Advance;
    uint32_t serial;
    uint32_t milliseconds; // 0 to MaxAdvanceMs
};
static_assert(sizeof(Advance) == 8 && offsetof(Advance, serial) == 0 &&
              offsetof(Advance, milliseconds) == 4);

struct Time // object 0
{
    static constexpr Opcode Op = Opcode::Time;
    uint32_t now_low;
    uint32_t now_high;
};
static_assert(sizeof(Time) == 8 && offsetof(Time, now_low) == 0 && offsetof(Time, now_high) == 4);

// To the Tester (object 0).
struct Advanced
{
    static constexpr Opcode Op = Opcode::Advanced;
    uint32_t serial;
    uint32_t status; // AdvanceDone to AdvanceSteps
    uint32_t flags;  // AdvancedWorked | AdvancedFrameOwed | AdvancedTransition
    uint32_t now_low;
    uint32_t now_high;
    char app_id[AppIdLength]; // the stalling client's, empty otherwise
};
static_assert(sizeof(Advanced) == 84 && offsetof(Advanced, serial) == 0 &&
              offsetof(Advanced, status) == 4 && offsetof(Advanced, flags) == 8 &&
              offsetof(Advanced, now_low) == 12 && offsetof(Advanced, now_high) == 16 &&
              offsetof(Advanced, app_id) == 20);

bool ValidAdvanceStatus(uint32_t status);
bool ValidWait(const Wait& wait);
bool ValidAdvance(const Advance& advance);
bool ValidAdvanced(const Advanced& advanced);

} // namespace FeatherOS::Desktop::Wire

#endif
