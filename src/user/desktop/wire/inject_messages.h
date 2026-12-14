#ifndef FEATHEROS_USER_DESKTOP_WIRE_INJECT_MESSAGES_H
#define FEATHEROS_USER_DESKTOP_WIRE_INJECT_MESSAGES_H

#include <stddef.h>
#include <stdint.h>

// Input injection (docs/design/screenshot.md section 7). Included by messages.h after Opcode and
// the constants it uses, and by nothing else. Test builds only: a production compositor refuses
// InjectKey and InjectPointer.

namespace FeatherOS::Desktop::Wire
{

// Injected::status
constexpr uint32_t InjectDone = 1;
constexpr uint32_t InjectHidden = 2;
constexpr uint32_t InjectBusy = 3;
// Not applied: it would reach a Full Disk Access dialog (docs/design/folder-grants.md D8).
constexpr uint32_t InjectRefused = 4;

constexpr uint32_t MaxInjectQueue = 64; // per Tester connection
constexpr int32_t MaxInjectNotches = 32;
constexpr uint32_t InjectButtons = 8; // bit n is BTN_LEFT + n

struct InjectKey // object 0: one key event, as /dev/fb0 reports one
{
    static constexpr Opcode Op = Opcode::InjectKey;
    uint32_t serial;
    uint32_t code;    // 1 .. MaxKeyCode
    uint32_t pressed; // 0 release, 1 press; repeats are never injected
};
static_assert(sizeof(InjectKey) == 12 && offsetof(InjectKey, serial) == 0 &&
              offsetof(InjectKey, code) == 4 && offsetof(InjectKey, pressed) == 8);

struct InjectPointer // object 0: one report of a tablet, the state after it
{
    static constexpr Opcode Op = Opcode::InjectPointer;
    uint32_t serial;
    int32_t x; // output pixels
    int32_t y;
    uint32_t buttons;       // held after the report
    int32_t wheel_vertical; // notches
    int32_t wheel_horizontal;
};
static_assert(sizeof(InjectPointer) == 24 && offsetof(InjectPointer, serial) == 0 &&
              offsetof(InjectPointer, x) == 4 && offsetof(InjectPointer, y) == 8 &&
              offsetof(InjectPointer, buttons) == 12 &&
              offsetof(InjectPointer, wheel_vertical) == 16 &&
              offsetof(InjectPointer, wheel_horizontal) == 20);

struct Injected // object 0, to the Tester
{
    static constexpr Opcode Op = Opcode::Injected;
    uint32_t serial;
    uint32_t status;
};
static_assert(sizeof(Injected) == 8 && offsetof(Injected, serial) == 0 &&
              offsetof(Injected, status) == 4);

bool ValidInjectKey(const InjectKey& key);
bool ValidInjectPointer(const InjectPointer& pointer);
bool ValidInjected(const Injected& injected);

} // namespace FeatherOS::Desktop::Wire

#endif
