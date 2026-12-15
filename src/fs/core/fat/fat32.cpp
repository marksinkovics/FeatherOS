// SPDX-License-Identifier: MIT OR Apache-2.0
#include "fs/fat.h"

#include "common/host_buffer.h"
#include "common/little_endian.h"
#include "fs/host.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace FeatherDisk::Fat
{
namespace
{

constexpr std::uint32_t MinimumSectorSize = 512;
constexpr std::uint32_t MaximumSectorSize = 4096;
constexpr std::uint32_t MaximumClusterSize = 65536;
constexpr std::uint32_t MaximumFatCopies = 4;
constexpr std::uint16_t BootSignature = 0xAA55;
constexpr std::uint32_t DirectoryEntrySize = 32;
constexpr std::uint32_t ClusterMask = 0x0FFFFFFF;
constexpr std::uint32_t EndOfChain = 0x0FFFFFF8;
constexpr std::uint32_t FreeCluster = 0;
constexpr std::uint32_t FirstDataCluster = 2;
// Cluster numbers from 0x0FFFFFF7 up mark bad clusters and chain ends.
constexpr std::uint32_t MaximumClusters = 0x0FFFFFF5;
constexpr std::uint32_t ActiveFatOnly = 0x80;
constexpr std::uint32_t ActiveFatMask = 0x0F;
constexpr std::uint32_t FsInfoLeadSignature = 0x41615252;
constexpr std::uint32_t FsInfoStructureSignature = 0x61417272;
constexpr std::uint32_t FsInfoFreeCount = 488;
constexpr std::uint32_t FsInfoStructureOffset = 484;
// FAT limits a directory to 65536 entries; the bound also stops a looping directory chain.
constexpr std::uint32_t MaximumDirectoryEntries = 65536;
constexpr std::uint8_t EndOfDirectory = 0x00;
constexpr std::uint8_t DeletedEntry = 0xE5;
// A first name byte of 0x05 stands for 0xE5, which marks deleted entries.
constexpr std::uint8_t EscapedE5 = 0x05;
constexpr std::uint8_t LongNameAttribute = 0x0F;
constexpr std::uint8_t LongNameAttributeMask = 0x3F;
constexpr std::uint8_t DirectoryAttribute = 0x10;
constexpr std::uint8_t VolumeLabelAttribute = 0x08;
constexpr std::uint8_t LastLongEntry = 0x40;
constexpr std::uint32_t BootExtendedSignatureOffset = 66;
constexpr std::uint8_t BootExtendedSignature = 0x29;
constexpr std::uint32_t BootLabelOffset = 71;
constexpr std::uint8_t SequenceMask = 0x1F;
constexpr std::uint32_t MaximumLongEntries = 20;
constexpr std::uint32_t CharactersPerLongEntry = 13;
constexpr std::uint8_t LowercaseBase = 0x08;
constexpr std::uint8_t LowercaseExtension = 0x10;
constexpr std::uint64_t MaximumFileSize = UINT32_MAX;
constexpr std::uint32_t ReadOnlyFileMode = 0444;
constexpr std::uint32_t ReadOnlyDirectoryMode = 0555;

// A file's node ID is where its entry is: its directory's first cluster in the upper half and the
// entry's index there in the lower. A directory's is its first cluster with DirectoryNode set,
// because that is all a ".." entry records of it.
constexpr NodeId DirectoryNode = NodeId{1} << 63;
constexpr NodeId LowHalf = 0xFFFFFFFFU;
constexpr std::uint32_t NodeHalfBits = 32;

using SectorBuffer = std::array<std::uint8_t, MaximumSectorSize>;

std::uint16_t Load16(const std::uint8_t* bytes)
{
    return LoadLittleEndian<std::uint16_t>(bytes);
}

std::uint32_t Load32(const std::uint8_t* bytes)
{
    return LoadLittleEndian<std::uint32_t>(bytes);
}

template <typename T> std::unexpected<Error> Failure(const Result<T>& result)
{
    return std::unexpected(result.error());
}

std::uint64_t Min(std::uint64_t left, std::uint64_t right)
{
    return left < right ? left : right;
}

bool IsPowerOfTwo(std::uint32_t value)
{
    return value != 0 && (value & (value - 1)) == 0;
}

struct Geometry
{
    std::uint32_t sector_size;
    std::uint32_t sectors_per_cluster;
    std::uint32_t cluster_size;
    std::uint64_t fat_start;
    std::uint64_t data_start;
    std::uint32_t cluster_count;
    std::uint32_t root_cluster;
    std::uint32_t fs_info_sector;
};

std::optional<Geometry> ReadGeometry(const std::uint8_t* boot, std::uint32_t sector_size,
                                     std::uint64_t sector_count)
{
    if (Load16(boot + 510) != BootSignature || Load16(boot + 11) != sector_size)
    {
        return std::nullopt;
    }
    const std::uint32_t sectors_per_cluster = boot[13];
    const std::uint32_t reserved_sectors = Load16(boot + 14);
    const std::uint32_t fat_count = boot[16];
    const std::uint32_t root_entry_count = Load16(boot + 17);
    const std::uint32_t total_sectors_16 = Load16(boot + 19);
    const std::uint32_t fat_size_16 = Load16(boot + 22);
    const std::uint32_t total_sectors =
        total_sectors_16 != 0 ? total_sectors_16 : Load32(boot + 32);
    const std::uint32_t fat_size = Load32(boot + 36);
    const std::uint32_t extended_flags = Load16(boot + 40);
    const std::uint32_t version = Load16(boot + 42);
    const std::uint32_t root_cluster = Load32(boot + 44);
    const std::uint32_t fs_info_sector = Load16(boot + 48);
    // A FAT32 boot sector is told apart from FAT12/16 by its empty root and 16-bit FAT size, not
    // by its cluster count, which small FAT32 volumes made by mkfs tools fall short of.
    if (!IsPowerOfTwo(sectors_per_cluster) ||
        std::uint64_t{sectors_per_cluster} * sector_size > MaximumClusterSize ||
        reserved_sectors == 0 || fat_count == 0 || fat_count > MaximumFatCopies ||
        root_entry_count != 0 || fat_size_16 != 0 || fat_size == 0 || total_sectors == 0 ||
        total_sectors > sector_count || version != 0)
    {
        return std::nullopt;
    }
    const std::uint64_t data_start =
        std::uint64_t{reserved_sectors} + std::uint64_t{fat_count} * fat_size;
    if (data_start >= total_sectors)
    {
        return std::nullopt;
    }
    const std::uint64_t fat_entries = std::uint64_t{fat_size} * sector_size / 4;
    if (fat_entries <= FirstDataCluster)
    {
        return std::nullopt;
    }
    const auto cluster_count = static_cast<std::uint32_t>(
        Min(Min((total_sectors - data_start) / sectors_per_cluster, fat_entries - FirstDataCluster),
            MaximumClusters));
    const std::uint32_t active_fat =
        (extended_flags & ActiveFatOnly) != 0 ? extended_flags & ActiveFatMask : 0;
    if (cluster_count == 0 || root_cluster < FirstDataCluster ||
        root_cluster - FirstDataCluster >= cluster_count || active_fat >= fat_count)
    {
        return std::nullopt;
    }
    return Geometry{
        .sector_size = sector_size,
        .sectors_per_cluster = sectors_per_cluster,
        .cluster_size = sectors_per_cluster * sector_size,
        .fat_start = reserved_sectors + std::uint64_t{active_fat} * fat_size,
        .data_start = data_start,
        .cluster_count = cluster_count,
        .root_cluster = root_cluster,
        .fs_info_sector = fs_info_sector < reserved_sectors ? fs_info_sector : 0,
    };
}

Result<Geometry> ReadVolumeGeometry(BlockDevice& volume)
{
    const std::uint32_t sector_size = volume.SectorSize();
    if (sector_size < MinimumSectorSize || sector_size > MaximumSectorSize ||
        !IsPowerOfTwo(sector_size) || volume.SectorCount() == 0)
    {
        return std::unexpected(Error::Unsupported);
    }
    HostBuffer boot(sector_size);
    if (boot.Empty())
    {
        return std::unexpected(Error::OutOfMemory);
    }
    if (const Status read = volume.Read(0, boot.Bytes()); !read)
    {
        return Failure(read);
    }
    const std::optional<Geometry> geometry =
        ReadGeometry(boot.Bytes().data(), sector_size, volume.SectorCount());
    if (!geometry)
    {
        return std::unexpected(Error::Unsupported);
    }
    return *geometry;
}

std::uint8_t ShortNameChecksum(const std::uint8_t* short_name)
{
    std::uint8_t sum = 0;
    for (std::uint32_t index = 0; index < 11; ++index)
    {
        sum = static_cast<std::uint8_t>(((sum & 1U) << 7) + (sum >> 1) + short_name[index]);
    }
    return sum;
}

char ToUpper(char character)
{
    return character >= 'a' && character <= 'z' ? static_cast<char>(character - 'a' + 'A')
                                                : character;
}

bool SameName(std::string_view left, std::string_view right)
{
    if (left.size() != right.size())
    {
        return false;
    }
    for (std::size_t index = 0; index < left.size(); ++index)
    {
        if (ToUpper(left[index]) != ToUpper(right[index]))
        {
            return false;
        }
    }
    return true;
}

struct NameText
{
    std::array<char, MaximumNameLength> characters;
    std::uint32_t length;

    std::string_view View() const
    {
        return {characters.data(), length};
    }
};

// The OEM code page of a short name is unknown, so bytes outside printable ASCII read as '_'.
void ShortNameText(const std::uint8_t* entry, NameText& name)
{
    const auto put = [&](std::uint8_t byte, bool lower)
    {
        char character = byte >= 0x20 && byte < 0x7F && byte != '/' ? static_cast<char>(byte) : '_';
        if (lower && character >= 'A' && character <= 'Z')
        {
            character = static_cast<char>(character - 'A' + 'a');
        }
        name.characters[name.length++] = character;
    };
    name.length = 0;
    std::uint32_t base_end = 8;
    while (base_end > 0 && entry[base_end - 1] == ' ')
    {
        --base_end;
    }
    for (std::uint32_t offset = 0; offset < base_end; ++offset)
    {
        const std::uint8_t byte =
            offset == 0 && entry[0] == EscapedE5 ? DeletedEntry : entry[offset];
        put(byte, (entry[12] & LowercaseBase) != 0);
    }
    std::uint32_t extension_end = 11;
    while (extension_end > 8 && entry[extension_end - 1] == ' ')
    {
        --extension_end;
    }
    if (extension_end > 8)
    {
        name.characters[name.length++] = '.';
        for (std::uint32_t offset = 8; offset < extension_end; ++offset)
        {
            put(entry[offset], (entry[12] & LowercaseExtension) != 0);
        }
    }
}

// Eleven bytes padded with spaces; bytes above 0x7F are in the unknown OEM code page.
void LabelText(const std::uint8_t* bytes, VolumeLabel& label)
{
    std::uint32_t end = 11;
    while (end > 0 && bytes[end - 1] == ' ')
    {
        --end;
    }
    label.length = 0;
    for (std::uint32_t offset = 0; offset < end; ++offset)
    {
        const std::uint8_t byte =
            offset == 0 && bytes[0] == EscapedE5 ? DeletedEntry : bytes[offset];
        label.text[label.length++] = byte < 0x80 ? static_cast<char>(byte) : '_';
    }
}

// Collects the long-name entries before a short entry. They come last part first, numbered down
// to 1, each with the checksum of the short name they belong to; any break in that order or a
// checksum that does not match drops the name, and the short name is used.
class LongNameReader
{
public:
    void Reset()
    {
        expected = 0;
    }

    void Feed(const std::uint8_t* entry)
    {
        const std::uint32_t sequence = entry[0] & SequenceMask;
        if ((entry[0] & LastLongEntry) != 0)
        {
            if (sequence == 0 || sequence > MaximumLongEntries)
            {
                expected = 0;
                return;
            }
            checksum = entry[13];
            unit_count = sequence * CharactersPerLongEntry;
        }
        else if (expected <= 1 || sequence != expected - 1 || entry[13] != checksum)
        {
            expected = 0;
            return;
        }
        expected = sequence;
        constexpr std::array<std::uint8_t, CharactersPerLongEntry> Offsets = {
            1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30};
        const std::uint32_t first = (sequence - 1) * CharactersPerLongEntry;
        for (std::uint32_t index = 0; index < CharactersPerLongEntry; ++index)
        {
            units[first + index] = Load16(entry + Offsets[index]);
        }
    }

    // False when no complete long name for short_entry was read, or it does not fit as UTF-8.
    bool Finish(const std::uint8_t* short_entry, NameText& name)
    {
        const bool complete = expected == 1 && checksum == ShortNameChecksum(short_entry);
        expected = 0;
        if (!complete)
        {
            return false;
        }
        name.length = 0;
        for (std::uint32_t index = 0; index < unit_count && units[index] != 0; ++index)
        {
            std::uint32_t code = units[index];
            if (code >= 0xD800 && code < 0xDC00 && index + 1 < unit_count &&
                units[index + 1] >= 0xDC00 && units[index + 1] < 0xE000)
            {
                code = 0x10000 + ((code - 0xD800) << 10) + (units[index + 1] - 0xDC00);
                ++index;
            }
            else if (code >= 0xD800 && code < 0xE000)
            {
                code = 0xFFFD;
            }
            if (code == '/' || !Append(code, name))
            {
                return false;
            }
        }
        return name.length != 0;
    }

private:
    static bool Append(std::uint32_t code, NameText& name)
    {
        std::array<std::uint8_t, 4> bytes{};
        std::uint32_t count = 0;
        if (code < 0x80)
        {
            bytes[count++] = static_cast<std::uint8_t>(code);
        }
        else if (code < 0x800)
        {
            bytes[count++] = static_cast<std::uint8_t>(0xC0 | (code >> 6));
            bytes[count++] = static_cast<std::uint8_t>(0x80 | (code & 0x3F));
        }
        else if (code < 0x10000)
        {
            bytes[count++] = static_cast<std::uint8_t>(0xE0 | (code >> 12));
            bytes[count++] = static_cast<std::uint8_t>(0x80 | ((code >> 6) & 0x3F));
            bytes[count++] = static_cast<std::uint8_t>(0x80 | (code & 0x3F));
        }
        else
        {
            bytes[count++] = static_cast<std::uint8_t>(0xF0 | (code >> 18));
            bytes[count++] = static_cast<std::uint8_t>(0x80 | ((code >> 12) & 0x3F));
            bytes[count++] = static_cast<std::uint8_t>(0x80 | ((code >> 6) & 0x3F));
            bytes[count++] = static_cast<std::uint8_t>(0x80 | (code & 0x3F));
        }
        if (name.length + count > name.characters.size())
        {
            return false;
        }
        for (std::uint32_t index = 0; index < count; ++index)
        {
            name.characters[name.length++] = static_cast<char>(bytes[index]);
        }
        return true;
    }

    std::array<std::uint16_t, std::size_t{MaximumLongEntries} * CharactersPerLongEntry> units{};
    std::uint32_t unit_count = 0;
    std::uint32_t expected = 0;
    std::uint8_t checksum = 0;
};

// Days since 1970-01-01 of a proleptic Gregorian date.
std::int64_t DaysFromCivil(std::int64_t year, std::uint32_t month, std::uint32_t day)
{
    year -= month <= 2 ? 1 : 0;
    const std::int64_t era = year / 400;
    const std::int64_t year_of_era = year - era * 400;
    const std::int64_t day_of_year = (153 * (month + (month > 2 ? -3 : 9)) + 2) / 5 + day - 1;
    const std::int64_t day_of_era =
        year_of_era * 365 + year_of_era / 4 - year_of_era / 100 + day_of_year;
    return era * 146097 + day_of_era - 719468;
}

// FAT stores local time with no zone; it is read as UTC.
Timestamp DosTime(std::uint16_t date, std::uint16_t time)
{
    const std::uint32_t day = date & 0x1F;
    const std::uint32_t month = (date >> 5) & 0x0F;
    const std::int64_t year = 1980 + (date >> 9);
    if (day == 0 || month == 0 || month > 12)
    {
        return {};
    }
    const std::int64_t seconds = std::int64_t{time & 0x1FU} * 2;
    const std::int64_t minutes = (time >> 5) & 0x3F;
    const std::int64_t hours = time >> 11;
    return {.seconds =
                DaysFromCivil(year, month, day) * 86400 + hours * 3600 + minutes * 60 + seconds,
            .nanoseconds = 0};
}

struct File
{
    std::uint32_t first_cluster;
    std::uint32_t size;
    Timestamp modify_time;
    Timestamp access_time;
    Timestamp create_time;
};

File ParseFile(const std::uint8_t* entry)
{
    return File{
        .first_cluster =
            ((std::uint32_t{Load16(entry + 20)} << 16) | Load16(entry + 26)) & ClusterMask,
        .size = Load32(entry + 28),
        .modify_time = DosTime(Load16(entry + 24), Load16(entry + 22)),
        .access_time = DosTime(Load16(entry + 18), 0),
        .create_time = DosTime(Load16(entry + 16), Load16(entry + 14)),
    };
}

bool IsDotEntry(const std::uint8_t* entry)
{
    return entry[0] == '.';
}

// Where a sequential read left off, so the next one need not walk the chain from its start.
struct ChainHint
{
    std::uint32_t first_cluster;
    std::uint32_t index;
    std::uint32_t cluster;
};

class Fat32Filesystem final : public Filesystem
{
public:
    Fat32Filesystem(BlockDevice& device, const Geometry& layout);
    ~Fat32Filesystem() = default;

    // Constructed in memory from Host::Allocate; the core has no <new> for the global form.
    static void* operator new(std::size_t size, void* place) noexcept;

    Capabilities GetCapabilities() const override;
    NodeId Root() const override;
    Result<VolumeStatistics> Statistics() override;
    Result<NodeId> Lookup(NodeId directory, std::string_view name) override;
    Result<bool> ReadDirectory(NodeId directory, std::uint64_t& cookie,
                               DirectoryEntry& entry) override;
    Result<Attributes> GetAttributes(NodeId node) override;
    Result<std::size_t> Read(NodeId file, std::uint64_t offset,
                             std::span<std::uint8_t> buffer) override;
    Result<std::size_t> Write(NodeId file, std::uint64_t offset, std::span<const std::uint8_t> data,
                              Reserve reserve) override;
    Status Truncate(NodeId file, std::uint64_t size) override;
    Result<NodeId> Create(NodeId directory, std::string_view name, const NewNode& node) override;
    Result<NodeId> MakeDirectory(NodeId directory, std::string_view name,
                                 const NewNode& node) override;
    Status Remove(NodeId directory, std::string_view name) override;
    Status RemoveDirectory(NodeId directory, std::string_view name) override;
    Status Rename(NodeId from_directory, std::string_view from_name, NodeId to_directory,
                  std::string_view to_name, Reserve reserve) override;
    Status SetAttributes(NodeId node, const AttributeChanges& changes) override;
    Status MakeReadOnly() override;

    // The root directory's volume entry; false when it has none.
    Result<bool> RootLabel(VolumeLabel& label);

private:
    using Visit = bool (*)(void* context, std::string_view long_name, std::string_view short_name,
                           const std::uint8_t* entry, std::uint32_t index);

    bool IsDataCluster(std::uint32_t cluster) const;
    std::uint64_t ClusterSector(std::uint32_t cluster) const;
    std::uint32_t EntriesPerCluster() const;
    Result<std::uint32_t> DirectoryCluster(NodeId directory) const;
    NodeId DirectoryNodeOf(std::uint32_t cluster) const;
    Result<std::uint32_t> ReadFatEntry(std::uint32_t cluster);
    // The cluster after cluster, or FreeCluster at the end of the chain.
    Result<std::uint32_t> NextCluster(std::uint32_t cluster);
    Result<std::uint32_t> Seek(std::uint32_t first_cluster, std::uint32_t index);
    Status ReadInCluster(std::uint32_t cluster, std::uint32_t offset, std::span<std::uint8_t> out);
    Result<std::uint32_t> CountFreeClusters();
    // Visits the volume label entries instead of the names when labels is set.
    Result<bool> Scan(std::uint32_t directory, std::uint32_t start, Visit visit, void* context,
                      bool labels = false);
    Result<File> LoadFile(NodeId node);

    BlockDevice& volume;
    Geometry geometry;
    ChainHint hint{};
    std::optional<std::uint32_t> free_clusters;
    std::uint64_t fat_buffer_sector = UINT64_MAX;
    SectorBuffer fat_buffer{};
    SectorBuffer directory_buffer{};
    SectorBuffer data_buffer{};
};

class Fat32FilesystemType final : public FilesystemType
{
public:
    constexpr Fat32FilesystemType() = default;

    std::string_view Name() const override;
    bool Probe(BlockDevice& volume) override;
    Result<Filesystem*> Mount(BlockDevice& volume, MountOptions options) override;
    Status Unmount(Filesystem& filesystem) override;
    void Discard(Filesystem& filesystem) override;
    VolumeLabel Label(BlockDevice& volume) override;
};

Fat32Filesystem::Fat32Filesystem(BlockDevice& device, const Geometry& layout)
    : volume(device), geometry(layout)
{
}

void* Fat32Filesystem::operator new(std::size_t /*size*/, void* place) noexcept
{
    return place;
}

bool Fat32Filesystem::IsDataCluster(std::uint32_t cluster) const
{
    return cluster >= FirstDataCluster && cluster - FirstDataCluster < geometry.cluster_count;
}

std::uint64_t Fat32Filesystem::ClusterSector(std::uint32_t cluster) const
{
    return geometry.data_start +
           std::uint64_t{cluster - FirstDataCluster} * geometry.sectors_per_cluster;
}

std::uint32_t Fat32Filesystem::EntriesPerCluster() const
{
    return geometry.cluster_size / DirectoryEntrySize;
}

NodeId Fat32Filesystem::DirectoryNodeOf(std::uint32_t cluster) const
{
    // ".." records the root as cluster 0.
    return DirectoryNode | (cluster == FreeCluster ? geometry.root_cluster : cluster);
}

Result<std::uint32_t> Fat32Filesystem::DirectoryCluster(NodeId directory) const
{
    if ((directory & DirectoryNode) == 0)
    {
        return std::unexpected(Error::NotDirectory);
    }
    if ((directory & ~DirectoryNode) > LowHalf)
    {
        return std::unexpected(Error::InvalidArgument);
    }
    const auto cluster = static_cast<std::uint32_t>(directory & LowHalf);
    if (!IsDataCluster(cluster))
    {
        return std::unexpected(Error::Corrupt);
    }
    return cluster;
}

Result<std::uint32_t> Fat32Filesystem::ReadFatEntry(std::uint32_t cluster)
{
    const std::uint64_t byte = std::uint64_t{cluster} * 4;
    const std::uint64_t sector = geometry.fat_start + byte / geometry.sector_size;
    if (sector != fat_buffer_sector)
    {
        fat_buffer_sector = UINT64_MAX;
        if (const Status read =
                volume.Read(sector, std::span(fat_buffer).first(geometry.sector_size));
            !read)
        {
            return Failure(read);
        }
        fat_buffer_sector = sector;
    }
    return Load32(fat_buffer.data() + byte % geometry.sector_size) & ClusterMask;
}

Result<std::uint32_t> Fat32Filesystem::NextCluster(std::uint32_t cluster)
{
    const Result<std::uint32_t> next = ReadFatEntry(cluster);
    if (!next)
    {
        return next;
    }
    if (*next >= EndOfChain)
    {
        return FreeCluster;
    }
    // A free, reserved or bad entry, or one past the volume, cannot be a link.
    if (!IsDataCluster(*next))
    {
        return std::unexpected(Error::Corrupt);
    }
    return *next;
}

Result<std::uint32_t> Fat32Filesystem::Seek(std::uint32_t first_cluster, std::uint32_t index)
{
    if (!IsDataCluster(first_cluster) || index >= geometry.cluster_count)
    {
        return std::unexpected(Error::Corrupt);
    }
    std::uint32_t at = 0;
    std::uint32_t cluster = first_cluster;
    if (hint.first_cluster == first_cluster && hint.index <= index)
    {
        at = hint.index;
        cluster = hint.cluster;
    }
    while (at < index)
    {
        const Result<std::uint32_t> next = NextCluster(cluster);
        if (!next)
        {
            return next;
        }
        if (*next == FreeCluster)
        {
            return std::unexpected(Error::Corrupt);
        }
        cluster = *next;
        ++at;
    }
    return cluster;
}

Status Fat32Filesystem::ReadInCluster(std::uint32_t cluster, std::uint32_t offset,
                                      std::span<std::uint8_t> out)
{
    const std::uint32_t sector_size = geometry.sector_size;
    const std::uint64_t base = ClusterSector(cluster);
    std::size_t done = 0;
    while (done < out.size())
    {
        const std::uint64_t position = std::uint64_t{offset} + done;
        const std::uint64_t sector = base + position / sector_size;
        const auto within = static_cast<std::uint32_t>(position % sector_size);
        const std::size_t remaining = out.size() - done;
        if (within == 0 && remaining >= sector_size)
        {
            const std::uint64_t sectors =
                Min(remaining / sector_size, geometry.sectors_per_cluster - position / sector_size);
            const std::span<std::uint8_t> part = out.subspan(done, sectors * sector_size);
            if (const Status read = volume.Read(sector, part); !read)
            {
                return read;
            }
            done += part.size();
            continue;
        }
        if (const Status read = volume.Read(sector, std::span(data_buffer).first(sector_size));
            !read)
        {
            return read;
        }
        const std::size_t count = Min(sector_size - within, remaining);
        for (std::size_t index = 0; index < count; ++index)
        {
            out[done + index] = data_buffer[within + index];
        }
        done += count;
    }
    return {};
}

Result<std::uint32_t> Fat32Filesystem::CountFreeClusters()
{
    if (free_clusters)
    {
        return *free_clusters;
    }
    // FSInfo's count is a hint that may be stale; it is used when it fits the volume, because
    // counting reads the whole FAT, which is megabytes on a large drive.
    if (geometry.fs_info_sector != 0)
    {
        if (const Status read = volume.Read(geometry.fs_info_sector,
                                            std::span(data_buffer).first(geometry.sector_size));
            !read)
        {
            return Failure(read);
        }
        const std::uint32_t count = Load32(data_buffer.data() + FsInfoFreeCount);
        if (Load32(data_buffer.data()) == FsInfoLeadSignature &&
            Load32(data_buffer.data() + FsInfoStructureOffset) == FsInfoStructureSignature &&
            count <= geometry.cluster_count)
        {
            free_clusters = count;
            return count;
        }
    }
    std::uint32_t count = 0;
    for (std::uint32_t index = 0; index < geometry.cluster_count; ++index)
    {
        const Result<std::uint32_t> entry = ReadFatEntry(FirstDataCluster + index);
        if (!entry)
        {
            return entry;
        }
        count += *entry == FreeCluster ? 1 : 0;
    }
    free_clusters = count;
    return count;
}

// Calls visit with each used entry from index start on, the long name empty when there is none,
// until visit returns true (the result is then true) or the directory ends (false).
Result<bool> Fat32Filesystem::Scan(std::uint32_t directory, std::uint32_t start, Visit visit,
                                   void* context, bool labels)
{
    const std::uint32_t per_cluster = EntriesPerCluster();
    const std::uint32_t per_sector = geometry.sector_size / DirectoryEntrySize;
    // Long-name entries before start are read again so the first name visited keeps its own.
    const std::uint32_t begin = start > MaximumLongEntries ? start - MaximumLongEntries : 0;
    const std::uint32_t first_cluster_index = begin / per_cluster;
    Result<std::uint32_t> cluster = Seek(directory, first_cluster_index);
    if (!cluster)
    {
        return Failure(cluster);
    }
    LongNameReader reader;
    NameText long_name{};
    NameText short_name{};
    for (std::uint32_t index = first_cluster_index * per_cluster; index < MaximumDirectoryEntries;)
    {
        const std::uint64_t sector = ClusterSector(*cluster) + (index % per_cluster) / per_sector;
        if (const Status read =
                volume.Read(sector, std::span(directory_buffer).first(geometry.sector_size));
            !read)
        {
            return Failure(read);
        }
        for (std::uint32_t slot = 0; slot < per_sector; ++slot, ++index)
        {
            const std::uint8_t* entry =
                directory_buffer.data() + std::size_t{slot} * DirectoryEntrySize;
            if (entry[0] == EndOfDirectory)
            {
                return false;
            }
            const std::uint8_t attributes = entry[11];
            if (entry[0] == DeletedEntry)
            {
                reader.Reset();
                continue;
            }
            if ((attributes & LongNameAttributeMask) == LongNameAttribute)
            {
                reader.Feed(entry);
                continue;
            }
            const bool has_long_name = reader.Finish(entry, long_name);
            if (((attributes & VolumeLabelAttribute) != 0) != labels || index < start)
            {
                continue;
            }
            ShortNameText(entry, short_name);
            if (visit(context, has_long_name ? long_name.View() : std::string_view(),
                      short_name.View(), entry, index))
            {
                return true;
            }
        }
        if (index % per_cluster == 0)
        {
            cluster = NextCluster(*cluster);
            if (!cluster)
            {
                return Failure(cluster);
            }
            if (*cluster == FreeCluster)
            {
                return false;
            }
        }
    }
    return std::unexpected(Error::Corrupt);
}

Result<File> Fat32Filesystem::LoadFile(NodeId node)
{
    if ((node & DirectoryNode) != 0)
    {
        return std::unexpected(Error::IsDirectory);
    }
    const auto directory = static_cast<std::uint32_t>(node >> NodeHalfBits);
    const auto index = static_cast<std::uint32_t>(node & LowHalf);
    if (!IsDataCluster(directory) || index >= MaximumDirectoryEntries)
    {
        return std::unexpected(Error::NotFound);
    }
    const std::uint32_t per_cluster = EntriesPerCluster();
    const Result<std::uint32_t> cluster = Seek(directory, index / per_cluster);
    if (!cluster)
    {
        return Failure(cluster);
    }
    const std::uint32_t within = index % per_cluster;
    const std::uint64_t byte = std::uint64_t{within} * DirectoryEntrySize;
    if (const Status read = volume.Read(ClusterSector(*cluster) + byte / geometry.sector_size,
                                        std::span(directory_buffer).first(geometry.sector_size));
        !read)
    {
        return Failure(read);
    }
    const std::uint8_t* entry = directory_buffer.data() + byte % geometry.sector_size;
    const std::uint8_t attributes = entry[11];
    if (entry[0] == EndOfDirectory || entry[0] == DeletedEntry ||
        (attributes & LongNameAttributeMask) == LongNameAttribute ||
        (attributes & (VolumeLabelAttribute | DirectoryAttribute)) != 0)
    {
        return std::unexpected(Error::NotFound);
    }
    return ParseFile(entry);
}

Capabilities Fat32Filesystem::GetCapabilities() const
{
    return {
        .writable = false,
        .symbolic_links = false,
        .hard_links = false,
        .permissions = false,
        .case_sensitive = false,
        .maximum_name_length = MaximumNameLength,
        .maximum_file_size = MaximumFileSize,
    };
}

NodeId Fat32Filesystem::Root() const
{
    return DirectoryNodeOf(geometry.root_cluster);
}

Result<VolumeStatistics> Fat32Filesystem::Statistics()
{
    const Result<std::uint32_t> free = CountFreeClusters();
    if (!free)
    {
        return Failure(free);
    }
    return VolumeStatistics{
        .block_size = geometry.cluster_size,
        .total_blocks = geometry.cluster_count,
        .free_blocks = *free,
        .total_nodes = 0,
        .free_nodes = 0,
    };
}

Result<NodeId> Fat32Filesystem::Lookup(NodeId directory, std::string_view name)
{
    const Result<std::uint32_t> cluster = DirectoryCluster(directory);
    if (!cluster)
    {
        return Failure(cluster);
    }
    if (name.empty())
    {
        return std::unexpected(Error::NotFound);
    }
    if (name == "." || (name == ".." && *cluster == geometry.root_cluster))
    {
        return directory;
    }
    if (name.size() > MaximumNameLength)
    {
        return std::unexpected(Error::NameTooLong);
    }
    struct Search
    {
        std::string_view name;
        NodeId directory_node;
        NodeId found;
        std::uint32_t directory;
        const Fat32Filesystem* self;
    } search{
        .name = name, .directory_node = directory, .found = 0, .directory = *cluster, .self = this};
    const Result<bool> found = Scan(
        *cluster, 0,
        [](void* context, std::string_view long_name, std::string_view short_name,
           const std::uint8_t* entry, std::uint32_t index)
        {
            auto& state = *static_cast<Search*>(context);
            if (IsDotEntry(entry))
            {
                if (state.name != ".." || short_name != "..")
                {
                    return false;
                }
            }
            else if (!SameName(state.name, long_name) && !SameName(state.name, short_name))
            {
                return false;
            }
            const File file = ParseFile(entry);
            state.found = (entry[11] & DirectoryAttribute) != 0
                              ? state.self->DirectoryNodeOf(file.first_cluster)
                              : (NodeId{state.directory} << NodeHalfBits) | index;
            return true;
        },
        &search);
    if (!found)
    {
        return Failure(found);
    }
    if (!*found)
    {
        return std::unexpected(Error::NotFound);
    }
    return search.found;
}

Result<bool> Fat32Filesystem::ReadDirectory(NodeId directory, std::uint64_t& cookie,
                                            DirectoryEntry& entry)
{
    const Result<std::uint32_t> cluster = DirectoryCluster(directory);
    if (!cluster)
    {
        return Failure(cluster);
    }
    if (cookie >= MaximumDirectoryEntries)
    {
        return false;
    }
    struct Listing
    {
        DirectoryEntry* entry;
        std::uint64_t* cookie;
        std::uint32_t directory;
        const Fat32Filesystem* self;
    } listing{.entry = &entry, .cookie = &cookie, .directory = *cluster, .self = this};
    return Scan(
        *cluster, static_cast<std::uint32_t>(cookie),
        [](void* context, std::string_view long_name, std::string_view short_name,
           const std::uint8_t* raw, std::uint32_t index)
        {
            if (IsDotEntry(raw))
            {
                return false;
            }
            auto& state = *static_cast<Listing*>(context);
            const std::string_view name = long_name.empty() ? short_name : long_name;
            const bool is_directory = (raw[11] & DirectoryAttribute) != 0;
            DirectoryEntry& out = *state.entry;
            out.node = is_directory ? state.self->DirectoryNodeOf(ParseFile(raw).first_cluster)
                                    : (NodeId{state.directory} << NodeHalfBits) | index;
            out.type = is_directory ? NodeType::Directory : NodeType::File;
            out.name_length = static_cast<std::uint16_t>(name.size());
            for (std::size_t position = 0; position < name.size(); ++position)
            {
                out.name[position] = name[position];
            }
            *state.cookie = std::uint64_t{index} + 1;
            return true;
        },
        &listing);
}

Result<Attributes> Fat32Filesystem::GetAttributes(NodeId node)
{
    Attributes attributes = {
        .node = node,
        .type = NodeType::File,
        .size = 0,
        .mode = ReadOnlyFileMode,
        .owner = 0,
        .group = 0,
        .link_count = 1,
        .access_time = {},
        .modify_time = {},
        .change_time = {},
    };
    if ((node & DirectoryNode) != 0)
    {
        if (const Result<std::uint32_t> cluster = DirectoryCluster(node); !cluster)
        {
            return Failure(cluster);
        }
        attributes.type = NodeType::Directory;
        attributes.mode = ReadOnlyDirectoryMode;
        return attributes;
    }
    const Result<File> file = LoadFile(node);
    if (!file)
    {
        return Failure(file);
    }
    attributes.size = file->size;
    attributes.access_time = file->access_time;
    attributes.modify_time = file->modify_time;
    attributes.change_time = file->modify_time;
    return attributes;
}

Result<std::size_t> Fat32Filesystem::Read(NodeId node, std::uint64_t offset,
                                          std::span<std::uint8_t> buffer)
{
    const Result<File> file = LoadFile(node);
    if (!file)
    {
        return Failure(file);
    }
    if (offset >= file->size || buffer.empty())
    {
        return 0;
    }
    const std::uint64_t length = Min(buffer.size(), file->size - offset);
    const std::uint32_t cluster_size = geometry.cluster_size;
    auto index = static_cast<std::uint32_t>(offset / cluster_size);
    Result<std::uint32_t> cluster = Seek(file->first_cluster, index);
    if (!cluster)
    {
        return Failure(cluster);
    }
    std::uint64_t done = 0;
    while (true)
    {
        const auto within = static_cast<std::uint32_t>((offset + done) % cluster_size);
        const std::uint64_t count = Min(cluster_size - within, length - done);
        if (const Status read = ReadInCluster(*cluster, within, buffer.subspan(done, count)); !read)
        {
            return Failure(read);
        }
        done += count;
        hint = {.first_cluster = file->first_cluster, .index = index, .cluster = *cluster};
        if (done == length)
        {
            return done;
        }
        cluster = NextCluster(*cluster);
        if (!cluster)
        {
            return Failure(cluster);
        }
        if (*cluster == FreeCluster)
        {
            return std::unexpected(Error::Corrupt);
        }
        ++index;
    }
}

Result<std::size_t> Fat32Filesystem::Write(NodeId /*file*/, std::uint64_t /*offset*/,
                                           std::span<const std::uint8_t> /*data*/,
                                           Reserve /*reserve*/)
{
    return std::unexpected(Error::ReadOnly);
}

Status Fat32Filesystem::Truncate(NodeId /*file*/, std::uint64_t /*size*/)
{
    return std::unexpected(Error::ReadOnly);
}

Result<NodeId> Fat32Filesystem::Create(NodeId /*directory*/, std::string_view /*name*/,
                                       const NewNode& /*node*/)
{
    return std::unexpected(Error::ReadOnly);
}

Result<NodeId> Fat32Filesystem::MakeDirectory(NodeId /*directory*/, std::string_view /*name*/,
                                              const NewNode& /*node*/)
{
    return std::unexpected(Error::ReadOnly);
}

Status Fat32Filesystem::Remove(NodeId /*directory*/, std::string_view /*name*/)
{
    return std::unexpected(Error::ReadOnly);
}

Status Fat32Filesystem::RemoveDirectory(NodeId /*directory*/, std::string_view /*name*/)
{
    return std::unexpected(Error::ReadOnly);
}

Status Fat32Filesystem::Rename(NodeId /*from_directory*/, std::string_view /*from_name*/,
                               NodeId /*to_directory*/, std::string_view /*to_name*/,
                               Reserve /*reserve*/)
{
    return std::unexpected(Error::ReadOnly);
}

Status Fat32Filesystem::SetAttributes(NodeId /*node*/, const AttributeChanges& /*changes*/)
{
    return std::unexpected(Error::ReadOnly);
}

Status Fat32Filesystem::MakeReadOnly()
{
    return {};
}

Result<bool> Fat32Filesystem::RootLabel(VolumeLabel& label)
{
    return Scan(
        geometry.root_cluster, 0,
        [](void* context, std::string_view, std::string_view, const std::uint8_t* entry,
           std::uint32_t)
        {
            LabelText(entry, *static_cast<VolumeLabel*>(context));
            return true;
        },
        &label, true);
}

std::string_view Fat32FilesystemType::Name() const
{
    return "fat32";
}

bool Fat32FilesystemType::Probe(BlockDevice& volume)
{
    return ReadVolumeGeometry(volume).has_value();
}

// The root directory's entry is the one Windows writes; the boot sector's copy is older on sticks
// relabelled there.
VolumeLabel Fat32FilesystemType::Label(BlockDevice& volume)
{
    VolumeLabel label{};
    const Result<Geometry> geometry = ReadVolumeGeometry(volume);
    if (!geometry)
    {
        return label;
    }
    void* memory = Host::Allocate(sizeof(Fat32Filesystem));
    if (memory == nullptr)
    {
        return label;
    }
    auto* filesystem = new (memory) Fat32Filesystem(volume, *geometry);
    const Result<bool> found = filesystem->RootLabel(label);
    Discard(*filesystem);
    if (found && *found)
    {
        return label;
    }
    label = {};
    HostBuffer boot(geometry->sector_size);
    if (boot.Empty() || !volume.Read(0, boot.Bytes()) ||
        boot.Bytes()[BootExtendedSignatureOffset] != BootExtendedSignature)
    {
        return label;
    }
    LabelText(boot.Bytes().data() + BootLabelOffset, label);
    if (label.View() == "NO NAME")
    {
        label = {};
    }
    return label;
}

Result<Filesystem*> Fat32FilesystemType::Mount(BlockDevice& volume, MountOptions options)
{
    const Result<Geometry> geometry = ReadVolumeGeometry(volume);
    if (!geometry)
    {
        return Failure(geometry);
    }
    if (!options.read_only)
    {
        return std::unexpected(Error::ReadOnly);
    }
    void* memory = Host::Allocate(sizeof(Fat32Filesystem));
    if (memory == nullptr)
    {
        return std::unexpected(Error::OutOfMemory);
    }
    Filesystem* filesystem = new (memory) Fat32Filesystem(volume, *geometry);
    return filesystem;
}

Status Fat32FilesystemType::Unmount(Filesystem& filesystem)
{
    Discard(filesystem);
    return {};
}

void Fat32FilesystemType::Discard(Filesystem& filesystem)
{
    auto& fat = static_cast<Fat32Filesystem&>(filesystem);
    fat.~Fat32Filesystem();
    Host::Free(&fat);
}

constinit Fat32FilesystemType fat32_type;

} // namespace

FilesystemType& Fat32Type()
{
    return fat32_type;
}

} // namespace FeatherDisk::Fat
