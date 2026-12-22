#include "symbol_table.h"

// A non-zero section keeps it in the file image; tools/embed_symbols.py overwrites it in place
// after the link, so the table needs no second link.
extern "C" const uint8_t feather_symbol_table[FeatherOS::Symbols::SymbolTableCapacity]
    __attribute__((section(".rodata.symbols"), used)) = {1};

namespace FeatherOS::Symbols
{

bool LookupKernel(uint64_t address, const char** name, uint64_t* offset)
{
    return Lookup(feather_symbol_table, SymbolTableCapacity, address, name, offset);
}

} // namespace FeatherOS::Symbols
