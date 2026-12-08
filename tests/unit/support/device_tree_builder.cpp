#include "device_tree_builder.h"

#include <cstring>

namespace FeatherOS::Testing
{

void TreeBuilder::Begin(const char* name)
{
    Word(1);
    Text(name);
}

void TreeBuilder::End()
{
    Word(2);
}

void TreeBuilder::Cells(const char* name, const std::vector<uint32_t>& cells)
{
    Header(name, static_cast<uint32_t>(cells.size() * 4));
    for (uint32_t cell : cells)
    {
        Word(cell);
    }
}

void TreeBuilder::Flag(const char* name)
{
    Header(name, 0);
}

void TreeBuilder::String(const char* name, const char* value)
{
    Header(name, static_cast<uint32_t>(std::strlen(value) + 1));
    Text(value);
}

void TreeBuilder::Bytes(const char* name, const std::vector<uint8_t>& bytes)
{
    Header(name, static_cast<uint32_t>(bytes.size()));
    structure_.insert(structure_.end(), bytes.begin(), bytes.end());
    while (structure_.size() % 4 != 0)
    {
        structure_.push_back(0);
    }
}

std::vector<uint8_t> TreeBuilder::Finish()
{
    Word(9);
    return Assemble(structure_, strings_);
}

const std::vector<uint8_t>& TreeBuilder::Structure() const
{
    return structure_;
}

const std::string& TreeBuilder::Strings() const
{
    return strings_;
}

std::vector<uint8_t> TreeBuilder::Assemble(const std::vector<uint8_t>& structure,
                                           const std::string& strings, bool structure_last)
{
    constexpr uint32_t HeaderSize = 56;
    const auto structure_size = static_cast<uint32_t>(structure.size());
    const auto strings_size = static_cast<uint32_t>(strings.size());
    // The structure block starts on a 4-byte boundary, whatever the strings block's size.
    const uint32_t strings_padded = (strings_size + 3) & ~3U;
    const uint32_t structure_offset = structure_last ? HeaderSize + strings_padded : HeaderSize;
    const uint32_t strings_offset = structure_last ? HeaderSize : HeaderSize + structure_size;
    const uint32_t total = structure_last ? structure_offset + structure_size
                                          : strings_offset + strings_size;
    std::vector<uint8_t> blob;
    auto put = [&blob](uint32_t value)
    {
        for (int shift = 24; shift >= 0; shift -= 8)
        {
            blob.push_back(static_cast<uint8_t>(value >> shift));
        }
    };
    put(0xD00DFEED);
    put(total);
    put(structure_offset);
    put(strings_offset);
    put(40);
    put(17);
    put(16);
    put(0);
    put(strings_size);
    put(structure_size);
    for (int index = 0; index < 4; ++index)
    {
        put(0);
    }
    if (structure_last)
    {
        blob.insert(blob.end(), strings.begin(), strings.end());
        blob.resize(HeaderSize + strings_padded);
        blob.insert(blob.end(), structure.begin(), structure.end());
    }
    else
    {
        blob.insert(blob.end(), structure.begin(), structure.end());
        blob.insert(blob.end(), strings.begin(), strings.end());
    }
    return blob;
}

void TreeBuilder::Word(uint32_t value)
{
    for (int shift = 24; shift >= 0; shift -= 8)
    {
        structure_.push_back(static_cast<uint8_t>(value >> shift));
    }
}

void TreeBuilder::Text(const char* text)
{
    structure_.insert(structure_.end(), text, text + std::strlen(text) + 1);
    while (structure_.size() % 4 != 0)
    {
        structure_.push_back(0);
    }
}

void TreeBuilder::Header(const char* name, uint32_t length)
{
    auto found = name_offsets_.find(name);
    if (found == name_offsets_.end())
    {
        found = name_offsets_.emplace(name, static_cast<uint32_t>(strings_.size())).first;
        strings_.append(name, std::strlen(name) + 1);
    }
    Word(3);
    Word(length);
    Word(found->second);
}

} // namespace FeatherOS::Testing
