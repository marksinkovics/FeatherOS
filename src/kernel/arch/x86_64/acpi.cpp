#include "acpi.h"

#include "acpi_tables.h"
#include "calibration.h"

#include "kernel/memory/device_memory.h"

#include <stddef.h>

namespace FeatherOS::Arch::X86_64::Acpi
{
namespace
{

constexpr uint32_t BootArchitectureOffset = 109;
// Before revision 3 the same bytes hold other fields.
constexpr uint8_t FadtWithBootArchitecture = 3;
constexpr uint32_t BootArchitectureEnd = BootArchitectureOffset + 2;

uint64_t root_pointer = 0;
uint16_t pm_timer_port = 0;
bool pm_timer_wide = false;
bool boot_architecture_known = false;
uint16_t boot_architecture = 0;

class DeviceTableMemory final : public TableMemory
{
public:
    const uint8_t* Map(uint64_t physical, uint32_t length) override
    {
        return reinterpret_cast<const uint8_t*>(Memory::MapDevice(physical, length));
    }
};

TableList listed_tables = {};

} // namespace

uint32_t Read32(const uint8_t* bytes)
{
    return ReadLittle32(bytes);
}

uint64_t Read64(const uint8_t* bytes)
{
    return ReadLittle64(bytes);
}

// The firmware's tables are outside the HHDM, so each is mapped through the device window.
const uint8_t* MapTable(uint64_t physical_address, const char* signature)
{
    DeviceTableMemory memory;
    return CheckedTable(memory, physical_address, signature).bytes;
}

const uint8_t* FindTable(uint64_t rsdp_physical, const char* signature)
{
    DeviceTableMemory memory;
    const Table root = RootTable(memory, rsdp_physical);
    if (root.bytes == nullptr)
    {
        return nullptr;
    }
    const bool extended = root.bytes[0] == 'X';
    const uint32_t entry_size = extended ? 8 : 4;
    const uint32_t entry_count = (root.length - TableHeaderSize) / entry_size;
    for (uint32_t index = 0; index < entry_count; ++index)
    {
        const uint8_t* entry =
            root.bytes + TableHeaderSize + static_cast<size_t>(index) * entry_size;
        const uint8_t* table = MapTable(extended ? Read64(entry) : Read32(entry), signature);
        if (table != nullptr)
        {
            return table;
        }
    }
    return nullptr;
}

void RecordTables(uint64_t rsdp_physical)
{
    DeviceTableMemory memory;
    ListTables(memory, rsdp_physical, &listed_tables);
}

uint64_t CopyRecordedTables(uint8_t* buffer, uint64_t capacity)
{
    return CopyTables(listed_tables, buffer, capacity);
}

void RecordFadt(const uint8_t* fadt)
{
    Calibration::PmTimerFromFadt(fadt, &pm_timer_port, &pm_timer_wide);
    boot_architecture_known =
        fadt[8] >= FadtWithBootArchitecture && Read32(fadt + 4) >= BootArchitectureEnd;
    boot_architecture = boot_architecture_known
                            ? static_cast<uint16_t>(fadt[BootArchitectureOffset] |
                                                    (fadt[BootArchitectureOffset + 1] << 8))
                            : 0;
}

bool BootArchitectureFlags(uint16_t* flags)
{
    *flags = boot_architecture;
    return boot_architecture_known;
}

void SetRootPointer(uint64_t rsdp_physical)
{
    root_pointer = rsdp_physical;
}

uint64_t RootPointer()
{
    return root_pointer;
}

bool PmTimer(uint16_t* port, bool* wide)
{
    *port = pm_timer_port;
    *wide = pm_timer_wide;
    return pm_timer_port != 0;
}

} // namespace FeatherOS::Arch::X86_64::Acpi
