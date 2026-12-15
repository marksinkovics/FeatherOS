#include "initramfs.h"

#include <stddef.h>

namespace FeatherOS::Initramfs
{
namespace
{

constexpr uint64_t TarBlockSize = 512;
constexpr size_t FullPathCapacity = 155 + 1 + 100 + 1;

struct __attribute__((packed)) TarHeader
{
    char name[100];
    char mode[8];
    char owner_id[8];
    char group_id[8];
    char size[12];
    char modified_time[12];
    char checksum[8];
    char type;
    char link_name[100];
    char magic[6];
    char version[2];
    char owner_name[32];
    char group_name[32];
    char device_major[8];
    char device_minor[8];
    char prefix[155];
    char padding[12];
};

static_assert(sizeof(TarHeader) == TarBlockSize, "USTAR headers are 512 bytes");

constexpr char DirectoryType = '5';

const uint8_t* archive_data = nullptr;
uint64_t archive_size = 0;

bool ParseOctal(const char* field, size_t field_size, uint64_t* value)
{
    size_t index = 0;
    while (index < field_size && (field[index] == '\0' || field[index] == ' '))
    {
        ++index;
    }
    if (index == field_size)
    {
        return false;
    }

    uint64_t result = 0;
    for (; index < field_size && field[index] != '\0' && field[index] != ' '; ++index)
    {
        if (field[index] < '0' || field[index] > '7' || result > (UINT64_MAX >> 3))
        {
            return false;
        }
        result = (result << 3) | static_cast<uint64_t>(field[index] - '0');
    }
    *value = result;
    return true;
}

constexpr uint64_t OwnerExecuteBit = 0100;
constexpr uint32_t SetIdBits = 06000;

uint32_t ReportedMode(const TarHeader& header)
{
    uint64_t bits = 0;
    if (!ParseOctal(header.mode, sizeof(header.mode), &bits))
    {
        bits = 0;
    }
#ifdef FEATHEROS_PROBE
    // The probe's secret (system/probe.conf) is packed 0600; only the owner, root, may read it.
    constexpr uint64_t OtherReadBit = 04;
    if ((bits & OtherReadBit) == 0)
    {
        return 0400U;
    }
#endif
    const uint32_t mode = (bits & OwnerExecuteBit) != 0 ? 0555U : 0444U;
    return mode | (static_cast<uint32_t>(bits) & SetIdBits);
}

bool IsZeroBlock(const uint8_t* block)
{
    for (uint64_t index = 0; index < TarBlockSize; ++index)
    {
        if (block[index] != 0)
        {
            return false;
        }
    }
    return true;
}

bool HasValidChecksum(const TarHeader& header)
{
    uint64_t expected_checksum;
    if (!ParseOctal(header.checksum, sizeof(header.checksum), &expected_checksum))
    {
        return false;
    }

    const auto* bytes = reinterpret_cast<const uint8_t*>(&header);
    uint64_t checksum = 0;
    for (uint64_t index = 0; index < TarBlockSize; ++index)
    {
        if (index >= offsetof(TarHeader, checksum) &&
            index < offsetof(TarHeader, checksum) + sizeof(header.checksum))
        {
            checksum += ' ';
        }
        else
        {
            checksum += bytes[index];
        }
    }
    return checksum == expected_checksum;
}

// The prefix field holds the leading directories of a path too long for the name field.
bool FullPath(const TarHeader& header, char (&path)[FullPathCapacity])
{
    size_t length = 0;
    for (size_t index = 0; index < sizeof(header.prefix) && header.prefix[index] != '\0'; ++index)
    {
        path[length++] = header.prefix[index];
    }
    if (length > 0)
    {
        path[length++] = '/';
    }
    for (size_t index = 0; index < sizeof(header.name) && header.name[index] != '\0'; ++index)
    {
        path[length++] = header.name[index];
    }
    if (header.type == DirectoryType)
    {
        while (length > 0 && path[length - 1] == '/')
        {
            --length;
        }
    }
    path[length] = '\0';
    return length > 0;
}

// The part of path inside directory, or nullptr when path is not in it.
const char* InDirectory(const char* path, const char* directory)
{
    for (; *directory != '\0'; ++directory, ++path)
    {
        if (*path != *directory)
        {
            return nullptr;
        }
    }
    return *path == '/' ? path + 1 : nullptr;
}

bool Equal(const char* left, const char* right)
{
    for (; *left != '\0' && *left == *right; ++left, ++right)
    {
    }
    return *left == *right;
}

bool IsFile(const TarHeader& header)
{
    return header.type == '\0' || header.type == '0';
}

// Calls visit(header, data, size) for each regular file and directory until it returns true; false
// if none does or the archive is malformed.
template <typename Visit> bool ForEachEntry(Visit visit)
{
    if (archive_data == nullptr)
    {
        return false;
    }
    uint64_t offset = 0;
    while (offset <= archive_size && archive_size - offset >= TarBlockSize)
    {
        const uint8_t* block = archive_data + offset;
        if (IsZeroBlock(block))
        {
            return false;
        }

        const auto* header = reinterpret_cast<const TarHeader*>(block);
        if (header->magic[0] != 'u' || header->magic[1] != 's' || header->magic[2] != 't' ||
            header->magic[3] != 'a' || header->magic[4] != 'r' || !HasValidChecksum(*header))
        {
            return false;
        }

        uint64_t file_size;
        if (!ParseOctal(header->size, sizeof(header->size), &file_size) ||
            file_size > UINT64_MAX - (TarBlockSize - 1))
        {
            return false;
        }
        const uint64_t padded_size = (file_size + TarBlockSize - 1) & ~(TarBlockSize - 1);
        if (padded_size > archive_size - offset - TarBlockSize)
        {
            return false;
        }
        if ((IsFile(*header) || header->type == DirectoryType) &&
            visit(*header, block + TarBlockSize, file_size))
        {
            return true;
        }
        offset += TarBlockSize + padded_size;
    }
    return false;
}

// The part of path inside directory's subdirectory subpath, which may be empty.
const char* Inside(const char* path, const char* directory, const char* subpath)
{
    const char* inner = InDirectory(path, directory);
    return inner == nullptr || *subpath == '\0' ? inner : InDirectory(inner, subpath);
}

size_t ComponentLength(const char* path)
{
    size_t length = 0;
    while (path[length] != '\0' && path[length] != '/')
    {
        ++length;
    }
    return length;
}

bool SameComponent(const char* path, const char* name, size_t length)
{
    for (size_t index = 0; index < length; ++index)
    {
        if (path[index] != name[index])
        {
            return false;
        }
    }
    return path[length] == '\0' || path[length] == '/';
}

// The serial of a directory comes from its first entry in the archive: header offsets are multiples
// of the block size, so adding 2 and the depth collides with no file's serial (1 past a block) and
// with no other directory's.
uint64_t DirectorySerial(const uint8_t* data, const char* path, const char* end)
{
    uint64_t depth = 0;
    for (; path < end; ++path)
    {
        depth += *path == '/' ? 1U : 0U;
    }
    return static_cast<uint64_t>(data - archive_data) - TarBlockSize + 2 + depth;
}

// The first entry that is, or is inside, the directory `child` (length bytes) of directory/subpath.
bool FirstEntryOf(const char* directory, const char* subpath, const char* child, size_t length,
                  const uint8_t** first)
{
    return ForEachEntry(
        [&](const TarHeader& header, const uint8_t* data, uint64_t)
        {
            char path[FullPathCapacity];
            const char* inner = FullPath(header, path) ? Inside(path, directory, subpath) : nullptr;
            if (inner == nullptr || !SameComponent(inner, child, length) ||
                (inner[length] != '/' && header.type != DirectoryType))
            {
                return false;
            }
            *first = data;
            return true;
        });
}

} // namespace

bool Mount(const void* archive, uint64_t size)
{
    if (archive == nullptr || size < TarBlockSize * 2)
    {
        return false;
    }
    archive_data = static_cast<const uint8_t*>(archive);
    archive_size = size;
    return true;
}

bool Open(const char* directory, const char* name, File* file)
{
    if (directory == nullptr || name == nullptr || name[0] == '\0' || file == nullptr)
    {
        return false;
    }
    return ForEachEntry(
        [&](const TarHeader& header, const uint8_t* data, uint64_t size)
        {
            char path[FullPathCapacity];
            const char* inner = FullPath(header, path) ? InDirectory(path, directory) : nullptr;
            if (!IsFile(header) || inner == nullptr || !Equal(inner, name))
            {
                return false;
            }
            file->data = data;
            file->size = size;
            file->serial = static_cast<uint64_t>(data - archive_data) + 1;
            file->mode = ReportedMode(header);
            file->directory = false;
            return true;
        });
}

bool FindDirectory(const char* directory, const char* name, uint64_t* serial)
{
    if (directory == nullptr || name == nullptr || serial == nullptr)
    {
        return false;
    }
    return ForEachEntry(
        [&](const TarHeader& header, const uint8_t* data, uint64_t)
        {
            char path[FullPathCapacity];
            const char* inner = FullPath(header, path) ? InDirectory(path, directory) : nullptr;
            if (inner == nullptr)
            {
                return false;
            }
            const char* end = inner;
            if (*name != '\0')
            {
                const char* rest = InDirectory(inner, name);
                if (rest == nullptr && !(header.type == DirectoryType && Equal(inner, name)))
                {
                    return false;
                }
                if (rest != nullptr)
                {
                    end = rest - 1;
                }
                else
                {
                    while (*end != '\0')
                    {
                        ++end;
                    }
                }
            }
            *serial = DirectorySerial(data, inner, end);
            return true;
        });
}

bool OpenSerial(uint64_t serial, File* file)
{
    if (archive_data == nullptr || file == nullptr || serial <= TarBlockSize ||
        serial - 1 > archive_size)
    {
        return false;
    }
    const uint64_t data_offset = serial - 1;
    const auto* header =
        reinterpret_cast<const TarHeader*>(archive_data + data_offset - TarBlockSize);
    uint64_t file_size;
    if (!IsFile(*header) || !HasValidChecksum(*header) ||
        !ParseOctal(header->size, sizeof(header->size), &file_size) ||
        file_size > archive_size - data_offset)
    {
        return false;
    }
    file->data = archive_data + data_offset;
    file->size = file_size;
    file->serial = serial;
    file->mode = ReportedMode(*header);
    file->directory = false;
    return true;
}

bool ReadDirectory(const char* directory, const char* subpath, uint32_t index,
                   char (&name)[NameCapacity], File* file)
{
    if (directory == nullptr || subpath == nullptr || file == nullptr)
    {
        return false;
    }
    uint32_t listed = 0;
    // tar writes a directory's entries together, so remembering the last child spares most of
    // them the search for an earlier one.
    char previous[NameCapacity] = {};
    return ForEachEntry(
        [&](const TarHeader& header, const uint8_t* data, uint64_t file_size)
        {
            char path[FullPathCapacity];
            const char* inner = FullPath(header, path) ? Inside(path, directory, subpath) : nullptr;
            if (inner == nullptr)
            {
                return false;
            }
            const size_t length = ComponentLength(inner);
            if (length == 0 || length >= sizeof(name))
            {
                return false;
            }
            const bool is_directory = inner[length] == '/' || header.type == DirectoryType;
            if (is_directory)
            {
                if (SameComponent(previous, inner, length))
                {
                    return false;
                }
                for (size_t character = 0; character < length; ++character)
                {
                    previous[character] = inner[character];
                }
                previous[length] = '\0';
                const uint8_t* first = nullptr;
                if (!FirstEntryOf(directory, subpath, inner, length, &first) || first != data)
                {
                    return false;
                }
            }
            if (listed++ != index)
            {
                return false;
            }
            for (size_t character = 0; character < length; ++character)
            {
                name[character] = inner[character];
            }
            name[length] = '\0';
            file->directory = is_directory;
            if (is_directory)
            {
                file->data = nullptr;
                file->size = 0;
                // The depth is counted below the top-level directory, as FindDirectory does.
                file->serial = DirectorySerial(data, InDirectory(path, directory), inner + length);
                file->mode = 0555;
            }
            else
            {
                file->data = data;
                file->size = file_size;
                file->serial = static_cast<uint64_t>(data - archive_data) + 1;
                file->mode = ReportedMode(header);
            }
            return true;
        });
}

} // namespace FeatherOS::Initramfs
