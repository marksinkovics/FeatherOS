#ifndef FEATHEROS_CONSOLE_H
#define FEATHEROS_CONSOLE_H

#include "user/boot_picture/layout.h"
#include "user/syscall_abi.h"

#include <stddef.h>
#include <stdint.h>

namespace FeatherOS
{
class Term;
namespace Terminals
{
class Terminal;
} // namespace Terminals
} // namespace FeatherOS
class Framebuffer;

// The kernel's virtual consoles, /dev/tty1 to /dev/tty4: each a terminal with its own framebuffer
// screen and status bar, of which one is shown and gets the keys. The first also writes to and
// reads from serial, and shows kernel messages.
namespace FeatherOS::Console
{

constexpr uint32_t Count = 4;

// The first console's. Usable before Initialize, writing to serial only.
Terminals::Terminal* Terminal();
// Console 0 to Count - 1, or null.
Terminals::Terminal* Terminal(uint32_t console);
// terms holds one screen per console, drawing on framebuffer, or both are null without one.
// Requires the periodic timer and the scheduler to be running.
void Initialize(Term* terms, Framebuffer* framebuffer);
// Draws console on the framebuffer and sends it the keys; may run in interrupt context.
void Show(uint32_t console);
uint32_t Shown();
// The switch hold (TerminalControlHoldSwitch, security design 5.5): while holder has it, Show
// refuses a console whose terminal has a session other than session. Taking it shows console, the
// holder's own. SyscallErrorBusy while another holder has it; ReleaseSwitchHold is
// SyscallErrorNotPermitted from a process that is not the holder. EndSwitchHold is the holder's
// exit and does nothing for anyone else.
uint64_t HoldSwitch(const void* holder, uint64_t session, uint32_t console);
uint64_t ReleaseSwitchHold(const void* holder);
void EndSwitchHold(const void* holder);
// Redraws the status bar soon, e.g. after the foreground program changes.
void NotifyStatusChanged();
// The console from 0 that terminal belongs to, or Count for a pseudo-terminal or null.
uint32_t IndexOf(const Terminals::Terminal* terminal);
// 0 by 0 without a framebuffer.
void DisplaySize(uint32_t* width, uint32_t* height);
// The sizes the display takes, from its backend; just the current size, not changeable, when it
// has none to offer.
void DisplayModes(User::FramebufferModes* modes);
// Changes the display's size on behalf of the owner of a console: every console's grid follows
// and gets a window-size signal, and every owner gets a Resized event. SyscallErrorInvalidArgument
// for a caller that owns none or a size the display refuses, SyscallErrorBusy while the splash
// plays.
uint64_t SetDisplayMode(const void* owner, uint32_t width, uint32_t height);
// Follows the host window: one question to the display backend, which may change the size as
// SetDisplayMode does. Called about once a second by the status task.
void FollowDisplayHost();
// Graphics mode (/dev/fb0): owner, any token, takes console's screen, on which no text or status
// bar is drawn until ReleaseDisplay. SyscallErrorBusy if the console or the owner is already
// taken, except that the owner of the console may acquire it again; SyscallErrorInvalidArgument
// without a framebuffer. On console 0 while the splash is up the owner starts hidden: its
// presents change nothing and every key is swallowed until the end gives it the last picture and
// Shown (docs/design/M38.md 1.7). ReleaseDisplay fails with SyscallErrorInvalidArgument if owner
// holds none, and redraws the console whole.
uint64_t AcquireDisplay(uint32_t console, const void* owner, uint64_t flags);
uint64_t ReleaseDisplay(const void* owner);
bool OwnsDisplay(const void* owner);
// The owner's key events and Shown/Hidden, oldest first, while it owns a console; they are queued
// whether or not the console is shown. TakeEvents returns the count taken (at most capacity, 0 if
// none wait) or SyscallErrorInvalidArgument if owner holds none. WaitForEvents sleeps until events
// wait or the owner loses its console, and returns at once if either holds. PollEvents is
// PollReadable if events wait, PollError if owner holds none, else 0. DroppedEvents counts the
// events refused since the owner acquired.
uint64_t TakeEvents(const void* owner, User::FramebufferEvent* events, uint32_t capacity);
void WaitForEvents(const void* owner);
int16_t PollEvents(const void* owner);
uint32_t DroppedEvents(const void* owner);
// Converts count colors into screen row y from screen_x, and draws that row if owner's console is
// shown. False if owner holds no console, so nothing was written.
bool PresentRow(const void* owner, uint32_t screen_x, uint32_t y, const uint32_t* pixels,
                uint32_t count);
// Whether PresentRowDirect can be used: the screen is exact XRGB8888.
bool DirectPresentSupported();
enum class DirectPresent
{
    Presented,
    NotOwner,
    Unsupported,
    FillFailed,
};
// PresentRow for exact XRGB8888 without a bounce row: fill writes count pixels' bytes into the back
// buffer and is called under the display lock only when owner's console is shown. A failed fill
// can leave the row partly written.
using RowFill = bool (*)(void* context, uint8_t* destination);
DirectPresent PresentRowDirect(const void* owner, uint32_t screen_x, uint32_t y, uint32_t count,
                               RowFill fill, void* context);
// The terminals a panic shows, set once they are initialized (docs/design/M38.md 1.8), as many as
// Count. Before that a panic is on serial only.
void SetPanicScreen(Term* terms);
// From Panic, after serial: stops the other CPUs, then shows console 0 with the reason, whatever
// had the screen. Once; no lock, no allocation, no wait without a limit. A panic on another CPU
// halts it, a second one on this CPU goes on from where the first stopped or halts.
void RevealForPanic(const char* reason);
// The boot splash (docs/design/M38.md 1.6): it takes the first console's screen by the graphics
// mode of term, so everything logged meanwhile waits in the console's cells for the end, and
// plays from the timer's tick. Every call but PrepareSplash is one load when none was prepared.
// PrepareSplash, before the first console's text can be drawn, fills the screen with the
// background; term must be shown and not yet drawn.
void PrepareSplash(Term* term, Framebuffer* framebuffer);
// After the initramfs mounts: opens /system/gui/boot.ffbp and draws the first picture. On a
// missing or damaged file it shows the console and writes why into reason (empty if all is well).
void StartSplash(char* reason, size_t capacity);
// The boot reached stage; stages only go forward.
void BootStage(BootPicture::Stage stage);
bool SplashUp();
// From CPU 0's timer interrupt, with the tick clock's milliseconds: draws, or asks the status task
// to end the splash. Never waits for the display lock, allocates or logs.
void SplashTick(uint64_t now_ms);
// init exited and could not be started again: the console.
void SplashFailed();
// Kernel output, on the first console.
void WriteCharacter(char character);
void WriteLine(const char* text);
#if defined(FEATHEROS_KERNEL_TESTS)
// Serial only, kept whole among the first console's output.
void WriteSerialLine(const char* text);
// The tick panics at this sample of the animation, with the display lock held.
void SplashTestPanicAt(uint32_t sample);
// The stall that ends a holding splash takes this long.
void SplashTestShortStall(uint64_t stall_ms);
// StartSplash parses the file from its second byte, so it is refused.
void SplashTestDamageFile();
// Arms the skipped ticks of 800 to 1100 ms of the animation, which simulate a taken lock.
void SplashTestSkipWindow();
// The splash test hooks (docs/design/M38.md 1.10). Hold paints exactly this state and stops the
// tick's drawing and the animation's clock until Release, so a test can compare the screen with
// guirender; false if no splash is up. The tick then catches up as for any late draw.
bool SplashTestHold(const BootPicture::State& state);
void SplashTestRelease();
// While closed, a splash that is ready to hand the screen to an owner goes on instead.
void SplashTestGateOwnerEnd(bool closed);
#endif

} // namespace FeatherOS::Console

#endif
