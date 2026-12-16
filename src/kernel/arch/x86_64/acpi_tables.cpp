#include "acpi_tables.h"

#include <stddef.h>

namespace FeatherOS::Arch::X86_64::Acpi
{
namespace
{

constexpr uint32_t RsdpLength = 20;
constexpr uint32_t ExtendedRsdpLength = 36;
constexpr uint32_t FadtDsdtOffset = 40;
constexpr uint32_t FadtExtendedDsdtOffset = 140;

bool SignatureIs(const uint8_t* bytes, const char* signature)
{
    for (uint32_t index = 0; index < 4; ++index)
    {
        if (bytes[index] != static_cast<uint8_t>(signature[index]))
        {
            return false;
        }
    }
    return true;
}

bool PrintableSignature(const uint8_t* bytes)
{
    for (uint32_t index = 0; index < 4; ++index)
    {
        if (bytes[index] < 0x20 || bytes[index] > 0x7E)
        {
            return false;
        }
    }
    return true;
}

bool Listed(const TableList& list, uint64_t physical)
{
    for (uint32_t index = 0; index < list.count; ++index)
    {
        if (list.addresses[index] == physical)
        {
            return true;
        }
    }
    return false;
}

void Add(TableList* list, uint64_t physical, const Table& table)
{
    if (table.bytes == nullptr || list->count >= MaximumTables || Listed(*list, physical))
    {
        return;
    }
    list->tables[list->count] = table;
    list->addresses[list->count] = physical;
    ++list->count;
}

} // namespace

uint32_t ReadLittle32(const uint8_t* bytes)
{
    return static_cast<uint32_t>(bytes[0]) | (static_cast<uint32_t>(bytes[1]) << 8) |
           (static_cast<uint32_t>(bytes[2]) << 16) | (static_cast<uint32_t>(bytes[3]) << 24);
}

uint64_t ReadLittle64(const uint8_t* bytes)
{
    return static_cast<uint64_t>(ReadLittle32(bytes)) |
           (static_cast<uint64_t>(ReadLittle32(bytes + 4)) << 32);
}

bool SumsToZero(const uint8_t* bytes, uint32_t length)
{
    uint8_t sum = 0;
    for (uint32_t index = 0; index < length; ++index)
    {
        sum = static_cast<uint8_t>(sum + bytes[index]);
    }
    return sum == 0;
}

Table CheckedTable(TableMemory& memory, uint64_t physical, const char* signature)
{
    if (physical == 0)
    {
        return {};
    }
    const uint8_t* header = memory.Map(physical, TableHeaderSize);
    if (header == nullptr || !PrintableSignature(header) ||
        (signature != nullptr && !SignatureIs(header, signature)))
    {
        return {};
    }
    const uint32_t length = ReadLittle32(header + 4);
    if (length < TableHeaderSize || length > MaximumTableLength)
    {
        return {};
    }
    const uint8_t* table = memory.Map(physical, length);
    if (table == nullptr || !SumsToZero(table, length))
    {
        return {};
    }
    return {table, length};
}

Table RootTable(TableMemory& memory, uint64_t rsdp_physical)
{
    if (rsdp_physical == 0)
    {
        return {};
    }
    const uint8_t* rsdp = memory.Map(rsdp_physical, RsdpLength);
    constexpr char RsdpSignature[] = "RSD PTR ";
    if (rsdp == nullptr || !SignatureIs(rsdp, RsdpSignature) ||
        !SignatureIs(rsdp + 4, RsdpSignature + 4) || !SumsToZero(rsdp, RsdpLength))
    {
        return {};
    }
    // Revision 2 added the XSDT, whose entries are 64-bit, and a length and checksum over 36 bytes.
    if (rsdp[15] >= 2)
    {
        const uint8_t* extended = memory.Map(rsdp_physical, ExtendedRsdpLength);
        if (extended != nullptr && ReadLittle32(extended + 20) >= ExtendedRsdpLength &&
            SumsToZero(extended, ExtendedRsdpLength))
        {
            const Table xsdt = CheckedTable(memory, ReadLittle64(extended + 24), "XSDT");
            if (xsdt.bytes != nullptr)
            {
                return xsdt;
            }
        }
    }
    return CheckedTable(memory, ReadLittle32(rsdp + 16), "RSDT");
}

void ListTables(TableMemory& memory, uint64_t rsdp_physical, TableList* list)
{
    list->count = 0;
    const Table root = RootTable(memory, rsdp_physical);
    if (root.bytes == nullptr)
    {
        return;
    }
    const bool extended = SignatureIs(root.bytes, "XSDT");
    // Listed under 0, which no entry may name.
    Add(list, 0, root);
    const uint32_t entry_size = extended ? 8 : 4;
    const uint32_t entry_count = (root.length - TableHeaderSize) / entry_size;
    for (uint32_t index = 0; index < entry_count; ++index)
    {
        const uint8_t* entry =
            root.bytes + TableHeaderSize + static_cast<size_t>(index) * entry_size;
        const uint64_t physical = extended ? ReadLittle64(entry) : ReadLittle32(entry);
        if (physical == 0 || Listed(*list, physical))
        {
            continue;
        }
        const Table table = CheckedTable(memory, physical, nullptr);
        Add(list, physical, table);
        if (table.bytes != nullptr && SignatureIs(table.bytes, "FACP"))
        {
            const uint64_t dsdt_physical = DsdtAddress(table);
            if (dsdt_physical != 0 && !Listed(*list, dsdt_physical))
            {
                Add(list, dsdt_physical, CheckedTable(memory, dsdt_physical, "DSDT"));
            }
        }
    }
}

uint64_t CopyTables(const TableList& list, uint8_t* buffer, uint64_t capacity)
{
    uint64_t total = 0;
    uint64_t written = 0;
    for (uint32_t index = 0; index < list.count; ++index)
    {
        const Table& table = list.tables[index];
        total += table.length;
        if (buffer == nullptr || written + table.length > capacity)
        {
            continue;
        }
        for (uint32_t byte = 0; byte < table.length; ++byte)
        {
            buffer[written + byte] = table.bytes[byte];
        }
        written += table.length;
    }
    return buffer == nullptr ? total : written;
}

uint64_t DsdtAddress(const Table& fadt)
{
    if (fadt.bytes == nullptr || fadt.length < FadtDsdtOffset + 4)
    {
        return 0;
    }
    if (fadt.length >= FadtExtendedDsdtOffset + 8)
    {
        const uint64_t extended = ReadLittle64(fadt.bytes + FadtExtendedDsdtOffset);
        if (extended != 0)
        {
            return extended;
        }
    }
    return ReadLittle32(fadt.bytes + FadtDsdtOffset);
}

} // namespace FeatherOS::Arch::X86_64::Acpi
