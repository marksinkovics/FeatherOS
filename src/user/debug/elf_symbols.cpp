#include "user/debug/elf_symbols.h"

#include <algorithm>
#include <string.h>

namespace FeatherOS::Debug
{

namespace
{

struct Header
{
    uint8_t identification[16];
    uint16_t type;
    uint16_t machine;
    uint32_t version;
    uint64_t entry;
    uint64_t program_offset;
    uint64_t section_offset;
    uint32_t flags;
    uint16_t header_size;
    uint16_t program_size;
    uint16_t program_count;
    uint16_t section_size;
    uint16_t section_count;
    uint16_t name_index;
};

struct Section
{
    uint32_t name;
    uint32_t type;
    uint64_t flags;
    uint64_t address;
    uint64_t offset;
    uint64_t size;
    uint32_t link;
    uint32_t info;
    uint64_t alignment;
    uint64_t entry_size;
};

struct RawSymbol
{
    uint32_t name;
    uint8_t info;
    uint8_t other;
    uint16_t section;
    uint64_t value;
    uint64_t size;
};

constexpr uint32_t SectionSymbolTable = 2;
constexpr uint8_t SymbolFunction = 2;
constexpr uint8_t SymbolNoType = 0;

bool Inside(uint64_t offset, uint64_t length, size_t size)
{
    return offset <= size && length <= size - offset;
}

} // namespace

bool SymbolTable::Load(const uint8_t* image, size_t size)
{
    symbols_.clear();
    dropped_ = 0;
    Header header;
    if (size < sizeof(header))
    {
        return false;
    }
    memcpy(&header, image, sizeof(header));
    if (memcmp(header.identification,
               "\x7f"
               "ELF",
               4) != 0 ||
        header.identification[4] != 2 || header.identification[5] != 1 ||
        header.section_size != sizeof(Section) ||
        !Inside(header.section_offset,
                static_cast<uint64_t>(header.section_count) * sizeof(Section), size))
    {
        return false;
    }
    for (uint32_t index = 0; index < header.section_count; ++index)
    {
        Section section;
        memcpy(&section, image + header.section_offset + index * sizeof(Section), sizeof(section));
        if (section.type != SectionSymbolTable)
        {
            continue;
        }
        Section strings;
        if (section.link >= header.section_count || section.entry_size != sizeof(RawSymbol))
        {
            return false;
        }
        memcpy(&strings, image + header.section_offset + section.link * sizeof(Section),
               sizeof(strings));
        if (!Inside(section.offset, section.size, size) ||
            !Inside(strings.offset, strings.size, size))
        {
            return false;
        }
        // Functions first, so the cap drops data labels before code.
        for (const bool functions : {true, false})
        {
            for (uint64_t at = 0; at + sizeof(RawSymbol) <= section.size; at += sizeof(RawSymbol))
            {
                RawSymbol raw;
                memcpy(&raw, image + section.offset + at, sizeof(raw));
                const uint8_t type = raw.info & 0xF;
                if (raw.section == 0 || raw.name >= strings.size ||
                    (type != SymbolFunction && !(type == SymbolNoType && raw.size != 0)) ||
                    (type == SymbolFunction) != functions)
                {
                    continue;
                }
                if (symbols_.size() >= MaximumSymbols)
                {
                    ++dropped_;
                    continue;
                }
                const char* text = reinterpret_cast<const char*>(image + strings.offset) + raw.name;
                const size_t length =
                    strnlen(text, std::min<size_t>(strings.size - raw.name, MaximumNameLength));
                symbols_.push_back({std::string(text, length), raw.value, raw.size});
            }
        }
    }
    symbols_.shrink_to_fit();
    std::stable_sort(symbols_.begin(), symbols_.end(), [](const Symbol& left, const Symbol& right)
                     { return left.address < right.address; });
    return true;
}

const Symbol* SymbolTable::Find(const std::string& name) const
{
    for (const Symbol& symbol : symbols_)
    {
        if (symbol.name == name)
        {
            return &symbol;
        }
    }
    return nullptr;
}

const Symbol* SymbolTable::Lookup(uint64_t address) const
{
    auto after = std::upper_bound(symbols_.begin(), symbols_.end(), address,
                                  [](uint64_t value, const Symbol& symbol)
                                  { return value < symbol.address; });
    if (after == symbols_.begin())
    {
        return nullptr;
    }
    const Symbol* best = &*(after - 1);
    if (best->size != 0 && address >= best->address + best->size)
    {
        return nullptr;
    }
    return best;
}

} // namespace FeatherOS::Debug
