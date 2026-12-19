#ifndef FEATHEROS_USER_DESKTOP_WIRE_DISPLAY_MESSAGES_H
#define FEATHEROS_USER_DESKTOP_WIRE_DISPLAY_MESSAGES_H

#include <stddef.h>
#include <stdint.h>

// The display's resolution (docs/plans/a4-resolution-menu.md). Included by messages.h after Opcode
// and the constants it uses, and by nothing else. The requests are the Settings role's; the
// compositor alone talks to the display. ModesGet has no body.

namespace FeatherOS::Desktop::Wire
{

constexpr uint32_t MaxModes = 16;
// A mode applied for a trial is kept only if the asker says so within this time.
constexpr int64_t ModeConfirmMs = 15000;
constexpr uint32_t MaxModeSide = 16384;

// Modes::flags
constexpr uint32_t ModesChangeable = 1;
// A trial is waiting for its answer.
constexpr uint32_t ModesTrial = 2;

// ModeResult::status
constexpr uint32_t ModeTrial = 1;
constexpr uint32_t ModeKept = 2;
constexpr uint32_t ModeReverted = 3;
constexpr uint32_t ModeRefused = 4;
constexpr uint32_t ModeFailed = 5;
constexpr uint32_t ModeBusy = 6;

struct ModeEntry
{
    uint32_t width;
    uint32_t height;
};
static_assert(sizeof(ModeEntry) == 8 && offsetof(ModeEntry, width) == 0 &&
              offsetof(ModeEntry, height) == 4);

struct ModeSet
{
    static constexpr Opcode Op = Opcode::ModeSet;
    uint32_t width;
    uint32_t height;
};
static_assert(sizeof(ModeSet) == 8 && offsetof(ModeSet, width) == 0 &&
              offsetof(ModeSet, height) == 4);

// keep is 1 for Keep this resolution, 0 for Revert.
struct ModeAnswer
{
    static constexpr Opcode Op = Opcode::ModeAnswer;
    uint32_t keep;
};
static_assert(sizeof(ModeAnswer) == 4 && offsetof(ModeAnswer, keep) == 0);

// The current size, then `count` modes, best first; the rest of `modes` is zero.
struct Modes
{
    static constexpr Opcode Op = Opcode::Modes;
    uint32_t width;
    uint32_t height;
    uint32_t flags;
    uint32_t count;
    ModeEntry modes[MaxModes];
};
static_assert(sizeof(Modes) == 144 && offsetof(Modes, width) == 0 && offsetof(Modes, height) == 4 &&
              offsetof(Modes, flags) == 8 && offsetof(Modes, count) == 12 &&
              offsetof(Modes, modes) == 16);

// width and height are the screen's now; timeout_ms is what is left to answer a trial, else 0.
struct ModeResult
{
    static constexpr Opcode Op = Opcode::ModeResult;
    uint32_t status;
    uint32_t width;
    uint32_t height;
    uint32_t timeout_ms;
};
static_assert(sizeof(ModeResult) == 16 && offsetof(ModeResult, status) == 0 &&
              offsetof(ModeResult, width) == 4 && offsetof(ModeResult, height) == 8 &&
              offsetof(ModeResult, timeout_ms) == 12);

bool ValidModeSet(const ModeSet& set);
bool ValidModeAnswer(const ModeAnswer& answer);
bool ValidModes(const Modes& modes);
bool ValidModeResult(const ModeResult& result);

} // namespace FeatherOS::Desktop::Wire

#endif
