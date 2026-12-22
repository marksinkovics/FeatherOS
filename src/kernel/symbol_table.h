#ifndef FEATHEROS_SYMBOL_TABLE_H
#define FEATHEROS_SYMBOL_TABLE_H

#include <stddef.h>
#include <stdint.h>

namespace FeatherOS::Symbols
{

constexpr uint32_t Magic = 0x4D595346;
constexpr size_t SymbolTableCapacity = 768 * 1024;

// The layout tools/embed_symbols.py writes into the reserved slot after the link.
struct Header
{
    uint32_t magic;
    uint32_t count;
    uint64_t base;
    uint32_t strings_offset;
    uint32_t reserved;
};

struct Entry
{
    uint32_t address_offset;
    uint32_t size;
    uint32_t name_offset;
};

// False when the table is empty, malformed or has no symbol covering the address. Every offset is
// checked against size, so a corrupt table cannot send the lookup out of bounds.
bool Lookup(const uint8_t* table, size_t size, uint64_t address, const char** name,
            uint64_t* offset);

// Lookup in the kernel's own table.
bool LookupKernel(uint64_t address, const char** name, uint64_t* offset);

} // namespace FeatherOS::Symbols

extern "C" const uint8_t feather_symbol_table[FeatherOS::Symbols::SymbolTableCapacity];

#endif
