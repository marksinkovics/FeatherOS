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

constexpr std::uint32_t MinimumSectorShift = 9;
constexpr std::uint32_t MaximumSectorShift = 12;
constexpr std::uint32_t MaximumSectorSize = 1U << MaximumSectorShift;
constexpr std::uint32_t MaximumClusterShift = 25;
constexpr std::uint16_t BootSignature = 0xAA55;
constexpr std::uint32_t BootRegionSectors = 12;
constexpr std::uint32_t BootChecksumSector = 11;
constexpr std::uint32_t MinimumFatOffset = 24;
constexpr std::uint32_t FirstDataCluster = 2;
// Cluster numbers from 0xFFFFFFF7 up mark bad clusters and chain ends.
constexpr std::uint32_t MaximumClusters = 0xFFFFFFF5;
constexpr std::uint32_t EndOfChain = 0xFFFFFFF8;
constexpr std::uint32_t FreeCluster = 0;
constexpr std::uint16_t ActiveFatFlag = 0x0001;
constexpr std::uint32_t FileSystemRevisionMajor = 1;
constexpr std::uint32_t DirectoryEntrySize = 32;
constexpr std::uint64_t MaximumDirectorySize = 256ULL << 20;
constexpr std::uint8_t EndOfDirectory = 0x00;
constexpr std::uint8_t InUse = 0x80;
constexpr std::uint8_t Secondary = 0x40;
constexpr std::uint8_t Benign = 0x20;
constexpr std::uint8_t BitmapEntry = 0x81;
constexpr std::uint8_t UpcaseEntry = 0x82;
constexpr std::uint8_t LabelEntry = 0x83;
constexpr std::uint8_t FileEntry = 0x85;
constexpr std::uint8_t StreamEntry = 0xC0;
constexpr std::uint8_t NameEntry = 0xC1;
constexpr std::uint16_t DirectoryAttribute = 0x10;
constexpr std::uint8_t AllocationPossible = 0x01;
constexpr std::uint8_t NoFatChain = 0x02;
constexpr std::uint32_t MinimumSecondaryCount = 2;
constexpr std::uint32_t NameUnitsPerEntry = 15;
constexpr std::uint32_t MaximumNameUnits = 255;
constexpr std::uint32_t MaximumLabelUnits = 11;
constexpr std::uint32_t UpcaseUnits = 0x10000;
constexpr std::uint64_t MaximumUpcaseBytes = std::uint64_t{UpcaseUnits} * 2;
constexpr std::uint16_t UpcaseRun = 0xFFFF;
constexpr std::uint32_t CentisecondsPerSecond = 100;
constexpr std::uint32_t MaximumCentiseconds = 199;
constexpr std::uint8_t UtcOffsetValid = 0x80;
constexpr auto MaximumFileSize = static_cast<std::uint64_t>(INT64_MAX);
constexpr std::uint32_t ReadOnlyFileMode = 0444;
constexpr std::uint32_t ReadOnlyDirectoryMode = 0555;

// A node ID is where its file entry is: the cluster holding it and the entry's index there, so
// an entry set that runs into the next cluster is found again. ContiguousParent records that the
// parent directory is not chained through the FAT, which finding that next cluster needs. The
// root has no entry and is DirectoryNode alone (cluster 0 is never a data cluster).
constexpr NodeId DirectoryNode = NodeId{1} << 63;
constexpr NodeId ContiguousParent = NodeId{1} << 62;
constexpr std::uint32_t IndexBits = 20;
constexpr NodeId IndexMask = (NodeId{1} << IndexBits) - 1;
constexpr NodeId ClusterMask = 0xFFFFFFFFU;
constexpr NodeId RootNode = DirectoryNode;

using SectorBuffer = std::array<std::uint8_t, MaximumSectorSize>;
using Entry = std::array<std::uint8_t, DirectoryEntrySize>;

std::uint16_t Load16(const std::uint8_t* bytes)
{
    return LoadLittleEndian<std::uint16_t>(bytes);
}

std::uint32_t Load32(const std::uint8_t* bytes)
{
    return LoadLittleEndian<std::uint32_t>(bytes);
}

std::uint64_t Load64(const std::uint8_t* bytes)
{
    return LoadLittleEndian<std::uint64_t>(bytes);
}

template <typename T> std::unexpected<Error> Failure(const Result<T>& result)
{
    return std::unexpected(result.error());
}

std::uint64_t Min(std::uint64_t left, std::uint64_t right)
{
    return left < right ? left : right;
}

std::uint32_t RotateAdd32(std::uint32_t sum, std::uint8_t byte)
{
    return ((sum & 1U) != 0 ? 0x80000000U : 0) + (sum >> 1) + byte;
}

std::uint16_t RotateAdd16(std::uint16_t sum, std::uint8_t byte)
{
    return static_cast<std::uint16_t>(((sum & 1U) != 0 ? 0x8000U : 0) + (sum >> 1) + byte);
}

struct Geometry
{
    std::uint32_t sector_size;
    std::uint32_t sector_shift;
    std::uint32_t cluster_shift;
    std::uint32_t cluster_size;
    std::uint64_t fat_start;
    std::uint64_t heap_start;
    std::uint32_t cluster_count;
    std::uint32_t root_cluster;
    std::uint32_t active_fat;
};

// Sectors 0 to 10 of a boot region, with VolumeFlags and PercentInUse left out because they
// change without the checksum being rewritten; sector 11 repeats the result.
bool BootChecksumMatches(std::span<const std::uint8_t> region, std::uint32_t sector_size)
{
    std::uint32_t sum = 0;
    const std::size_t end = std::size_t{BootChecksumSector} * sector_size;
    for (std::size_t index = 0; index < end; ++index)
    {
        if (index == 106 || index == 107 || index == 112)
        {
            continue;
        }
        sum = RotateAdd32(sum, region[index]);
    }
    for (std::size_t offset = 0; offset < sector_size; offset += 4)
    {
        if (Load32(region.data() + end + offset) != sum)
        {
            return false;
        }
    }
    return true;
}

std::optional<Geometry> ReadGeometry(const std::uint8_t* boot, std::uint32_t sector_shift,
                                     std::uint64_t sector_count)
{
    constexpr std::string_view Name = "EXFAT   ";
    if (Load16(boot + 510) != BootSignature)
    {
        return std::nullopt;
    }
    for (std::size_t index = 0; index < Name.size(); ++index)
    {
        if (boot[3 + index] != static_cast<std::uint8_t>(Name[index]))
        {
            return std::nullopt;
        }
    }
    // Where a FAT boot sector keeps its BPB, exFAT must be zero, so FAT drivers leave it alone.
    for (std::size_t index = 11; index < 64; ++index)
    {
        if (boot[index] != 0)
        {
            return std::nullopt;
        }
    }
    const std::uint64_t volume_length = Load64(boot + 72);
    const std::uint32_t fat_offset = Load32(boot + 80);
    const std::uint32_t fat_length = Load32(boot + 84);
    const std::uint32_t heap_offset = Load32(boot + 88);
    const std::uint32_t cluster_count = Load32(boot + 92);
    const std::uint32_t root_cluster = Load32(boot + 96);
    const std::uint32_t revision = Load16(boot + 104);
    const std::uint32_t flags = Load16(boot + 106);
    const std::uint32_t bytes_shift = boot[108];
    const std::uint32_t cluster_sectors_shift = boot[109];
    const std::uint32_t fat_count = boot[110];
    if (bytes_shift != sector_shift || cluster_sectors_shift > MaximumClusterShift - bytes_shift ||
        fat_count < 1 || fat_count > 2 || (revision >> 8) != FileSystemRevisionMajor ||
        volume_length > sector_count || volume_length < 2ULL * BootRegionSectors ||
        fat_offset < MinimumFatOffset || cluster_count == 0 || cluster_count > MaximumClusters)
    {
        return std::nullopt;
    }
    const std::uint32_t active_fat = (flags & ActiveFatFlag) != 0 ? 1 : 0;
    const std::uint64_t fat_bytes = std::uint64_t{fat_length} << bytes_shift;
    if (active_fat >= fat_count || fat_bytes < (std::uint64_t{cluster_count} + 2) * 4 ||
        std::uint64_t{fat_offset} + std::uint64_t{fat_count} * fat_length > heap_offset ||
        heap_offset + (std::uint64_t{cluster_count} << cluster_sectors_shift) > volume_length ||
        root_cluster < FirstDataCluster || root_cluster - FirstDataCluster >= cluster_count)
    {
        return std::nullopt;
    }
    return Geometry{
        .sector_size = 1U << bytes_shift,
        .sector_shift = bytes_shift,
        .cluster_shift = bytes_shift + cluster_sectors_shift,
        .cluster_size = 1U << (bytes_shift + cluster_sectors_shift),
        .fat_start = fat_offset + std::uint64_t{active_fat} * fat_length,
        .heap_start = heap_offset,
        .cluster_count = cluster_count,
        .root_cluster = root_cluster,
        .active_fat = active_fat,
    };
}

// The main boot region, or the backup after it when the main one fails its checks.
Result<Geometry> ReadVolumeGeometry(BlockDevice& volume)
{
    const std::uint32_t sector_size = volume.SectorSize();
    std::uint32_t shift = MinimumSectorShift;
    while (shift < MaximumSectorShift && (1U << shift) != sector_size)
    {
        ++shift;
    }
    if ((1U << shift) != sector_size || volume.SectorCount() < 2ULL * BootRegionSectors)
    {
        return std::unexpected(Error::Unsupported);
    }
    HostBuffer region(std::size_t{BootRegionSectors} * sector_size);
    if (region.Empty())
    {
        return std::unexpected(Error::OutOfMemory);
    }
    for (const std::uint64_t first : {std::uint64_t{0}, std::uint64_t{BootRegionSectors}})
    {
        if (const Status read = volume.Read(first, region.Bytes()); !read)
        {
            return Failure(read);
        }
        if (!BootChecksumMatches(region.Bytes(), sector_size))
        {
            continue;
        }
        const std::optional<Geometry> geometry =
            ReadGeometry(region.Bytes().data(), shift, volume.SectorCount());
        if (geometry)
        {
            return *geometry;
        }
    }
    return std::unexpected(Error::Unsupported);
}

bool AppendUtf8(std::uint32_t code, char* text, std::uint32_t& length, std::uint32_t capacity)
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
    if (length + count > capacity)
    {
        return false;
    }
    for (std::uint32_t index = 0; index < count; ++index)
    {
        text[length++] = static_cast<char>(bytes[index]);
    }
    return true;
}

// Lone surrogates read as U+FFFD; false when the text does not fit or holds a NUL or '/'.
bool Utf16ToUtf8(std::span<const std::uint16_t> units, char* text, std::uint32_t& length,
                 std::uint32_t capacity)
{
    length = 0;
    for (std::size_t index = 0; index < units.size(); ++index)
    {
        std::uint32_t code = units[index];
        if (code >= 0xD800 && code < 0xDC00 && index + 1 < units.size() &&
            units[index + 1] >= 0xDC00 && units[index + 1] < 0xE000)
        {
            code = 0x10000 + ((code - 0xD800) << 10) + (units[index + 1] - 0xDC00);
            ++index;
        }
        else if (code >= 0xD800 && code < 0xE000)
        {
            code = 0xFFFD;
        }
        if (code == 0 || code == '/' || !AppendUtf8(code, text, length, capacity))
        {
            return false;
        }
    }
    return true;
}

// False on malformed UTF-8 or when the name has more than MaximumNameUnits units.
bool Utf8ToUtf16(std::string_view text, std::array<std::uint16_t, MaximumNameUnits>& units,
                 std::uint32_t& count)
{
    count = 0;
    for (std::size_t index = 0; index < text.size();)
    {
        const auto lead = static_cast<std::uint8_t>(text[index]);
        std::uint32_t code = lead;
        std::size_t extra = 0;
        if (lead >= 0xF0 && lead < 0xF8)
        {
            code = lead & 0x07U;
            extra = 3;
        }
        else if (lead >= 0xE0)
        {
            code = lead & 0x0FU;
            extra = 2;
        }
        else if (lead >= 0xC0)
        {
            code = lead & 0x1FU;
            extra = 1;
        }
        else if (lead >= 0x80)
        {
            return false;
        }
        if (lead >= 0xF8 || index + extra >= text.size())
        {
            return false;
        }
        for (std::size_t next = 1; next <= extra; ++next)
        {
            const auto byte = static_cast<std::uint8_t>(text[index + next]);
            if ((byte & 0xC0U) != 0x80)
            {
                return false;
            }
            code = (code << 6) | (byte & 0x3FU);
        }
        index += extra + 1;
        if (code > 0x10FFFF)
        {
            return false;
        }
        const std::uint32_t needed = code >= 0x10000 ? 2 : 1;
        if (count + needed > units.size())
        {
            return false;
        }
        if (code >= 0x10000)
        {
            code -= 0x10000;
            units[count++] = static_cast<std::uint16_t>(0xD800 + (code >> 10));
            units[count++] = static_cast<std::uint16_t>(0xDC00 + (code & 0x3FF));
        }
        else
        {
            units[count++] = static_cast<std::uint16_t>(code);
        }
    }
    return true;
}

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

// A DOS date and time in local time, ten-millisecond steps and the zone's offset in 15-minute
// steps when its valid bit is set; without one the time is read as UTC.
Timestamp ExFatTime(std::uint32_t stamp, std::uint8_t centiseconds, std::uint8_t utc_offset)
{
    const std::uint32_t date = stamp >> 16;
    const std::uint32_t time = stamp & 0xFFFFU;
    const std::uint32_t day = date & 0x1F;
    const std::uint32_t month = (date >> 5) & 0x0F;
    const std::int64_t year = 1980 + (date >> 9);
    if (day == 0 || month == 0 || month > 12)
    {
        return {};
    }
    std::int64_t seconds = DaysFromCivil(year, month, day) * 86400 +
                           std::int64_t{time >> 11} * 3600 + std::int64_t{(time >> 5) & 0x3F} * 60 +
                           std::int64_t{time & 0x1FU} * 2;
    std::uint32_t nanoseconds = 0;
    if (centiseconds <= MaximumCentiseconds)
    {
        seconds += centiseconds / CentisecondsPerSecond;
        nanoseconds = (centiseconds % CentisecondsPerSecond) * 10'000'000U;
    }
    if ((utc_offset & UtcOffsetValid) != 0)
    {
        std::int64_t quarters = utc_offset & 0x7F;
        quarters -= (quarters & 0x40) != 0 ? 0x80 : 0;
        seconds -= quarters * 15 * 60;
    }
    return {.seconds = seconds, .nanoseconds = nanoseconds};
}

// A run of clusters: chained through the FAT, or consecutive when contiguous.
struct Extent
{
    std::uint32_t first_cluster;
    std::uint64_t length;
    bool contiguous;
};

struct EntrySet
{
    std::uint16_t attributes;
    Extent data;
    std::uint64_t valid_length;
    Timestamp create_time;
    Timestamp modify_time;
    Timestamp access_time;
    std::array<std::uint16_t, MaximumNameUnits> name;
    std::uint32_t name_units;
    std::uint32_t entry_count;

    bool IsDirectory() const
    {
        return (attributes & DirectoryAttribute) != 0;
    }
};

// steps counts the clusters followed, which stops a directory whose chain loops.
struct Position
{
    std::uint32_t cluster;
    std::uint32_t index;
    std::uint64_t ordinal;
    std::uint32_t steps;
};

enum class SetState : std::uint8_t
{
    Valid,
    NotFile,
    Damaged,
};

struct ChainHint
{
    std::uint32_t first_cluster;
    std::uint32_t index;
    std::uint32_t cluster;
};

class ExFatFilesystem final : public Filesystem
{
public:
    ExFatFilesystem(BlockDevice& device, const Geometry& layout);
    ~ExFatFilesystem();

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

    // Finds the allocation bitmap and loads the up-case table.
    Status Load();
    // The root directory's volume label entry; false when it has none.
    Result<bool> RootLabel(VolumeLabel& label);

private:
    // set is null for primary entries other than files, which raw then holds.
    using Visit = bool (*)(void* context, const Entry& raw, const EntrySet* set,
                           const Position& at);

    bool IsDataCluster(std::uint32_t cluster) const;
    bool FitsVolume(const Extent& extent) const;
    std::uint64_t ClusterSector(std::uint32_t cluster) const;
    std::uint32_t EntriesPerCluster() const;
    Result<std::uint32_t> ReadFatEntry(std::uint32_t cluster);
    // The cluster after cluster, or FreeCluster at the end of the chain.
    Result<std::uint32_t> NextCluster(std::uint32_t cluster);
    // The index-th cluster of the extent, or FreeCluster when a chain ends before it.
    Result<std::uint32_t> Seek(const Extent& extent, std::uint32_t index);
    Status ReadInCluster(std::uint32_t cluster, std::uint32_t offset, std::span<std::uint8_t> out);
    Status ReadExtent(const Extent& extent, std::uint64_t offset, std::span<std::uint8_t> out);
    Status ReadEntry(const Position& at, Entry& entry);
    Result<bool> Locate(const Extent& directory, std::uint64_t ordinal, Position& at);
    Result<bool> Advance(const Extent& directory, Position& at);
    // Leaves at on the set's last entry when it is valid.
    Result<SetState> ReadSet(const Extent& directory, Position& at, EntrySet& set);
    bool ValidStream(const EntrySet& set) const;
    // Calls visit with each file set and other primary entry from entry ordinal start on, until
    // visit returns true (the result is then true) or the directory ends (false). Damaged sets
    // are skipped.
    Result<bool> Scan(const Extent& directory, std::uint64_t start, Visit visit, void* context);
    Result<SetState> LoadNode(NodeId node, EntrySet& set);
    Result<Extent> DirectoryOf(NodeId node);
    NodeId NodeOf(const EntrySet& set, const Position& at, const Extent& directory) const;
    Extent RootExtent() const;
    std::uint16_t Upcase(std::uint16_t unit) const;
    Status LoadUpcase(const Entry& entry);
    Result<std::uint64_t> CountFreeClusters();

    BlockDevice& volume;
    Geometry geometry;
    ChainHint hint{};
    std::optional<Extent> bitmap;
    std::optional<std::uint64_t> free_clusters;
    std::uint16_t* upcase = nullptr;
    std::uint64_t fat_buffer_sector = UINT64_MAX;
    std::uint64_t directory_buffer_sector = UINT64_MAX;
    SectorBuffer fat_buffer{};
    SectorBuffer directory_buffer{};
    SectorBuffer data_buffer{};
    SectorBuffer chunk_buffer{};
};

class ExFatFilesystemType final : public FilesystemType
{
public:
    constexpr ExFatFilesystemType() = default;

    std::string_view Name() const override;
    bool Probe(BlockDevice& volume) override;
    Result<Filesystem*> Mount(BlockDevice& volume, MountOptions options) override;
    Status Unmount(Filesystem& filesystem) override;
    void Discard(Filesystem& filesystem) override;
    VolumeLabel Label(BlockDevice& volume) override;
};

ExFatFilesystem::ExFatFilesystem(BlockDevice& device, const Geometry& layout)
    : volume(device), geometry(layout)
{
}

ExFatFilesystem::~ExFatFilesystem()
{
    Host::Free(upcase);
}

void* ExFatFilesystem::operator new(std::size_t /*size*/, void* place) noexcept
{
    return place;
}

bool ExFatFilesystem::IsDataCluster(std::uint32_t cluster) const
{
    return cluster >= FirstDataCluster && cluster - FirstDataCluster < geometry.cluster_count;
}

// An empty extent has no clusters to check; a contiguous one must end inside the heap.
bool ExFatFilesystem::FitsVolume(const Extent& extent) const
{
    if (extent.length == 0)
    {
        return true;
    }
    const std::uint64_t clusters = ((extent.length - 1) >> geometry.cluster_shift) + 1;
    if (!IsDataCluster(extent.first_cluster) || clusters > geometry.cluster_count)
    {
        return false;
    }
    return !extent.contiguous ||
           extent.first_cluster - FirstDataCluster + clusters <= geometry.cluster_count;
}

std::uint64_t ExFatFilesystem::ClusterSector(std::uint32_t cluster) const
{
    return geometry.heap_start + (std::uint64_t{cluster - FirstDataCluster}
                                  << (geometry.cluster_shift - geometry.sector_shift));
}

std::uint32_t ExFatFilesystem::EntriesPerCluster() const
{
    return geometry.cluster_size / DirectoryEntrySize;
}

Result<std::uint32_t> ExFatFilesystem::ReadFatEntry(std::uint32_t cluster)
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
    return Load32(fat_buffer.data() + byte % geometry.sector_size);
}

Result<std::uint32_t> ExFatFilesystem::NextCluster(std::uint32_t cluster)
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

Result<std::uint32_t> ExFatFilesystem::Seek(const Extent& extent, std::uint32_t index)
{
    if (!IsDataCluster(extent.first_cluster) || index >= geometry.cluster_count)
    {
        return std::unexpected(Error::Corrupt);
    }
    if (extent.contiguous)
    {
        if (extent.first_cluster - FirstDataCluster >= geometry.cluster_count - index)
        {
            return std::unexpected(Error::Corrupt);
        }
        return extent.first_cluster + index;
    }
    std::uint32_t at = 0;
    std::uint32_t cluster = extent.first_cluster;
    if (hint.first_cluster == extent.first_cluster && hint.index <= index)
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
            return FreeCluster;
        }
        cluster = *next;
        ++at;
    }
    hint = {.first_cluster = extent.first_cluster, .index = index, .cluster = cluster};
    return cluster;
}

Status ExFatFilesystem::ReadInCluster(std::uint32_t cluster, std::uint32_t offset,
                                      std::span<std::uint8_t> out)
{
    const std::uint32_t sector_size = geometry.sector_size;
    const std::uint64_t sectors_per_cluster = geometry.cluster_size / sector_size;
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
                Min(remaining / sector_size, sectors_per_cluster - position / sector_size);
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

// The caller keeps offset and out inside the extent's length.
Status ExFatFilesystem::ReadExtent(const Extent& extent, std::uint64_t offset,
                                   std::span<std::uint8_t> out)
{
    if (out.empty())
    {
        return {};
    }
    const std::uint32_t cluster_size = geometry.cluster_size;
    std::uint64_t index = offset >> geometry.cluster_shift;
    if (index >= geometry.cluster_count)
    {
        return std::unexpected(Error::Corrupt);
    }
    Result<std::uint32_t> cluster = Seek(extent, static_cast<std::uint32_t>(index));
    std::uint64_t done = 0;
    while (true)
    {
        if (!cluster)
        {
            return Failure(cluster);
        }
        if (*cluster == FreeCluster)
        {
            return std::unexpected(Error::Corrupt);
        }
        const auto within = static_cast<std::uint32_t>((offset + done) & (cluster_size - 1));
        const std::uint64_t count = Min(cluster_size - within, out.size() - done);
        if (const Status read = ReadInCluster(*cluster, within, out.subspan(done, count)); !read)
        {
            return read;
        }
        done += count;
        if (!extent.contiguous)
        {
            hint = {.first_cluster = extent.first_cluster,
                    .index = static_cast<std::uint32_t>(index),
                    .cluster = *cluster};
        }
        if (done == out.size())
        {
            return {};
        }
        ++index;
        if (extent.contiguous)
        {
            cluster = Seek(extent, static_cast<std::uint32_t>(Min(index, geometry.cluster_count)));
        }
        else
        {
            cluster = NextCluster(*cluster);
        }
    }
}

Status ExFatFilesystem::ReadEntry(const Position& at, Entry& entry)
{
    const std::uint64_t byte = std::uint64_t{at.index} * DirectoryEntrySize;
    const std::uint64_t sector = ClusterSector(at.cluster) + byte / geometry.sector_size;
    if (sector != directory_buffer_sector)
    {
        directory_buffer_sector = UINT64_MAX;
        if (const Status read =
                volume.Read(sector, std::span(directory_buffer).first(geometry.sector_size));
            !read)
        {
            return read;
        }
        directory_buffer_sector = sector;
    }
    const std::uint8_t* bytes = directory_buffer.data() + byte % geometry.sector_size;
    for (std::size_t index = 0; index < entry.size(); ++index)
    {
        entry[index] = bytes[index];
    }
    return {};
}

// False when ordinal is past the directory's end.
Result<bool> ExFatFilesystem::Locate(const Extent& directory, std::uint64_t ordinal, Position& at)
{
    const std::uint64_t byte = ordinal * DirectoryEntrySize;
    if (ordinal >= MaximumDirectorySize / DirectoryEntrySize || byte >= directory.length)
    {
        return false;
    }
    const std::uint64_t index = byte >> geometry.cluster_shift;
    const Result<std::uint32_t> cluster = Seek(directory, static_cast<std::uint32_t>(index));
    if (!cluster)
    {
        return Failure(cluster);
    }
    if (*cluster == FreeCluster)
    {
        return false;
    }
    at = {.cluster = *cluster,
          .index =
              static_cast<std::uint32_t>((byte & (geometry.cluster_size - 1)) / DirectoryEntrySize),
          .ordinal = ordinal,
          .steps = static_cast<std::uint32_t>(index)};
    return true;
}

Result<bool> ExFatFilesystem::Advance(const Extent& directory, Position& at)
{
    const std::uint64_t ordinal = at.ordinal + 1;
    if (ordinal >= MaximumDirectorySize / DirectoryEntrySize ||
        ordinal * DirectoryEntrySize >= directory.length)
    {
        return false;
    }
    at.ordinal = ordinal;
    if (++at.index < EntriesPerCluster())
    {
        return true;
    }
    at.index = 0;
    std::uint32_t next = at.cluster + 1;
    if (!directory.contiguous)
    {
        const Result<std::uint32_t> link = NextCluster(at.cluster);
        if (!link)
        {
            return Failure(link);
        }
        if (*link == FreeCluster)
        {
            return false;
        }
        next = *link;
    }
    // Only a chain that loops visits more clusters than the volume has.
    if (!IsDataCluster(next) || ++at.steps >= geometry.cluster_count)
    {
        return std::unexpected(Error::Corrupt);
    }
    at.cluster = next;
    return true;
}

bool ExFatFilesystem::ValidStream(const EntrySet& set) const
{
    if (set.valid_length > set.data.length || !FitsVolume(set.data))
    {
        return false;
    }
    if (set.IsDirectory() && set.data.length > MaximumDirectorySize)
    {
        return false;
    }
    return true;
}

Result<SetState> ExFatFilesystem::ReadSet(const Extent& directory, Position& at, EntrySet& set)
{
    Entry entry{};
    if (const Status read = ReadEntry(at, entry); !read)
    {
        return Failure(read);
    }
    if (entry[0] != FileEntry)
    {
        return SetState::NotFile;
    }
    const std::uint32_t secondary = entry[1];
    if (secondary < MinimumSecondaryCount)
    {
        return SetState::Damaged;
    }
    std::uint16_t checksum = 0;
    for (std::size_t index = 0; index < entry.size(); ++index)
    {
        if (index != 2 && index != 3)
        {
            checksum = RotateAdd16(checksum, entry[index]);
        }
    }
    const std::uint16_t stored = Load16(entry.data() + 2);
    set.attributes = Load16(entry.data() + 4);
    set.create_time = ExFatTime(Load32(entry.data() + 8), entry[20], entry[22]);
    set.modify_time = ExFatTime(Load32(entry.data() + 12), entry[21], entry[23]);
    set.access_time = ExFatTime(Load32(entry.data() + 16), 0, entry[24]);
    set.name_units = 0;
    std::uint32_t name_length = 0;
    std::uint32_t name_entries = 0;
    Position next = at;
    for (std::uint32_t index = 1; index <= secondary; ++index)
    {
        const Result<bool> more = Advance(directory, next);
        if (!more)
        {
            return Failure(more);
        }
        if (!*more)
        {
            return SetState::Damaged;
        }
        if (const Status read = ReadEntry(next, entry); !read)
        {
            return Failure(read);
        }
        if ((entry[0] & (InUse | Secondary)) != (InUse | Secondary))
        {
            return SetState::Damaged;
        }
        for (const std::uint8_t byte : entry)
        {
            checksum = RotateAdd16(checksum, byte);
        }
        if (index == 1)
        {
            name_length = entry[3];
            name_entries = (name_length + NameUnitsPerEntry - 1) / NameUnitsPerEntry;
            if (entry[0] != StreamEntry || name_length == 0 || name_entries + 1 > secondary)
            {
                return SetState::Damaged;
            }
            const std::uint8_t flags = entry[1];
            set.valid_length = Load64(entry.data() + 8);
            set.data = {.first_cluster = Load32(entry.data() + 20),
                        .length = Load64(entry.data() + 24),
                        .contiguous = (flags & NoFatChain) != 0};
            if ((flags & AllocationPossible) == 0 && set.data.length != 0)
            {
                return SetState::Damaged;
            }
        }
        else if (index <= name_entries + 1)
        {
            if (entry[0] != NameEntry)
            {
                return SetState::Damaged;
            }
            for (std::uint32_t unit = 0; unit < NameUnitsPerEntry && set.name_units < name_length;
                 ++unit)
            {
                set.name[set.name_units++] = Load16(entry.data() + 2 + std::size_t{unit} * 2);
            }
        }
        else if ((entry[0] & Benign) == 0)
        {
            return SetState::Damaged;
        }
    }
    if (checksum != stored || !ValidStream(set))
    {
        return SetState::Damaged;
    }
    set.entry_count = secondary + 1;
    at = next;
    return SetState::Valid;
}

Result<bool> ExFatFilesystem::Scan(const Extent& directory, std::uint64_t start, Visit visit,
                                   void* context)
{
    Position at{};
    Result<bool> more = Locate(directory, start, at);
    EntrySet set{};
    Entry entry{};
    while (true)
    {
        if (!more)
        {
            return Failure(more);
        }
        if (!*more)
        {
            return false;
        }
        if (const Status read = ReadEntry(at, entry); !read)
        {
            return Failure(read);
        }
        if (entry[0] == EndOfDirectory)
        {
            return false;
        }
        if (entry[0] == FileEntry)
        {
            Position end = at;
            const Result<SetState> state = ReadSet(directory, end, set);
            if (!state)
            {
                return Failure(state);
            }
            if (*state == SetState::Valid)
            {
                if (visit(context, entry, &set, at))
                {
                    return true;
                }
                at = end;
            }
        }
        else if ((entry[0] & (InUse | Secondary)) == InUse)
        {
            if (visit(context, entry, nullptr, at))
            {
                return true;
            }
        }
        more = Advance(directory, at);
    }
}

Result<SetState> ExFatFilesystem::LoadNode(NodeId node, EntrySet& set)
{
    const auto cluster = static_cast<std::uint32_t>((node >> IndexBits) & ClusterMask);
    const auto index = static_cast<std::uint32_t>(node & IndexMask);
    if (node == RootNode || !IsDataCluster(cluster) || index >= EntriesPerCluster() ||
        ((node & ~(DirectoryNode | ContiguousParent)) >> (IndexBits + 32)) != 0)
    {
        return std::unexpected(Error::NotFound);
    }
    // The parent's length is not known here; the set's checksum stands in for it.
    const Extent parent = {.first_cluster = cluster,
                           .length = MaximumDirectorySize,
                           .contiguous = (node & ContiguousParent) != 0};
    Position at = {.cluster = cluster, .index = index, .ordinal = 0, .steps = 0};
    const Result<SetState> state = ReadSet(parent, at, set);
    if (!state)
    {
        return state;
    }
    if (*state == SetState::NotFile || set.IsDirectory() != ((node & DirectoryNode) != 0))
    {
        return std::unexpected(Error::NotFound);
    }
    if (*state == SetState::Damaged)
    {
        return std::unexpected(Error::Corrupt);
    }
    return SetState::Valid;
}

Extent ExFatFilesystem::RootExtent() const
{
    return {.first_cluster = geometry.root_cluster,
            .length = MaximumDirectorySize,
            .contiguous = false};
}

Result<Extent> ExFatFilesystem::DirectoryOf(NodeId node)
{
    if (node == RootNode)
    {
        return RootExtent();
    }
    if ((node & DirectoryNode) == 0)
    {
        return std::unexpected(Error::NotDirectory);
    }
    EntrySet set{};
    if (const Result<SetState> state = LoadNode(node, set); !state)
    {
        return Failure(state);
    }
    return set.data;
}

NodeId ExFatFilesystem::NodeOf(const EntrySet& set, const Position& at,
                               const Extent& directory) const
{
    return (set.IsDirectory() ? DirectoryNode : 0) | (directory.contiguous ? ContiguousParent : 0) |
           (NodeId{at.cluster} << IndexBits) | at.index;
}

std::uint16_t ExFatFilesystem::Upcase(std::uint16_t unit) const
{
    if (upcase != nullptr)
    {
        return upcase[unit];
    }
    return unit >= 'a' && unit <= 'z' ? static_cast<std::uint16_t>(unit - 'a' + 'A') : unit;
}

// Stored compressed or not: 0xFFFF followed by a count leaves that many characters as they are.
Status ExFatFilesystem::LoadUpcase(const Entry& entry)
{
    const std::uint32_t stored = Load32(entry.data() + 4);
    const Extent extent = {.first_cluster = Load32(entry.data() + 20),
                           .length = Load64(entry.data() + 24),
                           .contiguous = false};
    if (extent.length == 0 || extent.length > MaximumUpcaseBytes || extent.length % 2 != 0 ||
        !FitsVolume(extent))
    {
        return std::unexpected(Error::Corrupt);
    }
    auto* table = static_cast<std::uint16_t*>(Host::Allocate(std::size_t{UpcaseUnits} * 2));
    if (table == nullptr)
    {
        return std::unexpected(Error::OutOfMemory);
    }
    for (std::uint32_t unit = 0; unit < UpcaseUnits; ++unit)
    {
        table[unit] = static_cast<std::uint16_t>(unit);
    }
    std::uint32_t sum = 0;
    std::uint32_t next = 0;
    bool run = false;
    for (std::uint64_t offset = 0; offset < extent.length;)
    {
        const std::uint64_t count = Min(geometry.sector_size, extent.length - offset);
        const std::span<std::uint8_t> chunk = std::span(chunk_buffer).first(count);
        if (const Status read = ReadExtent(extent, offset, chunk); !read)
        {
            Host::Free(table);
            return read;
        }
        for (std::size_t byte = 0; byte < count; byte += 2)
        {
            sum = RotateAdd32(RotateAdd32(sum, chunk[byte]), chunk[byte + 1]);
            const std::uint16_t unit = Load16(chunk.data() + byte);
            if (run)
            {
                next += unit;
                run = false;
            }
            else if (unit == UpcaseRun)
            {
                run = true;
            }
            else if (next < UpcaseUnits)
            {
                table[next++] = unit;
            }
        }
        offset += count;
    }
    if (sum != stored)
    {
        Host::Free(table);
        return std::unexpected(Error::Corrupt);
    }
    Host::Free(upcase);
    upcase = table;
    return {};
}

Result<std::uint64_t> ExFatFilesystem::CountFreeClusters()
{
    if (free_clusters)
    {
        return *free_clusters;
    }
    if (!bitmap)
    {
        return std::unexpected(Error::Corrupt);
    }
    const Extent map = *bitmap;
    const std::uint64_t bytes = (std::uint64_t{geometry.cluster_count} + 7) / 8;
    std::uint64_t used = 0;
    for (std::uint64_t offset = 0; offset < bytes;)
    {
        const std::uint64_t count = Min(geometry.sector_size, bytes - offset);
        const std::span<std::uint8_t> chunk = std::span(chunk_buffer).first(count);
        if (const Status read = ReadExtent(map, offset, chunk); !read)
        {
            return Failure(read);
        }
        for (std::size_t index = 0; index < count; ++index)
        {
            std::uint8_t byte = chunk[index];
            // Bits past the last cluster are not clusters.
            const std::uint64_t first_bit = (offset + index) * 8;
            if (first_bit + 8 > geometry.cluster_count)
            {
                const auto left = static_cast<std::uint32_t>(geometry.cluster_count - first_bit);
                byte &= static_cast<std::uint8_t>((1U << (left & 7U)) - 1);
            }
            // The freestanding kernel has no popcount helper to link against.
            for (; byte != 0; byte &= static_cast<std::uint8_t>(byte - 1))
            {
                ++used;
            }
        }
        offset += count;
    }
    free_clusters = geometry.cluster_count - used;
    return *free_clusters;
}

Status ExFatFilesystem::Load()
{
    struct Found
    {
        std::optional<Entry> bitmap;
        std::optional<Entry> upcase;
        std::uint32_t active_fat;
    } found{.bitmap = std::nullopt, .upcase = std::nullopt, .active_fat = geometry.active_fat};
    const Result<bool> scanned = Scan(
        RootExtent(), 0,
        [](void* context, const Entry& raw, const EntrySet* set, const Position&)
        {
            auto& state = *static_cast<Found*>(context);
            // With two FATs each has its bitmap, told apart by bit 0 of the flags.
            if (set == nullptr && raw[0] == BitmapEntry && !state.bitmap &&
                (raw[1] & 1U) == state.active_fat)
            {
                state.bitmap = raw;
            }
            else if (set == nullptr && raw[0] == UpcaseEntry && !state.upcase)
            {
                state.upcase = raw;
            }
            return state.bitmap.has_value() && state.upcase.has_value();
        },
        &found);
    if (!scanned)
    {
        return Failure(scanned);
    }
    if (!found.bitmap || !found.upcase)
    {
        return std::unexpected(Error::Corrupt);
    }
    const Extent map = {.first_cluster = Load32(found.bitmap->data() + 20),
                        .length = Load64(found.bitmap->data() + 24),
                        .contiguous = false};
    if (map.length < (std::uint64_t{geometry.cluster_count} + 7) / 8 || !FitsVolume(map))
    {
        return std::unexpected(Error::Corrupt);
    }
    bitmap = map;
    return LoadUpcase(*found.upcase);
}

Capabilities ExFatFilesystem::GetCapabilities() const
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

NodeId ExFatFilesystem::Root() const
{
    return RootNode;
}

Result<VolumeStatistics> ExFatFilesystem::Statistics()
{
    const Result<std::uint64_t> free = CountFreeClusters();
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

Result<NodeId> ExFatFilesystem::Lookup(NodeId directory, std::string_view name)
{
    const Result<Extent> extent = DirectoryOf(directory);
    if (!extent)
    {
        return Failure(extent);
    }
    if (name.empty())
    {
        return std::unexpected(Error::NotFound);
    }
    if (name == "." || (name == ".." && directory == RootNode))
    {
        return directory;
    }
    if (name.size() > MaximumNameLength)
    {
        return std::unexpected(Error::NameTooLong);
    }
    struct Search
    {
        std::array<std::uint16_t, MaximumNameUnits> units;
        std::uint32_t count;
        NodeId found;
        const Extent* directory;
        const ExFatFilesystem* self;
    } search{.units = {}, .count = 0, .found = 0, .directory = &*extent, .self = this};
    if (!Utf8ToUtf16(name, search.units, search.count))
    {
        return std::unexpected(Error::NotFound);
    }
    for (std::uint32_t index = 0; index < search.count; ++index)
    {
        search.units[index] = Upcase(search.units[index]);
    }
    const Result<bool> found = Scan(
        *extent, 0,
        [](void* context, const Entry&, const EntrySet* set, const Position& at)
        {
            auto& state = *static_cast<Search*>(context);
            if (set == nullptr || set->name_units != state.count)
            {
                return false;
            }
            for (std::uint32_t index = 0; index < state.count; ++index)
            {
                if (state.self->Upcase(set->name[index]) != state.units[index])
                {
                    return false;
                }
            }
            state.found = state.self->NodeOf(*set, at, *state.directory);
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

// Names longer than MaximumNameLength bytes of UTF-8 are left out, since no caller could use them.
Result<bool> ExFatFilesystem::ReadDirectory(NodeId directory, std::uint64_t& cookie,
                                            DirectoryEntry& entry)
{
    const Result<Extent> extent = DirectoryOf(directory);
    if (!extent)
    {
        return Failure(extent);
    }
    struct Listing
    {
        DirectoryEntry* entry;
        std::uint64_t* cookie;
        const Extent* directory;
        const ExFatFilesystem* self;
    } listing{.entry = &entry, .cookie = &cookie, .directory = &*extent, .self = this};
    return Scan(
        *extent, cookie,
        [](void* context, const Entry&, const EntrySet* set, const Position& at)
        {
            if (set == nullptr)
            {
                return false;
            }
            auto& state = *static_cast<Listing*>(context);
            DirectoryEntry& out = *state.entry;
            std::uint32_t length = 0;
            if (!Utf16ToUtf8(std::span(set->name).first(set->name_units), out.name.data(), length,
                             MaximumNameLength))
            {
                return false;
            }
            out.node = state.self->NodeOf(*set, at, *state.directory);
            out.type = set->IsDirectory() ? NodeType::Directory : NodeType::File;
            out.name_length = static_cast<std::uint16_t>(length);
            *state.cookie = at.ordinal + set->entry_count;
            return true;
        },
        &listing);
}

Result<Attributes> ExFatFilesystem::GetAttributes(NodeId node)
{
    Attributes attributes = {
        .node = node,
        .type = NodeType::Directory,
        .size = 0,
        .mode = ReadOnlyDirectoryMode,
        .owner = 0,
        .group = 0,
        .link_count = 1,
        .access_time = {},
        .modify_time = {},
        .change_time = {},
    };
    if (node == RootNode)
    {
        return attributes;
    }
    EntrySet set{};
    if (const Result<SetState> state = LoadNode(node, set); !state)
    {
        return Failure(state);
    }
    if (!set.IsDirectory())
    {
        attributes.type = NodeType::File;
        attributes.mode = ReadOnlyFileMode;
        attributes.size = set.data.length;
    }
    attributes.access_time = set.access_time;
    attributes.modify_time = set.modify_time;
    attributes.change_time = set.modify_time;
    return attributes;
}

// Bytes past ValidDataLength were never written and read as zeros.
Result<std::size_t> ExFatFilesystem::Read(NodeId node, std::uint64_t offset,
                                          std::span<std::uint8_t> buffer)
{
    if ((node & DirectoryNode) != 0)
    {
        return std::unexpected(Error::IsDirectory);
    }
    EntrySet set{};
    if (const Result<SetState> state = LoadNode(node, set); !state)
    {
        return Failure(state);
    }
    const std::uint64_t size = set.data.length;
    if (offset >= size || buffer.empty())
    {
        return 0;
    }
    const std::uint64_t length = Min(buffer.size(), size - offset);
    const std::uint64_t stored =
        offset < set.valid_length ? Min(length, set.valid_length - offset) : 0;
    if (const Status read = ReadExtent(set.data, offset, buffer.first(stored)); !read)
    {
        return Failure(read);
    }
    for (std::uint64_t index = stored; index < length; ++index)
    {
        buffer[index] = 0;
    }
    return length;
}

Result<std::size_t> ExFatFilesystem::Write(NodeId /*file*/, std::uint64_t /*offset*/,
                                           std::span<const std::uint8_t> /*data*/,
                                           Reserve /*reserve*/)
{
    return std::unexpected(Error::ReadOnly);
}

Status ExFatFilesystem::Truncate(NodeId /*file*/, std::uint64_t /*size*/)
{
    return std::unexpected(Error::ReadOnly);
}

Result<NodeId> ExFatFilesystem::Create(NodeId /*directory*/, std::string_view /*name*/,
                                       const NewNode& /*node*/)
{
    return std::unexpected(Error::ReadOnly);
}

Result<NodeId> ExFatFilesystem::MakeDirectory(NodeId /*directory*/, std::string_view /*name*/,
                                              const NewNode& /*node*/)
{
    return std::unexpected(Error::ReadOnly);
}

Status ExFatFilesystem::Remove(NodeId /*directory*/, std::string_view /*name*/)
{
    return std::unexpected(Error::ReadOnly);
}

Status ExFatFilesystem::RemoveDirectory(NodeId /*directory*/, std::string_view /*name*/)
{
    return std::unexpected(Error::ReadOnly);
}

Status ExFatFilesystem::Rename(NodeId /*from_directory*/, std::string_view /*from_name*/,
                               NodeId /*to_directory*/, std::string_view /*to_name*/,
                               Reserve /*reserve*/)
{
    return std::unexpected(Error::ReadOnly);
}

Status ExFatFilesystem::SetAttributes(NodeId /*node*/, const AttributeChanges& /*changes*/)
{
    return std::unexpected(Error::ReadOnly);
}

Status ExFatFilesystem::MakeReadOnly()
{
    return {};
}

Result<bool> ExFatFilesystem::RootLabel(VolumeLabel& label)
{
    return Scan(
        RootExtent(), 0,
        [](void* context, const Entry& raw, const EntrySet* set, const Position&)
        {
            if (set != nullptr || raw[0] != LabelEntry || raw[1] > MaximumLabelUnits)
            {
                return false;
            }
            std::array<std::uint16_t, MaximumLabelUnits> units{};
            for (std::uint32_t index = 0; index < raw[1]; ++index)
            {
                units[index] = Load16(raw.data() + 2 + std::size_t{index} * 2);
            }
            auto& out = *static_cast<VolumeLabel*>(context);
            if (!Utf16ToUtf8(std::span(units).first(raw[1]), out.text.data(), out.length,
                             MaximumLabelLength))
            {
                out = {};
            }
            return true;
        },
        &label);
}

std::string_view ExFatFilesystemType::Name() const
{
    return "exfat";
}

bool ExFatFilesystemType::Probe(BlockDevice& volume)
{
    return ReadVolumeGeometry(volume).has_value();
}

VolumeLabel ExFatFilesystemType::Label(BlockDevice& volume)
{
    VolumeLabel label{};
    const Result<Geometry> geometry = ReadVolumeGeometry(volume);
    if (!geometry)
    {
        return label;
    }
    void* memory = Host::Allocate(sizeof(ExFatFilesystem));
    if (memory == nullptr)
    {
        return label;
    }
    auto* filesystem = new (memory) ExFatFilesystem(volume, *geometry);
    const Result<bool> found = filesystem->RootLabel(label);
    Discard(*filesystem);
    if (!found || !*found)
    {
        label = {};
    }
    return label;
}

Result<Filesystem*> ExFatFilesystemType::Mount(BlockDevice& volume, MountOptions options)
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
    void* memory = Host::Allocate(sizeof(ExFatFilesystem));
    if (memory == nullptr)
    {
        return std::unexpected(Error::OutOfMemory);
    }
    auto* filesystem = new (memory) ExFatFilesystem(volume, *geometry);
    if (const Status loaded = filesystem->Load(); !loaded)
    {
        Discard(*filesystem);
        return std::unexpected(loaded.error());
    }
    return filesystem;
}

Status ExFatFilesystemType::Unmount(Filesystem& filesystem)
{
    Discard(filesystem);
    return {};
}

void ExFatFilesystemType::Discard(Filesystem& filesystem)
{
    auto& exfat = static_cast<ExFatFilesystem&>(filesystem);
    exfat.~ExFatFilesystem();
    Host::Free(&exfat);
}

constinit ExFatFilesystemType exfat_type;

} // namespace

FilesystemType& ExFatType()
{
    return exfat_type;
}

} // namespace FeatherDisk::Fat
