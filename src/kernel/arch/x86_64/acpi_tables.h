#ifndef FEATHEROS_X86_64_ACPI_TABLES_H
#define FEATHEROS_X86_64_ACPI_TABLES_H

#include <stdint.h>

// Finding and checking the firmware's ACPI tables. Every pointer and length comes from memory the
// firmware wrote, so each one is checked before it is followed: a bad table is left out, never
// trusted.
namespace FeatherOS::Arch::X86_64::Acpi
{

constexpr uint32_t TableHeaderSize = 36;
// Larger than any DSDT seen in practice; a length past it is taken for a broken header.
constexpr uint32_t MaximumTableLength = 4U * 1024 * 1024;
constexpr uint32_t MaximumTables = 64;

class TableMemory
{
public:
    // length bytes at physical, or nullptr when they cannot be mapped.
    virtual const uint8_t* Map(uint64_t physical, uint32_t length) = 0;

protected:
    TableMemory() = default;
    ~TableMemory() = default;
    TableMemory(const TableMemory&) = default;
    TableMemory& operator=(const TableMemory&) = default;
};

struct Table
{
    const uint8_t* bytes;
    uint32_t length;
};

struct TableList
{
    Table tables[MaximumTables];
    uint64_t addresses[MaximumTables];
    uint32_t count;
};

uint32_t ReadLittle32(const uint8_t* bytes);
uint64_t ReadLittle64(const uint8_t* bytes);
bool SumsToZero(const uint8_t* bytes, uint32_t length);

// The table at physical with a sane length and checksum and, unless signature is nullptr, that
// signature; nullptr otherwise.
Table CheckedTable(TableMemory& memory, uint64_t physical, const char* signature);
// The RSDT, or the XSDT when the RSDP is revision 2 or later and names one.
Table RootTable(TableMemory& memory, uint64_t rsdp_physical);
// The root table, every valid table it lists, and the DSDT the FADT names, each once.
void ListTables(TableMemory& memory, uint64_t rsdp_physical, TableList* list);
// The tables one after another into buffer, whole ones that fit; returns the bytes written, or
// for a null buffer the length they all need.
uint64_t CopyTables(const TableList& list, uint8_t* buffer, uint64_t capacity);
// The DSDT's address from a valid FADT: X_DSDT when present, else DSDT.
uint64_t DsdtAddress(const Table& fadt);

} // namespace FeatherOS::Arch::X86_64::Acpi

#endif
