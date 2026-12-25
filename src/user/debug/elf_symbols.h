#ifndef FEATHEROS_USER_DEBUG_ELF_SYMBOLS_H
#define FEATHEROS_USER_DEBUG_ELF_SYMBOLS_H

#include <stddef.h>
#include <stdint.h>
#include <string>
#include <vector>

namespace FeatherOS::Debug
{

struct Symbol
{
    std::string name;
    uint64_t address;
    uint64_t size;
};

// The function symbols of an ELF64 little-endian file's .symtab, with link-time addresses.
class SymbolTable
{
public:
    // False for anything that is not ELF64, or whose section tables lie outside the file; a file
    // without a .symtab loads as an empty table.
    bool Load(const uint8_t* image, size_t size);

    const Symbol* Find(const std::string& name) const;
    // The symbol that contains address, or the nearest one below it when it has no size.
    const Symbol* Lookup(uint64_t address) const;
    size_t Count() const
    {
        return symbols_.size();
    }

private:
    std::vector<Symbol> symbols_;
};

} // namespace FeatherOS::Debug

#endif
