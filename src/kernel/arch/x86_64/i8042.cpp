#include "i8042.h"

namespace FeatherOS::Arch::X86_64::I8042
{
namespace
{

constexpr uint8_t ReadConfigCommand = 0x20;
constexpr uint8_t WriteConfigCommand = 0x60;
constexpr uint8_t DisableSecondPortCommand = 0xA7;
constexpr uint8_t DisableFirstPortCommand = 0xAD;
constexpr uint8_t EnableFirstPortCommand = 0xAE;
constexpr uint8_t MouseReset = 0xFF;
constexpr uint8_t EnableSecondPortCommand = 0xA8;
constexpr uint8_t WriteSecondPortCommand = 0xD4;
constexpr uint8_t MouseSetDefaults = 0xF6;
constexpr uint8_t MouseEnableReporting = 0xF4;
constexpr uint8_t MouseSetScaling = 0xE6;
constexpr uint8_t MouseSetResolution = 0xE8;
constexpr uint8_t MouseStatusRequest = 0xE9;
constexpr uint8_t MouseSetSampleRate = 0xF3;
constexpr uint8_t SynapticsIdentify = 0x00;
constexpr uint8_t SynapticsCapabilities = 0x02;
constexpr uint8_t SynapticsResolution = 0x08;
constexpr uint8_t SynapticsExtendedModel = 0x09;
constexpr uint8_t SynapticsContinued = 0x0C;
constexpr uint8_t SynapticsMaxDimensions = 0x0D;
constexpr uint8_t SynapticsMinDimensions = 0x0F;
constexpr uint8_t SynapticsMagic = 0x47;
constexpr uint8_t MouseDisableReporting = 0xF5;
// Absolute, 80 packets a second, no hardware gestures, W mode.
constexpr uint8_t SynapticsAbsoluteMode = 0xC5;
constexpr uint8_t SynapticsRelativeMode = 0x00;
// This "sample rate" makes the touchpad take the sliced byte as its mode byte.
constexpr uint8_t SynapticsSetMode = 0x14;
constexpr uint8_t SynapticsPassThrough = 0x80;
// This "sample rate" makes the touchpad hand the sliced byte to the device behind it.
constexpr uint8_t SynapticsToGuest = 0x28;
constexpr uint8_t Acknowledge = 0xFA;
// A device answers within milliseconds, far longer than the controller's own replies take.
constexpr uint32_t DevicePollLimit = 50 * PollLimit;

bool WaitForOutput(Ports& ports)
{
    for (uint32_t attempt = 0; attempt < PollLimit; ++attempt)
    {
        if ((ports.Read8(CommandPort) & StatusOutputFull) != 0)
        {
            return true;
        }
    }
    return false;
}

bool Send(Ports& ports, uint16_t port, uint8_t value)
{
    if (!WaitForInputEmpty(ports))
    {
        return false;
    }
    ports.Write8(port, value);
    return true;
}

bool ReadMouseByte(Ports& ports, uint8_t* value, uint32_t limit = DevicePollLimit)
{
    for (uint32_t attempt = 0; attempt < limit; ++attempt)
    {
        const uint8_t status = ports.Read8(CommandPort);
        if ((status & StatusOutputFull) == 0)
        {
            continue;
        }
        const uint8_t byte = ports.Read8(DataPort);
        // Keys typed meanwhile are dropped.
        if ((status & StatusAuxiliaryData) != 0)
        {
            *value = byte;
            return true;
        }
    }
    return false;
}

bool MouseCommand(Ports& ports, uint8_t command)
{
    uint8_t answer = 0;
    return Send(ports, CommandPort, WriteSecondPortCommand) && Send(ports, DataPort, command) &&
           ReadMouseByte(ports, &answer) && answer == Acknowledge;
}

// A Synaptics argument travels as four 2-bit resolutions after "set scaling 1:1".
bool SendSliced(Ports& ports, uint8_t value)
{
    if (!MouseCommand(ports, MouseSetScaling))
    {
        return false;
    }
    for (int shift = 6; shift >= 0; shift -= 2)
    {
        if (!MouseCommand(ports, MouseSetResolution) ||
            !MouseCommand(ports, static_cast<uint8_t>((value >> shift) & 3)))
        {
            return false;
        }
    }
    return true;
}

bool SynapticsQuery(Ports& ports, uint8_t query, uint8_t (&answer)[3])
{
    return SendSliced(ports, query) && MouseCommand(ports, MouseStatusRequest) &&
           ReadMouseByte(ports, &answer[0]) && ReadMouseByte(ports, &answer[1]) &&
           ReadMouseByte(ports, &answer[2]);
}

bool HasPassThrough(Ports& ports, Synaptics::Queries* queries)
{
    return SynapticsQuery(ports, SynapticsIdentify, queries->identity) &&
           queries->identity[1] == SynapticsMagic &&
           SynapticsQuery(ports, SynapticsCapabilities, queries->capabilities) &&
           (queries->capabilities[2] & SynapticsPassThrough) != 0;
}

bool QueryGeometry(Ports& ports, Synaptics::Queries* queries)
{
    const uint32_t extended = Synaptics::ExtendedQueries(*queries);
    return SynapticsQuery(ports, SynapticsResolution, queries->resolution) &&
           (extended < 1 || SynapticsQuery(ports, SynapticsExtendedModel, queries->extended)) &&
           (extended < 4 || SynapticsQuery(ports, SynapticsContinued, queries->continued)) &&
           (!Synaptics::HasMaxDimensions(*queries) ||
            SynapticsQuery(ports, SynapticsMaxDimensions, queries->max_dimensions)) &&
           (!Synaptics::HasMinDimensions(*queries) ||
            SynapticsQuery(ports, SynapticsMinDimensions, queries->min_dimensions));
}

// A pad or the device behind it may be streaming, so bytes before the acknowledge are skipped.
bool SendThroughStream(Ports& ports, uint8_t command)
{
    if (!Send(ports, CommandPort, WriteSecondPortCommand) || !Send(ports, DataPort, command))
    {
        return false;
    }
    uint8_t answer = 0;
    // Only the first byte gets the device's whole time: a stream has no long gaps.
    uint32_t limit = DevicePollLimit;
    for (uint32_t count = 0; count < FlushLimit && ReadMouseByte(ports, &answer, limit); ++count)
    {
        if (answer == Acknowledge)
        {
            return true;
        }
        limit = PollLimit;
    }
    return false;
}

// A warm reboot does not power-cycle the pad: it keeps its mode and goes on reporting.
bool ResetMouse(Ports& ports)
{
    (void)SendThroughStream(ports, MouseDisableReporting);
    // The self-test result and the device ID follow the acknowledge.
    uint8_t answer = 0;
    return SendThroughStream(ports, MouseReset) && ReadMouseByte(ports, &answer) &&
           ReadMouseByte(ports, &answer);
}

bool SetSynapticsMode(Ports& ports, uint8_t mode)
{
    return SendSliced(ports, mode) && MouseCommand(ports, MouseSetSampleRate) &&
           MouseCommand(ports, SynapticsSetMode);
}

bool StartReporting(Ports& ports)
{
    return MouseCommand(ports, MouseSetDefaults) && MouseCommand(ports, MouseEnableReporting);
}

} // namespace

bool WaitForInputEmpty(Ports& ports)
{
    for (uint32_t attempt = 0; attempt < PollLimit; ++attempt)
    {
        if ((ports.Read8(CommandPort) & StatusInputFull) == 0)
        {
            return true;
        }
    }
    return false;
}

bool Flush(Ports& ports, uint32_t* flushed)
{
    for (uint32_t count = 0; count <= FlushLimit; ++count)
    {
        if ((ports.Read8(CommandPort) & StatusOutputFull) == 0)
        {
            *flushed = count;
            return true;
        }
        if (count < FlushLimit)
        {
            (void)ports.Read8(DataPort);
        }
    }
    *flushed = FlushLimit;
    return false;
}

Mouse EnableMouse(Ports& ports, Synaptics::Queries* touchpad)
{
    // Read before the port is enabled, so no byte of the device is taken for the configuration.
    if (!Send(ports, CommandPort, ReadConfigCommand) || !WaitForOutput(ports))
    {
        return Mouse::None;
    }
    const auto wanted = static_cast<uint8_t>((ports.Read8(DataPort) | ConfigSecondPortInterrupt) &
                                             ~ConfigSecondPortClockDisabled);
    if (!Send(ports, CommandPort, WriteConfigCommand) || !Send(ports, DataPort, wanted) ||
        !Send(ports, CommandPort, EnableSecondPortCommand))
    {
        return Mouse::None;
    }
    // A device that does not take the reset may still serve as a mouse.
    (void)ResetMouse(ports);
    if (!StartReporting(ports))
    {
        return Mouse::None;
    }
    Synaptics::Queries queries;
    const bool pass_through = HasPassThrough(ports, &queries);
    bool absolute = touchpad != nullptr && Synaptics::SupportsAbsolute(queries) &&
                    QueryGeometry(ports, &queries);
    // The queries changed the resolution and scaling.
    if (!StartReporting(ports))
    {
        return Mouse::None;
    }
    // The device behind the pad stays silent until it is told to report, through the pad.
    const bool guest = pass_through && SendSliced(ports, MouseEnableReporting) &&
                       MouseCommand(ports, MouseSetSampleRate) &&
                       MouseCommand(ports, SynapticsToGuest);
    absolute = absolute && (guest || !pass_through);
    if (absolute && !(SendThroughStream(ports, MouseDisableReporting) &&
                      SetSynapticsMode(ports, SynapticsAbsoluteMode) &&
                      MouseCommand(ports, MouseEnableReporting)))
    {
        absolute = false;
        // The pad may have taken the mode before the failure.
        (void)SetSynapticsMode(ports, SynapticsRelativeMode);
        if (!StartReporting(ports))
        {
            return Mouse::None;
        }
    }
    if (touchpad != nullptr)
    {
        queries.absolute = absolute;
        *touchpad = queries;
    }
    return guest ? Mouse::PassThrough : Mouse::Plain;
}

void Quiesce(Ports& ports, bool mouse)
{
    uint32_t flushed;
    (void)Send(ports, CommandPort, DisableFirstPortCommand);
    (void)Flush(ports, &flushed);
    if (mouse)
    {
        (void)ResetMouse(ports);
        (void)Flush(ports, &flushed);
    }
    (void)Send(ports, CommandPort, EnableFirstPortCommand);
}

bool MouseDecoder::Feed(uint8_t byte, MouseMotion* motion)
{
    // Bit 3 of the first byte is always set; skipping others resynchronises after a lost byte.
    if (count_ == 0 && (byte & 0x08U) == 0)
    {
        return false;
    }
    bytes_[count_++] = byte;
    if (count_ < 3)
    {
        return false;
    }
    count_ = 0;
    const uint8_t flags = bytes_[0];
    const bool overflow = (flags & 0xC0U) != 0;
    // The ninth, sign bits of both movements are in the first byte; the device counts y upwards.
    const int32_t x = bytes_[1] - ((flags & 0x10U) != 0 ? 256 : 0);
    const int32_t y = bytes_[2] - ((flags & 0x20U) != 0 ? 256 : 0);
    *motion = {overflow ? 0 : x, overflow ? 0 : -y, static_cast<uint8_t>(flags & 0x07U)};
    return true;
}

Setup Configure(Ports& ports)
{
    Setup setup = {Status::TimedOut, 0, 0, 0};
    if (ports.Read8(CommandPort) == StatusNoController)
    {
        setup.status = Status::NoController;
        return setup;
    }
    // Both devices may be sending, left so by an earlier boot; the caller enables them again.
    if (!Send(ports, CommandPort, DisableFirstPortCommand) ||
        !Send(ports, CommandPort, DisableSecondPortCommand) || !Flush(ports, &setup.flushed) ||
        !WaitForInputEmpty(ports))
    {
        return setup;
    }
    ports.Write8(CommandPort, ReadConfigCommand);
    if (!WaitForOutput(ports))
    {
        return setup;
    }
    setup.original = ports.Read8(DataPort);
    const auto wanted =
        static_cast<uint8_t>((setup.original | ConfigFirstPortInterrupt | ConfigTranslation) &
                             ~ConfigFirstPortClockDisabled);
    if (!WaitForInputEmpty(ports))
    {
        return setup;
    }
    ports.Write8(CommandPort, WriteConfigCommand);
    if (!WaitForInputEmpty(ports))
    {
        return setup;
    }
    ports.Write8(DataPort, wanted);
    setup.config = wanted;
    setup.status = Status::Ready;
    return setup;
}

} // namespace FeatherOS::Arch::X86_64::I8042
