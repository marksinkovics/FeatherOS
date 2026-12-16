#ifndef FEATHEROS_X86_64_EMBEDDED_CONTROLLER_H
#define FEATHEROS_X86_64_EMBEDDED_CONTROLLER_H

#include <stddef.h>
#include <stdint.h>

// Reading a ThinkPad's battery through its ACPI embedded controller, read-only apart from the
// bank select (docs/design/t480-ec.md). Nothing here touches hardware: a bus does.
namespace FeatherOS::Arch::X86_64::EmbeddedController
{

constexpr uint32_t WaitLimitMicroseconds = 50 * 1000;
constexpr uint32_t BatteryCount = 2;

class Bus
{
public:
    virtual uint8_t ReadStatus() = 0;
    virtual uint8_t ReadData() = 0;
    virtual void WriteCommand(uint8_t value) = 0;
    virtual void WriteData(uint8_t value) = 0;
    // Monotonic; each call may advance it, so a wait on a dead controller ends.
    virtual uint64_t NowMicroseconds() = 0;

protected:
    Bus() = default;
    ~Bus() = default;
    Bus(const Bus&) = default;
    Bus& operator=(const Bus&) = default;
};

struct Ports
{
    uint16_t command;
    uint16_t data;
};

// The ECDT's control and data ports; false for a table that is short or not in I/O space.
bool ParseEcdt(const uint8_t* table, uint32_t length, Ports* ports);

bool ReadByte(Bus& bus, uint8_t address, uint8_t* value);
bool WriteByte(Bus& bus, uint8_t address, uint8_t value);

enum class State : uint8_t
{
    Unknown,
    Charging,
    Discharging,
    Full,
};

struct Battery
{
    bool present;
    // The status byte and the banked registers were read.
    bool valid;
    uint8_t status;
    uint16_t remaining_raw;
    uint16_t full_raw;
    int16_t current_ma;
    uint16_t voltage_mv;
    uint16_t design_raw;
    uint16_t design_voltage_mv;
    uint16_t mode;
};

struct Snapshot
{
    bool ac_valid;
    bool ac_online;
    Battery batteries[BatteryCount];
};

void Read(Bus& bus, Snapshot* snapshot);

struct Derived
{
    State state;
    uint32_t percent;
    uint32_t remaining_mwh;
    uint32_t full_mwh;
    uint32_t design_mwh;
    uint32_t rate_mw;
    uint32_t voltage_mv;
};

Derived Derive(const Battery& battery);
const char* StateName(State state);

// /proc/battery text; returns its length. A null snapshot is "absent".
size_t Format(const Snapshot* snapshot, char* buffer, size_t capacity);
// One boot log line for battery index, raw values.
size_t FormatBootLine(const Snapshot& snapshot, uint32_t index, char* buffer, size_t capacity);

} // namespace FeatherOS::Arch::X86_64::EmbeddedController

#endif
