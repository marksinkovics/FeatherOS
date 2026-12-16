#include "keyboard.h"

#include "acpi.h"
#include "i8042.h"
#include "interrupts.h"
#include "kernel/arch/keyboard.h"
#include "kernel/arch/power.h"
#include "kernel/boot_options.h"
#include "kernel/input/input.h"
#include "kernel/input/keyboard.h"
#include "kernel/input/pointer.h"
#include "kernel/klogger.h"
#include "kernel/string/format.h"
#include "kernel/time/timer.h"
#include "synaptics.h"
#include "user/syscall_abi.h"

namespace FeatherOS::Arch::X86_64
{
namespace
{

constexpr uint16_t KeyboardDataPort = 0x60;
constexpr uint16_t KeyboardStatusPort = I8042::CommandPort;
constexpr uint16_t KeyboardCommandPort = I8042::CommandPort;
constexpr uint8_t EnableFirstPortCommand = 0xAE;

constinit KLogger logger;
Input::Keyboard keyboard;
bool extended_scan_code = false;
// Pause sends E1 1D 45 E1 9D C5, which no key code stands for.
uint32_t pause_bytes_left = 0;
I8042::MouseDecoder mouse;
Synaptics::Touchpad touchpad;
// Set before IRQ 12 is unmasked.
bool touchpad_absolute = false;
uint8_t mouse_buttons = 0;
bool has_mouse = false;
// Read by the tick, which runs while the controller is still being set up.
bool controller_ready = false;

uint8_t ReadPort(uint16_t port)
{
    uint8_t value;
    asm volatile("inb %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

void WritePort(uint16_t port, uint8_t value)
{
    asm volatile("outb %0, %1" : : "a"(value), "Nd"(port));
}

// Set 1 scancodes below 0x59 are the key codes themselves; E0-prefixed keys get their own codes.
uint16_t ExtendedKeyCode(uint8_t scan_code)
{
    switch (scan_code)
    {
    case 0x1C:
        return Input::KeyCode::KeypadEnter;
    case 0x1D:
        return Input::KeyCode::RightControl;
    // Print Screen comes as E0 2A E0 37; the first pair is a fake shift and stays unmapped.
    case 0x37:
        return Input::KeyCode::PrintScreen;
    case 0x38:
        return Input::KeyCode::RightAlt;
    case 0x47:
        return Input::KeyCode::Home;
    case 0x48:
        return Input::KeyCode::Up;
    case 0x49:
        return Input::KeyCode::PageUp;
    case 0x4B:
        return Input::KeyCode::Left;
    case 0x4D:
        return Input::KeyCode::Right;
    case 0x4F:
        return Input::KeyCode::End;
    case 0x50:
        return Input::KeyCode::Down;
    case 0x51:
        return Input::KeyCode::PageDown;
    case 0x52:
        return Input::KeyCode::Insert;
    case 0x53:
        return Input::KeyCode::Delete;
    case 0x5B:
        return Input::KeyCode::LeftMeta;
    case 0x5C:
        return Input::KeyCode::RightMeta;
    default:
        return 0;
    }
}

void OnKeyboardScanCode(uint8_t scan_code)
{
    if (pause_bytes_left > 0)
    {
        --pause_bytes_left;
        return;
    }
    if (scan_code == 0xE1)
    {
        pause_bytes_left = 2;
        return;
    }
    if (scan_code == 0xE0)
    {
        extended_scan_code = true;
        return;
    }
    const bool pressed = (scan_code & 0x80U) == 0;
    const auto base = static_cast<uint8_t>(scan_code & 0x7FU);
    const uint16_t code = extended_scan_code ? ExtendedKeyCode(base) : base < 0x59 ? base : 0;
    extended_scan_code = false;
    if (code != 0)
    {
        Input::SubmitKey(keyboard, code, pressed);
    }
}

class HardwarePorts final : public I8042::Ports
{
public:
    uint8_t Read8(uint16_t port) override
    {
        return ReadPort(port);
    }

    void Write8(uint16_t port, uint8_t value) override
    {
        WritePort(port, value);
    }
};

void LogFadtFlag()
{
    uint16_t flags;
    if (!Acpi::BootArchitectureFlags(&flags))
    {
        logger.Info("ACPI: FADT 8042 flag unknown");
    }
    else if ((flags & Acpi::BootArchitecture8042) != 0)
    {
        logger.Info("ACPI: FADT 8042 flag set");
    }
    else
    {
        logger.Info("ACPI: FADT 8042 flag clear");
    }
    Power::LogPowerButtonState();
}

void LogSetup(const I8042::Setup& setup)
{
    char message[80];
    if (String::FormatTo(
            message, sizeof(message), "Keyboard: i8042 config 0x{}{}, was 0x{}{}, flushed {} bytes",
            "0123456789abcdef"[setup.config >> 4], "0123456789abcdef"[setup.config & 0xF],
            "0123456789abcdef"[setup.original >> 4], "0123456789abcdef"[setup.original & 0xF],
            setup.flushed))
    {
        logger.Info(message);
    }
}

void AddEvent(User::InputEvent* events, size_t* count, uint16_t type, uint16_t code, int32_t value)
{
    events[*count] = {};
    events[*count].type = type;
    events[*count].code = code;
    events[*count].value = value;
    ++*count;
}

void SubmitPointer(uint8_t buttons, int32_t dx, int32_t dy, int32_t wheel, int32_t pan)
{
    // Three buttons, four axes and the sync report.
    User::InputEvent events[8];
    size_t count = 0;
    for (uint32_t button = 0; button < 3; ++button)
    {
        if (((buttons ^ mouse_buttons) >> button & 1U) != 0)
        {
            AddEvent(events, &count, User::InputEventKey,
                     static_cast<uint16_t>(User::InputButtonLeft + button),
                     static_cast<int32_t>(buttons >> button & 1U));
        }
    }
    mouse_buttons = buttons;
    const uint16_t codes[4] = {User::InputRelativeX, User::InputRelativeY, User::InputRelativeWheel,
                               User::InputRelativeHorizontalWheel};
    const int32_t values[4] = {dx, dy, wheel, pan};
    for (uint32_t axis = 0; axis < 4; ++axis)
    {
        if (values[axis] != 0)
        {
            AddEvent(events, &count, User::InputEventRelative, codes[axis], values[axis]);
        }
    }
    if (count != 0)
    {
        AddEvent(events, &count, User::InputEventSync, User::InputSyncReport, 0);
        Input::Pointer::Submit(events, count);
    }
}

uint32_t Milliseconds()
{
    return static_cast<uint32_t>(Time::TickCount() * 1000 / Time::TicksPerSecond());
}

void SubmitTouchpad(const Synaptics::Output& output)
{
    if (output.release_first)
    {
        SubmitPointer(static_cast<uint8_t>(output.buttons & ~Synaptics::LeftButton), 0, 0, 0, 0);
    }
    SubmitPointer(output.buttons, output.dx, output.dy, output.wheel, output.pan);
    if (output.click != 0)
    {
        SubmitPointer(static_cast<uint8_t>(output.buttons | output.click), 0, 0, 0, 0);
        SubmitPointer(output.buttons, 0, 0, 0, 0);
    }
}

void OnMouseByte(uint8_t byte)
{
    if (!touchpad_absolute)
    {
        I8042::MouseMotion motion;
        if (mouse.Feed(byte, &motion))
        {
            SubmitPointer(motion.buttons, motion.dx, motion.dy, 0, 0);
        }
        return;
    }
    Synaptics::Output output;
    if (touchpad.Feed(byte, Milliseconds(), &output))
    {
        SubmitTouchpad(output);
    }
}

void LogTouchpad(const Synaptics::Queries& queries)
{
    if (queries.identity[1] != 0x47)
    {
        return;
    }
    const Synaptics::Config config = Synaptics::MakeConfig(queries);
    char message[160];
    if (String::FormatTo(message, sizeof(message),
                         "Mouse: Synaptics {}.{} {}, x {}-{} y {}-{}, {}x{} units/mm, clickpad {}, "
                         "extended buttons {}",
                         queries.identity[2] & 0x0F, queries.identity[0],
                         queries.absolute ? "absolute mode" : "relative mode", config.x_min,
                         config.x_max, config.y_min, config.y_max, config.x_resolution,
                         config.y_resolution, config.clickpad ? 1 : 0, config.extended_buttons))
    {
        logger.Info(message);
    }
}

// Both ports share one output buffer: a byte left in it stops the other device, and a lost edge
// interrupt is never raised again while it is full. Only CPU 0 calls this, with interrupts off.
void DrainController()
{
    for (uint32_t count = 0; count < I8042::FlushLimit; ++count)
    {
        const uint8_t status = ReadPort(KeyboardStatusPort);
        if ((status & I8042::StatusOutputFull) == 0)
        {
            return;
        }
        const uint8_t byte = ReadPort(KeyboardDataPort);
        if ((status & I8042::StatusAuxiliaryData) != 0)
        {
            OnMouseByte(byte);
        }
        else
        {
            OnKeyboardScanCode(byte);
        }
    }
}

} // namespace

bool InitializeKeyboard()
{
    BootStep("Boot: i8042 keyboard");
    LogFadtFlag();
    HardwarePorts ports;
    const I8042::Setup setup = I8042::Configure(ports);
    if (setup.status == I8042::Status::NoController)
    {
        logger.Info("Keyboard: no i8042 controller");
        return false;
    }
    if (setup.status == I8042::Status::TimedOut)
    {
        logger.Warning("Keyboard: i8042 did not answer");
        return false;
    }
    LogSetup(setup);
    if (!I8042::WaitForInputEmpty(ports))
    {
        logger.Warning("Keyboard: i8042 did not answer");
        return false;
    }
    RegisterInterruptHandler(1, DrainController);
    RegisterInterruptHandler(12, DrainController);
    WritePort(KeyboardCommandPort, EnableFirstPortCommand);
    BootStep("Boot: touchpad");
    Synaptics::Queries queries;
    const bool allow_absolute = BootOptions::SelectedPs2() != BootOptions::Ps2Mode::Relative;
    const I8042::Mouse found = I8042::EnableMouse(ports, allow_absolute ? &queries : nullptr);
    has_mouse = found != I8042::Mouse::None;
    logger.Info(found == I8042::Mouse::None    ? "Mouse: no PS/2 mouse"
                : found == I8042::Mouse::Plain ? "Mouse: PS/2 on the i8042's second port"
                                               : "Mouse: Synaptics touchpad with pass-through");
    LogTouchpad(queries);
    if (queries.absolute)
    {
        touchpad.Reset(Synaptics::MakeConfig(queries));
        touchpad_absolute = true;
    }
    uint32_t flushed;
    (void)I8042::Flush(ports, &flushed);
    __atomic_store_n(&controller_ready, true, __ATOMIC_RELEASE);
    UnmaskIrq(1);
    if (has_mouse)
    {
        UnmaskIrq(12);
    }
    return true;
}

void QuiesceKeyboard()
{
    if (!__atomic_load_n(&controller_ready, __ATOMIC_ACQUIRE))
    {
        return;
    }
    __atomic_store_n(&controller_ready, false, __ATOMIC_RELEASE);
    HardwarePorts ports;
    I8042::Quiesce(ports, has_mouse);
}

void PollKeyboard()
{
    if (__atomic_load_n(&controller_ready, __ATOMIC_ACQUIRE))
    {
        DrainController();
        Synaptics::Output output;
        if (touchpad_absolute && touchpad.Tick(Milliseconds(), &output))
        {
            SubmitTouchpad(output);
        }
    }
}

} // namespace FeatherOS::Arch::X86_64

namespace FeatherOS::Arch::Keyboard
{

bool Initialize(const void* platform_data, uint64_t hhdm_offset)
{
    (void)platform_data;
    (void)hhdm_offset;
    if (BootOptions::SelectedPs2() == BootOptions::Ps2Mode::Off)
    {
        return false;
    }
    return X86_64::InitializeKeyboard();
}

void Poll()
{
    X86_64::PollKeyboard();
}

} // namespace FeatherOS::Arch::Keyboard