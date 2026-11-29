#include "kernel/arch/aarch64/device_tree.h"

#include <stddef.h>
#include <stdint.h>

namespace FeatherOS::Arch::AArch64::DeviceTree
{
namespace
{

constexpr uint32_t Magic = 0xD00DFEED;
constexpr uint32_t BeginNode = 1;
constexpr uint32_t EndNode = 2;
constexpr uint32_t Property = 3;
constexpr uint32_t NoOp = 4;
constexpr size_t HeaderSize = 40;
// The root and its children are all that is read; deeper nodes only have to be skipped.
constexpr size_t MaxDepth = 24;
// The devicetree defaults for a root without the properties.
constexpr uint32_t DefaultAddressCells = 2;
constexpr uint32_t DefaultSizeCells = 1;

struct Block
{
    const uint8_t* data;
    size_t size;
};

uint32_t ReadBigEndian32(const uint8_t* data)
{
    return (static_cast<uint32_t>(data[0]) << 24) | (static_cast<uint32_t>(data[1]) << 16) |
           (static_cast<uint32_t>(data[2]) << 8) | data[3];
}

// Whether the NUL-terminated text at data[0, limit) equals value, terminator included.
bool TextEquals(const uint8_t* data, size_t limit, const char* value)
{
    for (size_t index = 0; index < limit; ++index)
    {
        const auto expected = static_cast<uint8_t>(value[index]);
        if (data[index] != expected)
        {
            return false;
        }
        if (expected == 0)
        {
            return true;
        }
    }
    return false;
}

bool ListHolds(const uint8_t* list, size_t length, const char* value)
{
    size_t offset = 0;
    while (offset < length)
    {
        if (TextEquals(list + offset, length - offset, value))
        {
            return true;
        }
        while (offset < length && list[offset] != 0)
        {
            ++offset;
        }
        ++offset;
    }
    return false;
}

uint64_t ReadCells(const uint8_t* data, uint32_t cells)
{
    uint64_t result = 0;
    for (uint32_t index = 0; index < cells; ++index)
    {
        result = (result << 32) | ReadBigEndian32(data + static_cast<size_t>(index) * 4);
    }
    return result;
}

struct Candidate
{
    bool matches;
    bool disabled;
    size_t reg_offset;
    size_t reg_length;
    bool has_reg;
};

// The first register tuple of the candidate, read with the root's cell counts.
bool ReadRange(const Block& structure, const Candidate& node, uint32_t address_cells,
               uint32_t size_cells, Range* range)
{
    if (!node.has_reg || address_cells < 1 || address_cells > 2 || size_cells < 1 || size_cells > 2)
    {
        return false;
    }
    const size_t tuple = static_cast<size_t>(address_cells + size_cells) * 4;
    if (node.reg_length < tuple)
    {
        return false;
    }
    const uint8_t* reg = structure.data + node.reg_offset;
    const uint64_t base = ReadCells(reg, address_cells);
    const uint64_t size = ReadCells(reg + static_cast<size_t>(address_cells) * 4, size_cells);
    // A range may end exactly at the top of the address space.
    if (size != 0 && size - 1 > UINT64_MAX - base)
    {
        return false;
    }
    range->base = base;
    range->size = size;
    return true;
}

} // namespace

bool FindRange(const void* tree, const char* compatible, Range* range)
{
    const auto* bytes = static_cast<const uint8_t*>(tree);
    if (bytes == nullptr || compatible == nullptr || range == nullptr ||
        ReadBigEndian32(bytes) != Magic)
    {
        return false;
    }
    const size_t total_size = ReadBigEndian32(bytes + 4);
    if (total_size < HeaderSize)
    {
        return false;
    }
    const size_t structure_offset = ReadBigEndian32(bytes + 8);
    const size_t strings_offset = ReadBigEndian32(bytes + 12);
    const size_t strings_size = ReadBigEndian32(bytes + 32);
    const size_t structure_size = ReadBigEndian32(bytes + 36);
    if (structure_offset > total_size || structure_size > total_size - structure_offset ||
        (structure_offset & 3) != 0 || strings_offset > total_size ||
        strings_size > total_size - strings_offset)
    {
        return false;
    }
    const Block structure = {bytes + structure_offset, structure_size};
    const Block strings = {bytes + strings_offset, strings_size};

    uint32_t address_cells = DefaultAddressCells;
    uint32_t size_cells = DefaultSizeCells;
    Candidate node = {};
    size_t depth = 0;
    bool root_closed = false;
    size_t offset = 0;

    while (structure.size - offset >= 4)
    {
        const uint32_t token = ReadBigEndian32(structure.data + offset);
        offset += 4;
        if (token == BeginNode)
        {
            if (root_closed || depth == MaxDepth)
            {
                return false;
            }
            ++depth;
            if (depth == 2)
            {
                node = {};
            }
            while (offset < structure.size && structure.data[offset] != 0)
            {
                ++offset;
            }
            if (offset == structure.size)
            {
                return false;
            }
            ++offset;
            offset = (offset + 3) & ~static_cast<size_t>(3);
            if (offset > structure.size)
            {
                return false;
            }
        }
        else if (token == EndNode)
        {
            if (depth == 0)
            {
                return false;
            }
            if (depth == 2 && node.matches && !node.disabled)
            {
                return ReadRange(structure, node, address_cells, size_cells, range);
            }
            --depth;
            root_closed = depth == 0;
        }
        else if (token == Property)
        {
            if (depth == 0 || structure.size - offset < 8)
            {
                return false;
            }
            const size_t length = ReadBigEndian32(structure.data + offset);
            const size_t name_offset = ReadBigEndian32(structure.data + offset + 4);
            offset += 8;
            const size_t padded = (length + 3) & ~static_cast<size_t>(3);
            if (padded > structure.size - offset || name_offset >= strings.size)
            {
                return false;
            }
            const uint8_t* name = strings.data + name_offset;
            const size_t name_limit = strings.size - name_offset;
            const uint8_t* value = structure.data + offset;
            if (depth == 1)
            {
                if (TextEquals(name, name_limit, "#address-cells") && length == 4)
                {
                    address_cells = ReadBigEndian32(value);
                }
                else if (TextEquals(name, name_limit, "#size-cells") && length == 4)
                {
                    size_cells = ReadBigEndian32(value);
                }
            }
            else if (depth == 2)
            {
                if (TextEquals(name, name_limit, "compatible"))
                {
                    node.matches = ListHolds(value, length, compatible);
                }
                else if (TextEquals(name, name_limit, "reg"))
                {
                    node.has_reg = true;
                    node.reg_offset = offset;
                    node.reg_length = length;
                }
                else if (TextEquals(name, name_limit, "status"))
                {
                    node.disabled =
                        !TextEquals(value, length, "okay") && !TextEquals(value, length, "ok");
                }
            }
            offset += padded;
        }
        else if (token != NoOp)
        {
            return false;
        }
    }
    return false;
}

} // namespace FeatherOS::Arch::AArch64::DeviceTree
