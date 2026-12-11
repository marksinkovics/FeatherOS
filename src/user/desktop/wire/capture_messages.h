#ifndef FEATHEROS_USER_DESKTOP_WIRE_CAPTURE_MESSAGES_H
#define FEATHEROS_USER_DESKTOP_WIRE_CAPTURE_MESSAGES_H

#include <stddef.h>
#include <stdint.h>

// Screen capture (docs/design/screenshot.md section 3). Included by messages.h after Opcode and the
// constants it uses, and by nothing else.

namespace FeatherOS::Desktop::Wire
{

// Capture::kind
constexpr uint32_t CaptureScreen = 1;
constexpr uint32_t CaptureWindow = 2;
constexpr uint32_t CaptureRectangle = 3;
// Capture::flags, CaptureWindow only
constexpr uint32_t CaptureNoShadow = 1;
// Captured::status
constexpr uint32_t CaptureDone = 1;
constexpr uint32_t CaptureClosed = 2;
constexpr uint32_t CaptureNoWindow = 3;
constexpr uint32_t CaptureTooSmall = 4;
constexpr uint32_t CaptureBusy = 5;
constexpr uint32_t CaptureEmpty = 6;
constexpr uint32_t CaptureGone = 7;
constexpr uint32_t CaptureRate = 8;
// Captured::flags: every alpha is 255
constexpr uint32_t CapturedOpaque = 1;
// A RoleCapture holder's; the Tester has no rate.
constexpr uint32_t CapturesPerSecond = 4;
// The largest side CaptureTooSmall can ask for: an output's, which may pass a buffer's.
constexpr uint32_t MaxCaptureNeeded = 16384;

// Object 0. The pixels go into `buffer` from byte 0, with the captured width as the row stride.
struct Capture
{
    static constexpr Opcode Op = Opcode::Capture;
    uint32_t serial;
    uint32_t buffer; // the client's: live, PremultipliedArgb, on no surface
    uint32_t kind;
    uint32_t window; // a SurfaceId for CaptureWindow, else 0
    int32_t x;       // CaptureRectangle, output pixels; else x to height are 0
    int32_t y;
    int32_t width;
    int32_t height;
    uint32_t flags;
};
static_assert(sizeof(Capture) == 36 && offsetof(Capture, serial) == 0 &&
              offsetof(Capture, buffer) == 4 && offsetof(Capture, kind) == 8 &&
              offsetof(Capture, window) == 12 && offsetof(Capture, x) == 16 &&
              offsetof(Capture, y) == 20 && offsetof(Capture, width) == 24 &&
              offsetof(Capture, height) == 28 && offsetof(Capture, flags) == 32);

struct Captured // object 0, to the asker
{
    static constexpr Opcode Op = Opcode::Captured;
    uint32_t serial;
    uint32_t status;
    int32_t x; // where the picture lies in the output; 0 unless Done
    int32_t y;
    uint32_t width; // Done: the pixels written; TooSmall: the pixels needed
    uint32_t height;
    uint32_t flags;
};
static_assert(sizeof(Captured) == 28 && offsetof(Captured, serial) == 0 &&
              offsetof(Captured, status) == 4 && offsetof(Captured, x) == 8 &&
              offsetof(Captured, y) == 12 && offsetof(Captured, width) == 16 &&
              offsetof(Captured, height) == 20 && offsetof(Captured, flags) == 24);

bool ValidCaptureStatus(uint32_t status);
bool ValidCapture(const Capture& capture);
bool ValidCaptured(const Captured& captured);

} // namespace FeatherOS::Desktop::Wire

#endif
