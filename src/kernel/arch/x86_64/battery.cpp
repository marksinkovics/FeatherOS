#include "kernel/arch/power.h"

#include "acpi.h"
#include "embedded_controller.h"
#include "port_io.h"

#include "kernel/klogger.h"
#include "kernel/sync/mutex.h"
#include "kernel/time/timer.h"

namespace FeatherOS::Arch::Power
{
namespace
{

namespace Ec = X86_64::EmbeddedController;

constexpr uint64_t CacheMilliseconds = 2000;

class PortBus final : public Ec::Bus
{
public:
    explicit PortBus(Ec::Ports ports) : ports(ports) {}

    uint8_t ReadStatus() override
    {
        return X86_64::PortIo::Read8(ports.command);
    }

    uint8_t ReadData() override
    {
        return X86_64::PortIo::Read8(ports.data);
    }

    void WriteCommand(uint8_t value) override
    {
        X86_64::PortIo::Write8(ports.command, value);
    }

    void WriteData(uint8_t value) override
    {
        X86_64::PortIo::Write8(ports.data, value);
    }

    // Before the timer runs the clock reads 0, so each call counts as 2 us, more than a port read.
    uint64_t NowMicroseconds() override
    {
        const uint64_t nanoseconds = Time::MonotonicNanoseconds();
        if (nanoseconds != 0)
        {
            return nanoseconds / 1000;
        }
        fallback_microseconds += 2;
        return fallback_microseconds;
    }

private:
    Ec::Ports ports;
    uint64_t fallback_microseconds = 0;
};

constinit KLogger logger;
constinit Sync::Mutex ec_lock;
bool ec_present GUARDED_BY(ec_lock) = false;
Ec::Ports ec_ports GUARDED_BY(ec_lock) = {};
bool have_snapshot GUARDED_BY(ec_lock) = false;
uint64_t snapshot_milliseconds GUARDED_BY(ec_lock) = 0;
Ec::Snapshot cached GUARDED_BY(ec_lock) = {};

} // namespace

void ProbeBattery(uint64_t acpi_rsdp_physical)
{
    const uint8_t* table =
        acpi_rsdp_physical == 0 ? nullptr : X86_64::Acpi::FindTable(acpi_rsdp_physical, "ECDT");
    Ec::Ports ports = {};
    if (table == nullptr || !Ec::ParseEcdt(table, X86_64::Acpi::Read32(table + 4), &ports) ||
        ports.command != 0x66 || ports.data != 0x62)
    {
        logger.Info("EC: not used");
        return;
    }
    Sync::MutexGuard guard(ec_lock);
    ec_ports = ports;
    ec_present = true;
    PortBus bus(ports);
    Ec::Snapshot snapshot;
    Ec::Read(bus, &snapshot);
    cached = snapshot;
    have_snapshot = true;
    snapshot_milliseconds = Time::UptimeMilliseconds();
    char line[160];
    for (uint32_t index = 0; index < Ec::BatteryCount; ++index)
    {
        if (Ec::FormatBootLine(snapshot, index, line, sizeof(line)) != 0)
        {
            logger.Info(line);
        }
    }
}

size_t FormatBattery(char* buffer, size_t capacity)
{
    Sync::MutexGuard guard(ec_lock);
    if (!ec_present)
    {
        return Ec::Format(nullptr, buffer, capacity);
    }
    const uint64_t now = Time::UptimeMilliseconds();
    if (!have_snapshot || now - snapshot_milliseconds >= CacheMilliseconds)
    {
        PortBus bus(ec_ports);
        Ec::Read(bus, &cached);
        have_snapshot = true;
        snapshot_milliseconds = now;
    }
    return Ec::Format(&cached, buffer, capacity);
}

} // namespace FeatherOS::Arch::Power
