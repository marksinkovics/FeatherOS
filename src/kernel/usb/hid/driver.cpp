#include "driver.h"

#include "kernel/boot_options.h"
#include "kernel/input/input.h"
#include "kernel/input/keyboard.h"
#include "kernel/input/pointer.h"
#include "kernel/klogger.h"
#include "kernel/sync/spinlock.h"
#include "kernel/usb/device.h"
#include "kernel/usb/hid/keyboard.h"
#include "kernel/usb/hid/report.h"
#include "kernel/usb/text.h"
#include "user/thread_safety.h"

#include <atomic>
#include <span>
#include <stddef.h>
#include <stdint.h>

namespace FeatherOS::Usb::Hid
{
namespace
{

constexpr uint32_t SlotCount = 2;
constexpr uint32_t QueueSize = 512;
constexpr uint32_t TicksPerSecond = 1000;
constexpr uint8_t HidClass = 3;
constexpr uint8_t BootSubclass = 1;
constexpr uint8_t KeyboardProtocol = 1;
constexpr uint8_t MouseProtocol = 2;
constexpr uint8_t InterfaceToHost = 0x81;
constexpr uint8_t ClassToInterface = 0x21;
constexpr uint8_t GetDescriptorRequest = 6;
constexpr uint8_t SetReportRequest = 9;
constexpr uint8_t SetIdleRequest = 0x0A;
constexpr uint8_t SetProtocolRequest = 0x0B;
constexpr uint8_t OutputReport = 2;
constexpr uint16_t ProtocolBoot = 0;
constexpr uint16_t ProtocolReport = 1;
constexpr uint16_t KeychronVendor = 0x3434;
constexpr uint32_t EndpointPacketMask = 0x7FF;
constexpr uint8_t NoLedState = 0xFF;
constexpr uint32_t MouseButtons = 8;
constexpr size_t MaxMouseEvents = MouseButtons + 7;
// Per interface. Report bytes are never logged: they can hold key presses.
constexpr uint32_t LoggedFailures = 4;

struct Port;

struct Slot
{
    DeviceTransfer transfer;
    Memory::Dma::Buffer buffer{};
    Port* port = nullptr;
};

constinit KLogger logger;
constinit Sync::SpinLock registry_lock;
constinit std::atomic<KeySink> key_sink = Input::SubmitKey;

// The event task of the device's controller runs completions and repeats, but a transfer that
// failed or was cancelled completes on the manager task. State shared between them is under
// lock; keys reach Input one drainer at a time, in order, with no lock held.
struct Port
{
    Port() : repeater(TicksPerSecond) {}

    Device* device = nullptr;
    HostController* host = nullptr;
    uint32_t index = 0;
    uint8_t interface = 0;
    bool keyboard = false;
    bool mouse = false;
    bool boot_mouse_interface = false;
    bool has_leds = false;
    uint32_t transfer_length = 0;
    std::atomic<uint32_t> submits_logged = 0;
    // The step of the attach that failed.
    const char* failure = nullptr;
    bool declined = false;
    bool boot_mode = false;
    ReportMap map;
    Slot slots[SlotCount];
    Memory::Dma::Buffer control{};
    // Only the manager task reads or writes it.
    uint8_t leds_sent = NoLedState;
    // Only the drainer uses it.
    Input::Keyboard input;
    std::atomic<uint64_t> deadline = NoDeadline;
    uint32_t busy GUARDED_BY(registry_lock) = 0;

    Sync::SpinLock lock;
    KeySet down GUARDED_BY(lock);
    Repeater repeater GUARDED_BY(lock);
    KeyEvent queue[QueueSize] GUARDED_BY(lock) = {};
    uint32_t head GUARDED_BY(lock) = 0;
    uint32_t count GUARDED_BY(lock) = 0;
    bool draining GUARDED_BY(lock) = false;

    // Held while a report is submitted, so two tasks never put one mouse's reports out of order.
    Sync::SpinLock mouse_lock;
    uint32_t buttons GUARDED_BY(mouse_lock) = 0;
    bool has_position GUARDED_BY(mouse_lock) = false;
    int32_t x GUARDED_BY(mouse_lock) = 0;
    int32_t y GUARDED_BY(mouse_lock) = 0;
};

Port* ports[MaxPorts] GUARDED_BY(registry_lock) = {};

void Enqueue(Port& port, const KeyEvent* events, size_t count) REQUIRES(port.lock)
{
    for (size_t index = 0; index < count && port.count < QueueSize; ++index)
    {
        port.queue[(port.head + port.count) % QueueSize] = events[index];
        ++port.count;
    }
}

void Apply(Port& port, const KeyEvent* events, size_t count, uint64_t now) REQUIRES(port.lock)
{
    for (size_t index = 0; index < count; ++index)
    {
        if (events[index].pressed)
        {
            port.repeater.Press(events[index].code, now);
        }
        else
        {
            port.repeater.Release(events[index].code);
        }
    }
    Enqueue(port, events, count);
    port.deadline.store(port.repeater.Deadline(), std::memory_order_release);
}

void Drain(Port& port)
{
    {
        Sync::SpinLockGuard guard(port.lock);
        if (port.draining)
        {
            return;
        }
        port.draining = true;
    }
    for (;;)
    {
        KeyEvent event;
        {
            Sync::SpinLockGuard guard(port.lock);
            if (port.count == 0)
            {
                port.draining = false;
                return;
            }
            event = port.queue[port.head];
            port.head = (port.head + 1) % QueueSize;
            --port.count;
        }
        key_sink.load(std::memory_order_acquire)(port.input, event.code, event.pressed);
    }
}

size_t AddEvent(User::InputEvent* events, size_t count, uint16_t type, uint16_t code, int32_t value)
{
    events[count] = {};
    events[count].type = type;
    events[count].code = code;
    events[count].value = value;
    return count + 1;
}

size_t AddRelative(User::InputEvent* events, size_t count, uint16_t code, int32_t value)
{
    return value == 0 ? count : AddEvent(events, count, User::InputEventRelative, code, value);
}

void SubmitMouse(Port& port, const MouseReport& report) REQUIRES(port.mouse_lock)
{
    User::InputEvent events[MaxMouseEvents] = {};
    size_t count = 0;
    if (report.has_position)
    {
        if (!port.has_position || report.x != port.x)
        {
            count =
                AddEvent(events, count, User::InputEventAbsolute, User::InputAbsoluteX, report.x);
        }
        if (!port.has_position || report.y != port.y)
        {
            count =
                AddEvent(events, count, User::InputEventAbsolute, User::InputAbsoluteY, report.y);
        }
        port.has_position = true;
        port.x = report.x;
        port.y = report.y;
    }
    const uint32_t changed = (report.buttons ^ port.buttons) & ((1U << MouseButtons) - 1);
    for (uint32_t button = 0; button < MouseButtons; ++button)
    {
        if ((changed >> button & 1U) != 0)
        {
            count = AddEvent(events, count, User::InputEventKey,
                             static_cast<uint16_t>(User::InputButtonLeft + button),
                             static_cast<int32_t>(report.buttons >> button & 1U));
        }
    }
    port.buttons = report.buttons & ((1U << MouseButtons) - 1);
    count = AddRelative(events, count, User::InputRelativeX, report.dx);
    count = AddRelative(events, count, User::InputRelativeY, report.dy);
    count = AddRelative(events, count, User::InputRelativeWheel, report.wheel);
    count = AddRelative(events, count, User::InputRelativeHorizontalWheel, report.pan);
    if (count != 0)
    {
        count = AddEvent(events, count, User::InputEventSync, User::InputSyncReport, 0);
        Input::Pointer::Submit(events, count);
    }
}

void ReleaseButtons(Port& port)
{
    Sync::SpinLockGuard guard(port.mouse_lock);
    if (port.buttons != 0)
    {
        SubmitMouse(port, MouseReport{});
    }
}

void ReleaseInput(Port& port)
{
    KeyEvent events[MaxKeyEvents];
    {
        Sync::SpinLockGuard guard(port.lock);
        const size_t count = ReleaseAll(&port.down, events, MaxKeyEvents);
        port.repeater.Stop();
        Apply(port, events, count, 0);
    }
    Drain(port);
    if (port.mouse)
    {
        ReleaseButtons(port);
    }
}

int32_t SignedByte(uint8_t value)
{
    return value < 0x80 ? value : static_cast<int32_t>(value) - 0x100;
}

bool ExtractShortBootMouse(std::span<const uint8_t> report, MouseReport* mouse)
{
    if (report.size() != 3 && report.size() != 4)
    {
        return false;
    }
    *mouse = MouseReport{};
    mouse->buttons = report[0] & 0x7U;
    mouse->dx = SignedByte(report[1]);
    mouse->dy = SignedByte(report[2]);
    mouse->wheel = report.size() == 4 ? SignedByte(report[3]) : 0;
    return true;
}

void HandleReport(Port& port, const uint8_t* data, size_t length)
{
    const std::span<const uint8_t> report(data, length);
    if (port.keyboard)
    {
        KeySet keys;
        if (ExtractKeyboard(port.map, report, &keys))
        {
            KeyEvent events[MaxKeyEvents];
            {
                Sync::SpinLockGuard guard(port.lock);
                const size_t count = Advance(&port.down, keys, events, MaxKeyEvents);
                Apply(port, events, count, port.host->NowMilliseconds());
            }
            Drain(port);
        }
    }
    if (port.mouse)
    {
        MouseReport mouse;
        // Some boot mice send boot reports whatever protocol they were told to use.
        if (ExtractMouse(port.map, report, &mouse) ||
            (port.boot_mouse_interface && ExtractShortBootMouse(report, &mouse)))
        {
            Sync::SpinLockGuard guard(port.mouse_lock);
            SubmitMouse(port, mouse);
        }
    }
}

const char* StatusWord(Usb::Status status)
{
    constexpr const char* Words[] = {
        "success", "short packet", "stall",     "transaction error", "babble",
        "timeout", "no device",    "cancelled", "controller error",  "declined"};
    return Words[static_cast<size_t>(status)];
}

void BeginLine(Text& text, const Device& device, uint8_t interface)
{
    text.Words("USB ");
    text.Words(device.path);
    text.Words(" hid if ");
    text.Decimal(interface);
    text.Words(": ");
}

void LogStep(const Port& port, const char* step, Usb::Status status)
{
    char line[160];
    Text text(line, sizeof(line));
    BeginLine(text, *port.device, port.interface);
    text.Words(step);
    text.Words(": ");
    text.Words(StatusWord(status));
    text.Finish();
    logger.Info(line);
}

void LogNote(const Port& port, const char* what, const char* detail)
{
    char line[160];
    Text text(line, sizeof(line));
    BeginLine(text, *port.device, port.interface);
    text.Words(what);
    text.Words(detail);
    text.Finish();
    logger.Info(line);
}

bool TakeLogSlot(std::atomic<uint32_t>& used, uint32_t limit, uint32_t* number)
{
    uint32_t value = used.load(std::memory_order_relaxed);
    while (value < limit)
    {
        if (used.compare_exchange_weak(value, value + 1, std::memory_order_relaxed))
        {
            *number = value + 1;
            return true;
        }
    }
    return false;
}

void OnReport(DeviceTransfer& transfer)
{
    auto* slot = static_cast<Slot*>(transfer.driver_context);
    Port& port = *slot->port;
    const Usb::Status status = transfer.status;
    // Cancelled and NoDevice end a detach, which releases the keys itself.
    if (status == Usb::Status::Cancelled || status == Usb::Status::NoDevice)
    {
        return;
    }
    if (Succeeded(status))
    {
        uint8_t report[MaxReportBytes];
        size_t length = transfer.actual < MaxReportBytes ? transfer.actual : MaxReportBytes;
        for (size_t index = 0; index < length; ++index)
        {
            report[index] = slot->buffer.address[index];
        }
        HandleReport(port, report, length);
    }
    else
    {
        ReleaseInput(port);
    }
    uint32_t number = 0;
    if (!port.device->Submit(transfer) && TakeLogSlot(port.submits_logged, LoggedFailures, &number))
    {
        LogStep(port, "resubmit refused after", status);
    }
}

Usb::Status Request(Port& port, const SetupPacket& setup, Memory::Dma::Buffer& buffer)
{
    uint32_t actual = 0;
    return port.host->Control(port.device->slot, setup, buffer, &actual);
}

bool SetProtocol(Port& port, uint16_t protocol)
{
    Memory::Dma::Buffer none{};
    const Usb::Status status =
        Request(port, {ClassToInterface, SetProtocolRequest, protocol, port.interface, 0}, none);
    if (status != Usb::Status::Success)
    {
        LogStep(port, protocol == ProtocolBoot ? "set boot protocol" : "set report protocol",
                status);
    }
    return status == Usb::Status::Success;
}

void SetIdle(Port& port)
{
    Memory::Dma::Buffer none{};
    Request(port, {ClassToInterface, SetIdleRequest, 0, port.interface, 0}, none);
}

bool LoadReportMap(Port& port, const InterfaceView& interface)
{
    const uint16_t length = HidReportLength(interface);
    if (length == 0 || length > MaxDescriptorBytes)
    {
        port.failure = length == 0 ? "no report descriptor" : "report descriptor too long";
        port.declined = true;
        return false;
    }
    Memory::Dma::Buffer buffer{};
    if (!port.host->AllocateBuffer(MaxDescriptorBytes, &buffer))
    {
        port.failure = "no buffer for the report descriptor";
        return false;
    }
    uint32_t actual = 0;
    const SetupPacket setup = {InterfaceToHost, GetDescriptorRequest,
                               static_cast<uint16_t>(DescriptorType::HidReport << 8),
                               port.interface, length};
    const Usb::Status status = port.host->Control(port.device->slot, setup, buffer, &actual);
    bool parsed = false;
    if (Succeeded(status) && actual > 0)
    {
        uint8_t bytes[MaxDescriptorBytes];
        const size_t count = actual < MaxDescriptorBytes ? actual : MaxDescriptorBytes;
        for (size_t index = 0; index < count; ++index)
        {
            bytes[index] = buffer.address[index];
        }
        const Hid::Status result =
            ParseReportDescriptor(std::span<const uint8_t>(bytes, count), &port.map);
        parsed = result == Hid::Status::Ok;
        port.declined = true;
        port.failure = parsed                             ? "no keyboard or mouse input"
                       : result == Hid::Status::Malformed ? "report parser: malformed"
                                                          : "report parser: too large";
    }
    else
    {
        port.failure = "reading the report descriptor failed";
        LogStep(port, port.failure, status);
    }
    port.host->FreeBuffer(buffer);
    if (!parsed)
    {
        port.map = ReportMap{};
    }
    return parsed;
}

void LogFailure(const Port& port, const char* step)
{
    char line[160];
    Text text(line, sizeof(line));
    BeginLine(text, *port.device, port.interface);
    text.Words(port.declined ? "skipped, " : "could not attach, ");
    text.Words(step);
    text.Finish();
    if (port.declined)
    {
        logger.Info(line);
    }
    else
    {
        logger.Warning(line);
    }
}

bool Configure(Port& port, const InterfaceView& interface)
{
    const bool boot_capable =
        interface.subclass == BootSubclass &&
        (interface.protocol == KeyboardProtocol || interface.protocol == MouseProtocol);
    const bool mouse_interface = boot_capable && interface.protocol == MouseProtocol;
    port.boot_mouse_interface = mouse_interface;
    // Keychron Link keeps one protocol for all its interfaces, so a keyboard put into the boot
    // protocol takes the mouse with it.
    const bool by_report = !boot_capable || mouse_interface ||
                           port.device->device.vendor == KeychronVendor ||
                           BootOptions::SelectedUsbHid() == BootOptions::UsbHidMode::Report;
    if (by_report && LoadReportMap(port, interface) &&
        (mouse_interface ? port.map.has_mouse : (port.map.has_keyboard || port.map.has_mouse)))
    {
        port.keyboard = port.map.has_keyboard;
        port.mouse = port.map.has_mouse;
        if (boot_capable)
        {
            SetProtocol(port, ProtocolReport);
        }
        SetIdle(port);
        return true;
    }
    if (!boot_capable)
    {
        return false;
    }
    port.declined = false;
    if (!SetProtocol(port, ProtocolBoot))
    {
        port.failure = "set boot protocol failed";
        return false;
    }
    port.boot_mode = true;
    if (by_report && port.failure != nullptr)
    {
        LogNote(port, "boot mode after: ", port.failure);
    }
    port.keyboard = interface.protocol == KeyboardProtocol;
    port.mouse = !port.keyboard;
    port.map = port.keyboard ? BootKeyboard() : BootMouse();
    SetIdle(port);
    return true;
}

void SendLedReport(Port& port, uint8_t state)
{
    uint8_t report[MaxReportBytes];
    size_t length = 0;
    port.leds_sent = state;
    if (!BuildLedReport(port.map, state, report, sizeof(report), &length))
    {
        return;
    }
    for (size_t index = 0; index < length; ++index)
    {
        port.control.address[index] = report[index];
    }
    const uint8_t id = port.map.uses_ids ? report[0] : 0;
    Request(port,
            {ClassToInterface, SetReportRequest, static_cast<uint16_t>((OutputReport << 8) | id),
             port.interface, static_cast<uint16_t>(length)},
            port.control);
}

bool Register(Port& port)
{
    Sync::SpinLockGuard guard(registry_lock);
    for (uint32_t index = 0; index < MaxPorts; ++index)
    {
        if (ports[index] == nullptr)
        {
            ports[index] = &port;
            port.index = index;
            return true;
        }
    }
    return false;
}

void Unregister(Port& port)
{
    for (bool first = true;; first = false)
    {
        {
            Sync::SpinLockGuard guard(registry_lock);
            if (first)
            {
                ports[port.index] = nullptr;
            }
            if (port.busy == 0)
            {
                return;
            }
        }
        port.host->Delay(1);
    }
}

void Release(Port* port)
{
    for (Slot& slot : port->slots)
    {
        if (slot.buffer.size != 0)
        {
            port->host->FreeBuffer(slot.buffer);
        }
    }
    if (port->control.size != 0)
    {
        port->host->FreeBuffer(port->control);
    }
    delete port;
}

const EndpointDescriptor* FindEndpoint(const InterfaceView& interface)
{
    for (uint32_t index = 0; index < interface.endpoint_count; ++index)
    {
        const EndpointDescriptor& endpoint = interface.endpoints[index];
        if (endpoint.type == EndpointType::Interrupt && (endpoint.address & 0x80U) != 0)
        {
            return &endpoint;
        }
    }
    return nullptr;
}

void LogInterface(const Device& device, const InterfaceView& interface,
                  const EndpointDescriptor& endpoint)
{
    char line[160];
    Text text(line, sizeof(line));
    BeginLine(text, device, interface.number);
    text.Words("subclass ");
    text.Decimal(interface.subclass);
    text.Words(" protocol ");
    text.Decimal(interface.protocol);
    text.Words(", interrupt in 0x");
    text.Hex(endpoint.address, 2);
    text.Words(" max packet ");
    text.Decimal(endpoint.max_packet_size);
    text.Words(" bInterval ");
    text.Decimal(endpoint.interval);
    text.Words(", report descriptor ");
    text.Decimal(HidReportLength(interface));
    text.Words(" bytes");
    text.Finish();
    logger.Info(line);
}

void LogMode(const Port& port)
{
    char line[160];
    Text text(line, sizeof(line));
    BeginLine(text, *port.device, port.interface);
    text.Words(port.boot_mode ? "boot mode," : "report mode,");
    text.Words(port.keyboard ? " keyboard" : "");
    text.Words(port.mouse ? " mouse" : "");
    text.Words(", transfer length ");
    text.Decimal(port.transfer_length);
    text.Words(", input reports");
    for (size_t index = 0; index < port.map.report_count; ++index)
    {
        text.Put(' ');
        text.Decimal(port.map.reports[index].input_bytes);
    }
    text.Finish();
    logger.Info(line);
}

Usb::Status Attach(Device& device, const InterfaceView& interface, void** state)
{
    const EndpointDescriptor* endpoint = FindEndpoint(interface);
    if (endpoint == nullptr)
    {
        return Usb::Status::Stall;
    }
    LogInterface(device, interface, *endpoint);
    auto* port = new Port;
    port->device = &device;
    port->host = &device.Host();
    port->interface = interface.number;
    uint32_t packet = endpoint->max_packet_size & EndpointPacketMask;
    packet = packet == 0 ? 1 : packet;
    port->transfer_length = packet < MaxReportBytes ? packet : MaxReportBytes;
    bool ready = Configure(*port, interface);
    if (ready && !port->host->AllocateBuffer(MaxReportBytes, &port->control))
    {
        ready = false;
        port->declined = false;
        port->failure = "no control buffer";
    }
    // A report longer than one packet must complete as a single transfer. A longer length than
    // the report would not end on a full-size packet, so it is the report's size, not the maximum.
    for (size_t index = 0; ready && index < port->map.report_count; ++index)
    {
        const uint32_t bytes = port->map.reports[index].input_bytes;
        port->transfer_length = bytes > port->transfer_length ? bytes : port->transfer_length;
    }
    for (Slot& slot : port->slots)
    {
        if (ready && !port->host->AllocateBuffer(MaxReportBytes, &slot.buffer))
        {
            ready = false;
            port->declined = false;
            port->failure = "no transfer buffer";
        }
    }
    if (ready && !Register(*port))
    {
        ready = false;
        port->declined = false;
        port->failure = "no free port";
    }
    if (!ready)
    {
        // A boot keyboard or mouse is never skipped quietly.
        port->declined = port->declined && interface.subclass != BootSubclass;
        LogFailure(*port, port->failure != nullptr ? port->failure : "unknown step");
        const bool declined = port->declined;
        Release(port);
        return declined ? Usb::Status::Declined : Usb::Status::Stall;
    }
    port->declined = false;
    LogMode(*port);
    uint8_t probe[MaxReportBytes];
    size_t probe_length = 0;
    port->has_leds =
        port->keyboard && BuildLedReport(port->map, 0, probe, sizeof(probe), &probe_length);
    bool first = true;
    for (Slot& slot : port->slots)
    {
        slot.port = port;
        slot.transfer.endpoint = endpoint->address;
        slot.transfer.buffer = &slot.buffer;
        slot.transfer.length = port->transfer_length;
        slot.transfer.callback = OnReport;
        slot.transfer.driver_context = &slot;
        const bool submitted = device.Submit(slot.transfer);
        if (!submitted && !first)
        {
            LogFailure(*port, "second submit refused");
        }
        if (!submitted && first)
        {
            LogFailure(*port, "first submit refused");
            Unregister(*port);
            Release(port);
            return Usb::Status::Stall;
        }
        first = false;
    }
    if (port->has_leds)
    {
        SendLedReport(*port, Input::LedState());
    }
    *state = port;
    return Usb::Status::Success;
}

void Detach(Device& device, void* state)
{
    (void)device;
    auto* port = static_cast<Port*>(state);
    Unregister(*port);
    ReleaseInput(*port);
    Release(port);
}

bool HasInterruptIn(const InterfaceView& interface)
{
    return FindEndpoint(interface) != nullptr;
}

bool MatchesKeyboard(const InterfaceView& interface)
{
    return interface.class_code == HidClass && interface.subclass == BootSubclass &&
           interface.protocol == KeyboardProtocol && HasInterruptIn(interface);
}

bool MatchesMouse(const InterfaceView& interface)
{
    return interface.class_code == HidClass && interface.subclass == BootSubclass &&
           interface.protocol == MouseProtocol && HasInterruptIn(interface);
}

bool MatchesGeneric(const InterfaceView& interface)
{
    return interface.class_code == HidClass && HasInterruptIn(interface) &&
           !MatchesKeyboard(interface) && !MatchesMouse(interface);
}

} // namespace

const Driver KeyboardDriver = {"hid-keyboard", MatchesKeyboard, Attach, Detach, nullptr, false};
const Driver MouseDriver = {"hid-mouse", MatchesMouse, Attach, Detach, nullptr, false};
const Driver GenericDriver = {"hid", MatchesGeneric, Attach, Detach, nullptr, false};

void SetKeySink(KeySink sink)
{
    key_sink.store(sink != nullptr ? sink : Input::SubmitKey, std::memory_order_release);
}

void ServiceRepeat(HostController& host, uint64_t now_milliseconds)
{
    Port* due[MaxPorts];
    size_t count = 0;
    {
        Sync::SpinLockGuard guard(registry_lock);
        for (Port* port : ports)
        {
            if (port != nullptr && port->host == &host &&
                port->deadline.load(std::memory_order_acquire) <= now_milliseconds)
            {
                ++port->busy;
                due[count++] = port;
            }
        }
    }
    for (size_t index = 0; index < count; ++index)
    {
        Port& port = *due[index];
        {
            Sync::SpinLockGuard guard(port.lock);
            uint16_t code;
            if (port.repeater.Due(now_milliseconds, &code))
            {
                const KeyEvent event = {code, true};
                Enqueue(port, &event, 1);
            }
            port.deadline.store(port.repeater.Deadline(), std::memory_order_release);
        }
        Drain(port);
        Sync::SpinLockGuard guard(registry_lock);
        --port.busy;
    }
}

uint64_t NextRepeat(HostController& host)
{
    uint64_t next = NoDeadline;
    Sync::SpinLockGuard guard(registry_lock);
    for (const Port* port : ports)
    {
        if (port != nullptr && port->host == &host)
        {
            const uint64_t deadline = port->deadline.load(std::memory_order_acquire);
            next = deadline < next ? deadline : next;
        }
    }
    return next;
}

void SendLeds()
{
    const uint8_t state = Input::LedState();
    Port* stale[MaxPorts];
    size_t count = 0;
    {
        Sync::SpinLockGuard guard(registry_lock);
        for (Port* port : ports)
        {
            if (port != nullptr && port->has_leds && port->leds_sent != state)
            {
                stale[count++] = port;
            }
        }
    }
    for (size_t index = 0; index < count; ++index)
    {
        SendLedReport(*stale[index], state);
    }
}

} // namespace FeatherOS::Usb::Hid
