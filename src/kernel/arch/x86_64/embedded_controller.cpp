#include "embedded_controller.h"

#include "kernel/string/format.h"

namespace FeatherOS::Arch::X86_64::EmbeddedController
{
namespace
{

constexpr uint8_t StatusOutputFull = 1U << 0;
constexpr uint8_t StatusInputFull = 1U << 1;
constexpr uint8_t CommandRead = 0x80;
constexpr uint8_t CommandWrite = 0x81;
constexpr uint8_t RegisterAc = 0x46;
constexpr uint8_t AcOnline = 1U << 4;
constexpr uint8_t RegisterBank = 0x81;
constexpr uint8_t RegisterWindow = 0xA0;
constexpr uint8_t BatteryPresent = 1U << 7;
constexpr uint8_t BatteryCharging = 0x20;
constexpr uint8_t BatteryDischarging = 0x40;
constexpr uint8_t BatteryStateMask = 0x07;
constexpr uint8_t BatteryNotReady = 7;
constexpr uint16_t ModeCentiwattHours = 1U << 15;
constexpr uint8_t BankStatus = 0;
constexpr uint8_t BankMode = 1;
constexpr uint8_t BankDesign = 2;
constexpr uint8_t BankSecondBase = 0x10;
constexpr uint32_t EcdtControlOffset = 36;
constexpr uint32_t EcdtDataOffset = 48;
constexpr uint32_t EcdtMinimumLength = 61;
constexpr uint8_t SpaceSystemIo = 1;
constexpr uint32_t GenericAddressSize = 12;

bool WaitInputEmpty(Bus& bus)
{
    const uint64_t start = bus.NowMicroseconds();
    while ((bus.ReadStatus() & StatusInputFull) != 0)
    {
        if (bus.NowMicroseconds() - start > WaitLimitMicroseconds)
        {
            return false;
        }
    }
    return true;
}

bool WaitOutputFull(Bus& bus)
{
    const uint64_t start = bus.NowMicroseconds();
    while ((bus.ReadStatus() & StatusOutputFull) == 0)
    {
        if (bus.NowMicroseconds() - start > WaitLimitMicroseconds)
        {
            return false;
        }
    }
    return true;
}

void Drain(Bus& bus)
{
    for (uint32_t count = 0; count < 16 && (bus.ReadStatus() & StatusOutputFull) != 0; ++count)
    {
        bus.ReadData();
    }
}

bool ReadWord(Bus& bus, uint8_t offset, uint16_t* value)
{
    uint8_t low;
    uint8_t high;
    if (!ReadByte(bus, static_cast<uint8_t>(RegisterWindow + offset), &low) ||
        !ReadByte(bus, static_cast<uint8_t>(RegisterWindow + offset + 1), &high))
    {
        return false;
    }
    *value = static_cast<uint16_t>(low | (high << 8));
    return true;
}

bool SelectBank(Bus& bus, uint8_t bank)
{
    return WriteByte(bus, RegisterBank, bank);
}

bool ReadBattery(Bus& bus, uint32_t index, Battery* battery)
{
    const uint8_t base = index == 0 ? 0 : BankSecondBase;
    uint8_t status;
    if (!ReadByte(bus, static_cast<uint8_t>(0x38 + index), &status))
    {
        return false;
    }
    *battery = {};
    battery->status = status;
    battery->present = (status & BatteryPresent) != 0;
    if (!battery->present)
    {
        battery->valid = true;
        return true;
    }
    if (!SelectBank(bus, base | BankMode) || !ReadWord(bus, 0, &battery->mode) ||
        !SelectBank(bus, base | BankStatus) || !ReadWord(bus, 0, &battery->remaining_raw) ||
        !ReadWord(bus, 2, &battery->full_raw) ||
        !ReadWord(bus, 8, reinterpret_cast<uint16_t*>(&battery->current_ma)) ||
        !ReadWord(bus, 10, &battery->voltage_mv) || !SelectBank(bus, base | BankDesign) ||
        !ReadWord(bus, 0, &battery->design_raw) || !ReadWord(bus, 2, &battery->design_voltage_mv))
    {
        return false;
    }
    battery->valid = true;
    return true;
}

uint32_t Scale(const Battery& battery, uint16_t raw)
{
    if ((battery.mode & ModeCentiwattHours) != 0)
    {
        return static_cast<uint32_t>(raw) * 10;
    }
    return static_cast<uint32_t>(static_cast<uint64_t>(raw) * battery.voltage_mv / 1000);
}

void HexDigits(uint32_t value, uint32_t digits, char* text)
{
    for (uint32_t index = 0; index < digits; ++index)
    {
        const uint32_t nibble = (value >> (4 * (digits - 1 - index))) & 0xF;
        text[index] = static_cast<char>(nibble < 10 ? '0' + nibble : 'a' + nibble - 10);
    }
    text[digits] = '\0';
}

size_t Length(const char* text)
{
    size_t length = 0;
    while (text[length] != '\0')
    {
        ++length;
    }
    return length;
}

size_t Finish(bool ok, char* buffer)
{
    if (!ok)
    {
        buffer[0] = '\0';
    }
    return Length(buffer);
}

} // namespace

bool ParseEcdt(const uint8_t* table, uint32_t length, Ports* ports)
{
    if (table == nullptr || length < EcdtMinimumLength)
    {
        return false;
    }
    const uint8_t* control = table + EcdtControlOffset;
    const uint8_t* data = table + EcdtDataOffset;
    if (control[0] != SpaceSystemIo || data[0] != SpaceSystemIo)
    {
        return false;
    }
    uint64_t control_address = 0;
    uint64_t data_address = 0;
    for (uint32_t byte = 0; byte < 8; ++byte)
    {
        control_address |= static_cast<uint64_t>(control[4 + byte]) << (8 * byte);
        data_address |= static_cast<uint64_t>(data[4 + byte]) << (8 * byte);
    }
    static_assert(EcdtDataOffset == EcdtControlOffset + GenericAddressSize);
    if (control_address > 0xFFFF || data_address > 0xFFFF)
    {
        return false;
    }
    ports->command = static_cast<uint16_t>(control_address);
    ports->data = static_cast<uint16_t>(data_address);
    return true;
}

bool ReadByte(Bus& bus, uint8_t address, uint8_t* value)
{
    Drain(bus);
    if (!WaitInputEmpty(bus))
    {
        return false;
    }
    bus.WriteCommand(CommandRead);
    if (!WaitInputEmpty(bus))
    {
        return false;
    }
    bus.WriteData(address);
    if (!WaitOutputFull(bus))
    {
        return false;
    }
    *value = bus.ReadData();
    return true;
}

bool WriteByte(Bus& bus, uint8_t address, uint8_t value)
{
    if (address != RegisterBank)
    {
        return false;
    }
    Drain(bus);
    if (!WaitInputEmpty(bus))
    {
        return false;
    }
    bus.WriteCommand(CommandWrite);
    if (!WaitInputEmpty(bus))
    {
        return false;
    }
    bus.WriteData(address);
    if (!WaitInputEmpty(bus))
    {
        return false;
    }
    bus.WriteData(value);
    return WaitInputEmpty(bus);
}

void Read(Bus& bus, Snapshot* snapshot)
{
    *snapshot = {};
    uint8_t ac;
    if (ReadByte(bus, RegisterAc, &ac))
    {
        snapshot->ac_valid = true;
        snapshot->ac_online = (ac & AcOnline) != 0;
    }
    for (uint32_t index = 0; index < BatteryCount; ++index)
    {
        if (!ReadBattery(bus, index, &snapshot->batteries[index]))
        {
            snapshot->batteries[index].valid = false;
        }
    }
    // Leave the window on battery 0 as the firmware's own code expects.
    SelectBank(bus, 0);
}

Derived Derive(const Battery& battery)
{
    Derived derived = {};
    if (!battery.present || !battery.valid ||
        (battery.status & BatteryStateMask) == BatteryNotReady)
    {
        return derived;
    }
    derived.voltage_mv = battery.voltage_mv;
    derived.remaining_mwh = Scale(battery, battery.remaining_raw);
    derived.full_mwh = Scale(battery, battery.full_raw);
    derived.design_mwh = Scale(battery, battery.design_raw);
    const bool charging = (battery.status & BatteryCharging) != 0;
    const bool discharging = !charging && (battery.status & BatteryDischarging) != 0;
    uint32_t milliamps = 0;
    if (battery.current_ma < 0)
    {
        milliamps =
            discharging ? static_cast<uint32_t>(-static_cast<int32_t>(battery.current_ma)) : 0;
    }
    else if (charging)
    {
        milliamps = static_cast<uint32_t>(battery.current_ma);
    }
    derived.rate_mw =
        static_cast<uint32_t>(static_cast<uint64_t>(milliamps) * battery.voltage_mv / 1000);
    if (derived.full_mwh == 0)
    {
        return derived;
    }
    const uint64_t percent = static_cast<uint64_t>(derived.remaining_mwh) * 100 / derived.full_mwh;
    derived.percent = percent > 100 ? 100 : static_cast<uint32_t>(percent);
    derived.state = charging ? State::Charging : discharging ? State::Discharging : State::Full;
    return derived;
}

const char* StateName(State state)
{
    switch (state)
    {
    case State::Charging:
        return "charging";
    case State::Discharging:
        return "discharging";
    case State::Full:
        return "full";
    case State::Unknown:
        break;
    }
    return "unknown";
}

size_t Format(const Snapshot* snapshot, char* buffer, size_t capacity)
{
    if (capacity == 0)
    {
        return 0;
    }
    buffer[0] = '\0';
    if (snapshot == nullptr)
    {
        return Finish(String::FormatTo(buffer, capacity, "absent\n"), buffer);
    }
    size_t length = 0;
    if (!String::FormatTo(buffer, capacity, "ac {}\n", snapshot->ac_online ? 1U : 0U))
    {
        return Finish(false, buffer);
    }
    length = Length(buffer);
    for (uint32_t index = 0; index < BatteryCount; ++index)
    {
        const Battery& battery = snapshot->batteries[index];
        const Derived derived = Derive(battery);
        if (!String::FormatTo(
                buffer + length, capacity - length,
                "battery {} present {} state {} percent {} remaining_mwh {} full_mwh {} rate_mw {} "
                "voltage_mv {}\n",
                index, battery.present ? 1U : 0U, StateName(derived.state), derived.percent,
                derived.remaining_mwh, derived.full_mwh, derived.rate_mw, derived.voltage_mv))
        {
            buffer[length] = '\0';
            break;
        }
        length += Length(buffer + length);
    }
    return length;
}

size_t FormatBootLine(const Snapshot& snapshot, uint32_t index, char* buffer, size_t capacity)
{
    if (capacity == 0)
    {
        return 0;
    }
    const Battery& battery = snapshot.batteries[index];
    char status[3];
    char mode[5];
    HexDigits(battery.status, 2, status);
    HexDigits(battery.mode, 4, mode);
    bool ok;
    if (!battery.valid)
    {
        ok = String::FormatTo(buffer, capacity, "EC: BAT{} unreadable", index);
    }
    else if (!battery.present)
    {
        ok = String::FormatTo(buffer, capacity, "EC: BAT{} absent", index);
    }
    else
    {
        ok = String::FormatTo(
            buffer, capacity,
            "EC: BAT{} remaining {} full {} design {} mV {} mA {} status 0x{} mode 0x{} AC {}",
            index, battery.remaining_raw, battery.full_raw, battery.design_raw, battery.voltage_mv,
            battery.current_ma, status, mode, snapshot.ac_online ? 1U : 0U);
    }
    return Finish(ok, buffer);
}

} // namespace FeatherOS::Arch::X86_64::EmbeddedController
