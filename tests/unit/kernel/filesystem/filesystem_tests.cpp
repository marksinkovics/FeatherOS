#include <catch2/catch_test_macros.hpp>

#include "kernel/files_caller.h"
#include "kernel/files.h"
#include "kernel/filesystem/drivers.h"
#include "kernel/filesystem/initramfs.h"
#include "kernel/filesystem/procfs.h"
#include "kernel/filesystem/tmpfs.h"
#include "kernel/filesystem/vfs.h"
#include "kernel/security/credentials.h"
#include "kernel/filesystem/devices.h"
#include "kernel/storage/block_device.h"
#include "kernel/storage/disk.h"
#include "kernel/storage/page_cache.h"

#include "support/filesystem_support.h"
#include "support/heap_failure.h"
#include "support/page_cache_host.h"

#include "fs/block_device.h"
#include "fs/ext2.h"
#include "fs/fat.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <expected>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <set>
#include <span>
#include <string>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

#include <unistd.h>

namespace
{

// As the kernel does at boot.
[[maybe_unused]] const bool built_in_mounted = FeatherOS::VFS::MountBuiltIn();

constexpr uint32_t DiskSectorCount = 5001;
constexpr uint32_t PartitionStart = 1;
constexpr uint32_t PartitionSectorCount = 5000;
constexpr uint32_t FatSizeSectors = 20;
constexpr uint32_t RootDirectorySectors = 1;
constexpr uint32_t RootDirectorySector = PartitionStart + 1 + FatSizeSectors;
constexpr uint32_t DataStartSector = RootDirectorySector + RootDirectorySectors;

std::vector<std::array<uint8_t, FeatherOS::BlockDevice::SectorSize>> disk;
std::atomic<uint32_t> flush_count = 0;
std::atomic<uint64_t> read_sector_count = 0;
std::atomic<uint64_t> write_sector_count = 0;
bool writes_fail = false;
bool reads_fail = false;
bool flushes_fail = false;
std::function<void(uint64_t, const void*)> on_write;
std::function<bool(uint64_t)> write_fails_at;

void WriteLittleEndian16(uint8_t* destination, uint16_t value)
{
    destination[0] = static_cast<uint8_t>(value);
    destination[1] = static_cast<uint8_t>(value >> 8);
}

void WriteLittleEndian32(uint8_t* destination, uint32_t value)
{
    destination[0] = static_cast<uint8_t>(value);
    destination[1] = static_cast<uint8_t>(value >> 8);
    destination[2] = static_cast<uint8_t>(value >> 16);
    destination[3] = static_cast<uint8_t>(value >> 24);
}

void AddRootFile(const std::string& contents)
{
    uint8_t* root = disk[RootDirectorySector].data();
    const char short_name[] = "BLOCK   TXT";
    std::memcpy(root, short_name, sizeof(short_name) - 1);
    root[11] = 0x20;
    WriteLittleEndian16(root + 26, 2);
    WriteLittleEndian32(root + 28, static_cast<uint32_t>(contents.size()));

    const uint32_t first_cluster_sector = DataStartSector;
    const uint32_t second_cluster_sector = DataStartSector + 1;
    const size_t first_chunk = contents.size() < FeatherOS::BlockDevice::SectorSize
                                   ? contents.size()
                                   : FeatherOS::BlockDevice::SectorSize;
    std::memcpy(disk[first_cluster_sector].data(), contents.data(), first_chunk);
    if (contents.size() > first_chunk)
    {
        std::memcpy(disk[second_cluster_sector].data(), contents.data() + first_chunk,
                    contents.size() - first_chunk);
    }

    uint8_t* fat = disk[PartitionStart + 1].data();
    WriteLittleEndian16(fat + 4, contents.size() > first_chunk ? 3 : 0xFFF8);
    WriteLittleEndian16(fat + 6, 0xFFF8);
}

void FormatFat16(uint32_t root_directory_sectors)
{
    disk.assign(DiskSectorCount, {});

    uint8_t* mbr = disk[0].data();
    uint8_t* partition = mbr + 446;
    partition[4] = 0x06;
    WriteLittleEndian32(partition + 8, PartitionStart);
    WriteLittleEndian32(partition + 12, PartitionSectorCount);
    mbr[510] = 0x55;
    mbr[511] = 0xAA;

    uint8_t* boot = disk[PartitionStart].data();
    WriteLittleEndian16(boot + 11, 512);
    boot[13] = 1;
    WriteLittleEndian16(boot + 14, 1);
    boot[16] = 1;
    WriteLittleEndian16(boot + 17, static_cast<uint16_t>(root_directory_sectors * 16));
    WriteLittleEndian16(boot + 19, PartitionSectorCount);
    boot[21] = 0xF8;
    WriteLittleEndian16(boot + 22, FatSizeSectors);
    boot[510] = 0x55;
    boot[511] = 0xAA;
}

void MakeFat16Disk(const std::string& contents)
{
    FormatFat16(RootDirectorySectors);
    AddRootFile(contents);
}

// Files /F0000.TXT, /F0001.TXT and so on, of two bytes each ('A' + n % 26, 'a' + n % 26), in a root
// directory that holds them all.
constexpr uint32_t ManyFilesCount = 1025;
constexpr uint32_t ManyFilesRootSectors = 80;

std::string ManyFileName(uint32_t number)
{
    char name[16];
    std::snprintf(name, sizeof(name), "/F%04u.TXT", number);
    return name;
}

void MakeManyFilesDisk()
{
    FormatFat16(ManyFilesRootSectors);
    const uint32_t root_sector = PartitionStart + 1 + FatSizeSectors;
    const uint32_t data_sector = root_sector + ManyFilesRootSectors;
    uint8_t* fat = disk[PartitionStart + 1].data();
    for (uint32_t number = 0; number < ManyFilesCount; ++number)
    {
        uint8_t* entry = disk[root_sector + number / 16].data() + (number % 16) * 32;
        char short_name[12];
        std::snprintf(short_name, sizeof(short_name), "F%04u   TXT", number);
        std::memcpy(entry, short_name, 11);
        entry[11] = 0x20;
        const uint32_t cluster = 2 + number;
        WriteLittleEndian16(entry + 26, static_cast<uint16_t>(cluster));
        WriteLittleEndian32(entry + 28, 2);
        WriteLittleEndian16(fat + cluster * 2, 0xFFF8);
        uint8_t* data = disk[data_sector + number].data();
        data[0] = static_cast<uint8_t>('A' + number % 26);
        data[1] = static_cast<uint8_t>('a' + number % 26);
    }
}

void WriteOctal(char* field, size_t field_size, uint64_t value)
{
    std::memset(field, '0', field_size);
    field[field_size - 1] = '\0';
    for (size_t index = field_size - 2; index > 0; --index)
    {
        field[index] = static_cast<char>('0' + (value & 7));
        value >>= 3;
    }
}

void AppendTarFile(std::vector<uint8_t>* archive, const std::string& path,
                   const std::string& contents, uint64_t mode = 0644, uint64_t user = 0)
{
    const size_t offset = archive->size();
    archive->resize(offset + 512 + (contents.size() + 511) / 512 * 512, 0);
    auto* header = reinterpret_cast<char*>(archive->data() + offset);
    std::memcpy(header, path.c_str(), path.size());
    WriteOctal(header + 100, 8, mode);
    WriteOctal(header + 108, 8, user);
    WriteOctal(header + 116, 8, user);
    WriteOctal(header + 124, 12, contents.size());
    WriteOctal(header + 136, 12, 0);
    std::memset(header + 148, ' ', 8);
    header[156] = '0';
    std::memcpy(header + 257, "ustar", 5);
    std::memcpy(header + 263, "00", 2);
    uint64_t checksum = 0;
    for (size_t index = 0; index < 512; ++index)
    {
        checksum += static_cast<uint8_t>(header[index]);
    }
    std::snprintf(header + 148, 8, "%06llo", static_cast<unsigned long long>(checksum));
    header[154] = '\0';
    header[155] = ' ';
    std::memcpy(archive->data() + offset + 512, contents.data(), contents.size());
}

std::vector<uint8_t> MakeTarArchive(const std::vector<std::pair<std::string, std::string>>& files)
{
    std::vector<uint8_t> archive;
    for (const auto& [path, contents] : files)
    {
        AppendTarFile(&archive, path, contents);
    }
    archive.resize(archive.size() + 2 * 512, 0);
    return archive;
}

std::vector<uint8_t> MakeTarArchive(const std::string& path, const std::string& contents)
{
    return MakeTarArchive({{path, contents}});
}

struct TarEntry
{
    std::string path;
    std::string contents;
    uint64_t mode;
    uint64_t user = 0;
};

std::vector<uint8_t> MakeTarArchiveWithModes(const std::vector<TarEntry>& entries)
{
    std::vector<uint8_t> archive;
    for (const TarEntry& entry : entries)
    {
        AppendTarFile(&archive, entry.path, entry.contents, entry.mode, entry.user);
    }
    archive.resize(archive.size() + 1024, 0);
    return archive;
}

} // namespace

namespace
{

class FakeDriver final : public FeatherOS::Storage::DiskDriver
{
public:
    FeatherOS::Storage::DiskInfo Info() override
    {
        FeatherOS::Storage::DiskInfo info = {};
        info.kind = FeatherOS::Storage::DiskKind::Virtio;
        info.sector_size = FeatherOS::BlockDevice::SectorSize;
        info.sector_count = disk.size();
        info.max_transfer_bytes = 64 * 1024;
        return info;
    }

    bool Gone() override
    {
        return false;
    }

    FeatherDisk::Status Read(uint64_t sector, uint32_t count, uint8_t* buffer) override
    {
        for (uint32_t index = 0; index < count; ++index)
        {
            ++read_sector_count;
            if (sector + index >= disk.size() || reads_fail)
            {
                return std::unexpected(FeatherDisk::Error::Io);
            }
            std::memcpy(buffer + index * FeatherOS::BlockDevice::SectorSize,
                        disk[sector + index].data(), FeatherOS::BlockDevice::SectorSize);
        }
        return {};
    }

    FeatherDisk::Status Write(uint64_t sector, uint32_t count, const uint8_t* buffer) override
    {
        for (uint32_t index = 0; index < count; ++index)
        {
            const uint64_t at = sector + index;
            if (at >= disk.size() || writes_fail || (write_fails_at && write_fails_at(at)))
            {
                return std::unexpected(FeatherDisk::Error::Io);
            }
            const uint8_t* data = buffer + index * FeatherOS::BlockDevice::SectorSize;
            ++write_sector_count;
            if (on_write)
            {
                on_write(at, data);
            }
            std::memcpy(disk[at].data(), data, FeatherOS::BlockDevice::SectorSize);
        }
        return {};
    }

    FeatherDisk::Status Flush() override
    {
        ++flush_count;
        if (flushes_fail)
        {
            return std::unexpected(FeatherDisk::Error::Io);
        }
        return {};
    }

    FeatherDisk::Status Stop() override
    {
        return std::unexpected(FeatherDisk::Error::Unsupported);
    }

    void Release() override {}
};

FakeDriver fake_driver;

bool RegisterBootDisk()
{
    if (!FeatherOS::Storage::Initialize())
    {
        return false;
    }
    FeatherOS::Storage::Disk* const disk = FeatherOS::Storage::Register(fake_driver);
    if (disk == nullptr)
    {
        return false;
    }
    FeatherOS::Filesystem::Drivers::SetBootDisk(*disk);
    return true;
}

// The kernel registers the virtio disk as vda and makes it the boot disk before any volume opens.
[[maybe_unused]] const bool boot_disk_registered = RegisterBootDisk();

} // namespace

TEST_CASE("USTAR initramfs exposes file contents")
{
    const std::string contents = "FeatherOS unit test archive";
    const std::vector<uint8_t> archive = MakeTarArchive("system/hello.txt", contents);
    REQUIRE(FeatherOS::Initramfs::Mount(archive.data(), archive.size()));

    FeatherOS::VFS::FileHandle file{};
    REQUIRE(FeatherOS::VFS::Open("hello.txt", &file));
    std::vector<char> output(contents.size());
    uint64_t bytes_read = 0;
    REQUIRE(FeatherOS::VFS::Read(&file, output.data(), output.size(), &bytes_read));
    REQUIRE(bytes_read == contents.size());
    REQUIRE(std::string(output.begin(), output.end()) == contents);
    FeatherOS::VFS::Close(&file);
}

TEST_CASE("USTAR initramfs directories are separate mounts, with etc copied to /etc")
{
    const std::vector<uint8_t> archive = MakeTarArchive({{"system/ls", "program"},
                                                         {"system/nested/deep", "hidden"},
                                                         {"etc/hosts", "127.0.0.1 localhost\n"},
                                                         {"etc/empty", ""},
                                                         {"stray", "outside"}});
    REQUIRE(FeatherOS::Initramfs::Mount(archive.data(), archive.size()));
    FeatherOS::Tmpfs::Reset();
    REQUIRE(FeatherOS::VFS::LoadEtc());

    FeatherOS::VFS::FileInfo info{};
    REQUIRE(FeatherOS::VFS::Stat("/etc/hosts", &info));
    REQUIRE(info.size == 20);
    REQUIRE(FeatherOS::VFS::Stat("/system/ls", &info));
    REQUIRE(FeatherOS::VFS::Stat("ls", &info));
    REQUIRE_FALSE(FeatherOS::VFS::Stat("/system/hosts", &info));
    REQUIRE_FALSE(FeatherOS::VFS::Stat("/etc/ls", &info));
    REQUIRE_FALSE(FeatherOS::VFS::Stat("stray", &info));
    REQUIRE(FeatherOS::VFS::IsDirectory("/etc"));
    REQUIRE(FeatherOS::VFS::IsReadOnly("/system/ls"));
    REQUIRE_FALSE(FeatherOS::VFS::IsReadOnly("/etc/hosts"));

    FeatherOS::Filesystem::DirectoryEntry entry{};
    REQUIRE(FeatherOS::VFS::ReadDirectory("/system", 0, &entry));
    REQUIRE(std::string(entry.name) == "ls");
    REQUIRE(FeatherOS::VFS::ReadDirectory("/system", 1, &entry));
    REQUIRE(std::string(entry.name) == "nested");
    REQUIRE_FALSE(FeatherOS::VFS::ReadDirectory("/system", 2, &entry));
    REQUIRE(FeatherOS::VFS::ReadDirectory("/etc", 0, &entry));
    REQUIRE(std::string(entry.name) == "hosts");
    REQUIRE(entry.size == 20);
    REQUIRE(FeatherOS::VFS::ReadDirectory("/etc", 1, &entry));
    REQUIRE(std::string(entry.name) == "empty");
    REQUIRE(entry.size == 0);
    REQUIRE_FALSE(FeatherOS::VFS::ReadDirectory("/etc", 2, &entry));

    // A change lasts until the next boot copies the archive's file again.
    FeatherOS::VFS::FileHandle file{};
    uint64_t count = 0;
    REQUIRE(FeatherOS::VFS::Open("/etc/hosts", &file));
    REQUIRE(FeatherOS::VFS::Truncate(&file, 0));
    REQUIRE(FeatherOS::VFS::Write(&file, "::1 me\n", 7, &count));
    FeatherOS::VFS::Close(&file);
    REQUIRE(FeatherOS::VFS::Stat("/etc/hosts", &info));
    REQUIRE(info.size == 7);
    REQUIRE(FeatherOS::VFS::LoadEtc());
    REQUIRE(FeatherOS::VFS::Stat("/etc/hosts", &info));
    REQUIRE(info.size == 20);
}

TEST_CASE("USTAR initramfs subfolders are read-only directories at any depth")
{
    std::vector<uint8_t> archive;
    const auto add_directory = [&archive](const std::string& path)
    {
        const size_t offset = archive.size();
        AppendTarFile(&archive, path, "", 0755);
        auto* header = reinterpret_cast<char*>(archive.data() + offset);
        header[156] = '5';
        std::memset(header + 148, ' ', 8);
        uint64_t checksum = 0;
        for (size_t index = 0; index < 512; ++index)
        {
            checksum += static_cast<uint8_t>(header[index]);
        }
        std::snprintf(header + 148, 8, "%06llo", static_cast<unsigned long long>(checksum));
    };
    add_directory("system/");
    add_directory("system/apps/");
    AppendTarFile(&archive, "system/apps/files.app", "files");
    add_directory("system/apps/empty/");
    AppendTarFile(&archive, "system/ls", "program");
    // No entry for the directories above it, and after other files, as `tar -r` appends.
    AppendTarFile(&archive, "system/gui/icons/dock/one", "1");
    AppendTarFile(&archive, "system/apps/notes.app", "notes");
    archive.resize(archive.size() + 1024, 0);
    REQUIRE(FeatherOS::Initramfs::Mount(archive.data(), archive.size()));

    const auto list = [](const char* path)
    {
        std::vector<std::string> names;
        FeatherOS::Filesystem::DirectoryEntry entry{};
        for (uint32_t index = 0; FeatherOS::VFS::ReadDirectory(path, index, &entry); ++index)
        {
            FeatherOS::VFS::FileInfo info{};
            REQUIRE(
                FeatherOS::VFS::Stat((std::string(path) + "/" + entry.name).c_str(), &info));
            REQUIRE(info.node == entry.node);
            const bool is_directory =
                (info.mode & FeatherOS::User::ModeTypeMask) == FeatherOS::User::ModeDirectory;
            names.push_back(std::string(entry.name) + (is_directory ? "/" : ""));
        }
        return names;
    };
    using Names = std::vector<std::string>;
    REQUIRE(list("/system") == Names{"apps/", "ls", "gui/"});
    REQUIRE(list("/system/apps") == Names{"files.app", "empty/", "notes.app"});
    REQUIRE(list("/system/apps/empty").empty());
    REQUIRE(list("/system/gui") == Names{"icons/"});
    REQUIRE(list("/system/gui/icons") == Names{"dock/"});
    REQUIRE(list("/system/gui/icons/dock") == Names{"one"});

    std::set<uint64_t> nodes;
    for (const char* path : {"/system/apps", "/system/apps/empty", "/system/gui",
                             "/system/gui/icons", "/system/gui/icons/dock", "/system/ls"})
    {
        FeatherOS::VFS::FileInfo info{};
        REQUIRE(FeatherOS::VFS::Stat(path, &info));
        REQUIRE(nodes.insert(info.node).second);
    }
    FeatherOS::VFS::FileInfo info{};
    REQUIRE(FeatherOS::VFS::Stat("/system/apps", &info));
    REQUIRE(info.mode == (FeatherOS::User::ModeDirectory | 0555));
    REQUIRE(info.owner == 0);
    REQUIRE(FeatherOS::VFS::IsDirectory("/system/apps"));
    REQUIRE(FeatherOS::VFS::IsReadOnly("/system/apps/files.app"));
    REQUIRE_FALSE(FeatherOS::VFS::IsDirectory("/system/ls"));
    REQUIRE_FALSE(FeatherOS::VFS::IsDirectory("/system/app"));
    REQUIRE_FALSE(FeatherOS::VFS::Stat("/system/apps/none", &info));
    REQUIRE_FALSE(FeatherOS::VFS::Stat("/system/ls/none", &info));
    FeatherOS::VFS::FileHandle file{};
    REQUIRE_FALSE(FeatherOS::VFS::Open("/system/apps", &file));
}

TEST_CASE("USTAR initramfs rejects a corrupt header checksum")
{
    std::vector<uint8_t> archive = MakeTarArchive("system/hello.txt", "contents");
    archive[0] ^= 1;
    REQUIRE(FeatherOS::Initramfs::Mount(archive.data(), archive.size()));
    FeatherOS::Initramfs::File file{};
    REQUIRE_FALSE(FeatherOS::Initramfs::Open("system", "hello.txt", &file));
}

TEST_CASE("USTAR initramfs rejects a truncated file payload")
{
    std::vector<uint8_t> archive = MakeTarArchive("system/hello.txt", std::string(700, 'x'));
    archive.resize(2 * 512);
    REQUIRE(FeatherOS::Initramfs::Mount(archive.data(), archive.size()));
    FeatherOS::Initramfs::File file{};
    REQUIRE_FALSE(FeatherOS::Initramfs::Open("system", "hello.txt", &file));
}

TEST_CASE("FAT16 VFS reads files across cluster boundaries")
{
    std::string contents(700, '\0');
    for (size_t index = 0; index < contents.size(); ++index)
    {
        contents[index] = static_cast<char>('A' + index % 26);
    }
    MakeFat16Disk(contents);
    REQUIRE(FeatherOS::VFS::MountBlockDevice());

    FeatherOS::VFS::FileInfo info{};
    REQUIRE(FeatherOS::VFS::Stat("/BLOCK.TXT", &info));
    REQUIRE(info.size == contents.size());

    FeatherOS::VFS::FileHandle file{};
    REQUIRE(FeatherOS::VFS::Open("/BLOCK.TXT", &file));
    std::vector<char> output(contents.size());
    uint64_t bytes_read = 0;
    REQUIRE(FeatherOS::VFS::Read(&file, output.data(), output.size(), &bytes_read));
    REQUIRE(bytes_read == contents.size());
    REQUIRE(std::string(output.begin(), output.end()) == contents);

    REQUIRE(FeatherOS::VFS::Seek(&file, 500));
    char boundary[32];
    REQUIRE(FeatherOS::VFS::Read(&file, boundary, sizeof(boundary), &bytes_read));
    REQUIRE(bytes_read == sizeof(boundary));
    REQUIRE(std::string(boundary, sizeof(boundary)) == contents.substr(500, sizeof(boundary)));

    FeatherOS::VFS::Close(&file);
    REQUIRE_FALSE(FeatherOS::VFS::Read(&file, boundary, sizeof(boundary), &bytes_read));
}

TEST_CASE("FAT16 mount rejects a malformed MBR signature")
{
    MakeFat16Disk("contents");
    disk[0][510] = 0;
    REQUIRE_FALSE(FeatherOS::VFS::MountBlockDevice());
}

TEST_CASE("FAT16 mount rejects unsupported bytes per sector")
{
    MakeFat16Disk("contents");
    WriteLittleEndian16(disk[PartitionStart].data() + 11, 1024);
    REQUIRE_FALSE(FeatherOS::VFS::MountBlockDevice());
}

TEST_CASE("FAT16 VFS reports missing files")
{
    MakeFat16Disk("contents");
    REQUIRE(FeatherOS::VFS::MountBlockDevice());
    FeatherOS::VFS::FileInfo info{};
    REQUIRE_FALSE(FeatherOS::VFS::Stat("/MISSING.TXT", &info));
}

TEST_CASE("FAT16 VFS rejects corrupt cluster chains")
{
    MakeFat16Disk(std::string(700, 'x'));
    WriteLittleEndian16(disk[PartitionStart + 1].data() + 4, 0xFFF7);
    REQUIRE(FeatherOS::VFS::MountBlockDevice());
    FeatherOS::VFS::FileHandle file{};
    REQUIRE(FeatherOS::VFS::Open("/BLOCK.TXT", &file));
    std::array<char, 700> contents{};
    uint64_t bytes_read = 0;
    REQUIRE_FALSE(FeatherOS::VFS::Read(&file, contents.data(), contents.size(), &bytes_read));
}

TEST_CASE("FAT16 VFS returns zero bytes at end of file")
{
    MakeFat16Disk("contents");
    REQUIRE(FeatherOS::VFS::MountBlockDevice());
    FeatherOS::VFS::FileHandle file{};
    REQUIRE(FeatherOS::VFS::Open("/BLOCK.TXT", &file));
    FeatherOS::VFS::FileInfo info{};
    REQUIRE(FeatherOS::VFS::Stat("/BLOCK.TXT", &info));
    REQUIRE(FeatherOS::VFS::Seek(&file, info.size));
    char byte;
    uint64_t bytes_read = 1;
    REQUIRE(FeatherOS::VFS::Read(&file, &byte, 1, &bytes_read));
    REQUIRE(bytes_read == 0);
}
namespace
{

std::string Pattern(size_t length)
{
    std::string text(length, '\0');
    for (size_t index = 0; index < length; ++index)
    {
        text[index] = static_cast<char>('a' + index % 23);
    }
    return text;
}

std::string ReadWhole(const char* path)
{
    FeatherOS::VFS::FileHandle file{};
    REQUIRE(FeatherOS::VFS::Open(path, &file));
    std::string contents(file.size, '\0');
    uint64_t bytes_read = 0;
    REQUIRE(FeatherOS::VFS::Read(&file, contents.data(), contents.size(), &bytes_read));
    REQUIRE(bytes_read == contents.size());
    FeatherOS::VFS::Close(&file);
    return contents;
}

FeatherOS::Filesystem::CoreDriver& RootVolume()
{
    FeatherOS::Filesystem::CoreDriver* const volume =
        FeatherOS::Filesystem::Drivers::VolumeOf(FeatherOS::VFS::MountedAt("/"));
    REQUIRE(volume != nullptr);
    return *volume;
}

uint64_t FreeDiskBlocks()
{
    FeatherDisk::VolumeStatistics statistics{};
    REQUIRE(RootVolume().Statistics(&statistics));
    return statistics.free_blocks;
}

uint16_t FatEntry(uint32_t cluster)
{
    const uint8_t* fat = disk[PartitionStart + 1].data();
    return static_cast<uint16_t>(fat[cluster * 2] | (fat[cluster * 2 + 1] << 8));
}

} // namespace

TEST_CASE("FAT16 creates a file and writes it across clusters")
{
    MakeFat16Disk("contents");
    REQUIRE(FeatherOS::VFS::MountBlockDevice());
    const uint64_t free_before = FreeDiskBlocks();

    FeatherOS::VFS::FileHandle file{};
    REQUIRE(FeatherOS::VFS::Create("/new.txt", &file));
    const std::string contents = Pattern(1500);
    for (size_t offset = 0; offset < contents.size(); offset += 333)
    {
        const size_t chunk = std::min<size_t>(333, contents.size() - offset);
        uint64_t written = 0;
        REQUIRE(FeatherOS::VFS::Write(&file, contents.data() + offset, chunk, &written));
        REQUIRE(written == chunk);
    }
    REQUIRE(file.size == contents.size());
    REQUIRE(FreeDiskBlocks() == free_before - 3);
    REQUIRE(std::memcmp(disk[RootDirectorySector].data() + 32, "NEW     TXT", 11) == 0);
    REQUIRE(ReadWhole("/NEW.TXT") == contents);
}

TEST_CASE("FAT16 overwrites in place and appends at a cluster boundary")
{
    MakeFat16Disk("contents");
    REQUIRE(FeatherOS::VFS::MountBlockDevice());
    FeatherOS::VFS::FileHandle file{};
    REQUIRE(FeatherOS::VFS::Create("/EDIT.BIN", &file));
    std::string expected = Pattern(512);
    uint64_t written = 0;
    REQUIRE(FeatherOS::VFS::Write(&file, expected.data(), expected.size(), &written));
    REQUIRE(FeatherOS::VFS::Write(&file, "tail", 4, &written));
    expected += "tail";
    REQUIRE(FeatherOS::VFS::Seek(&file, 100));
    REQUIRE(FeatherOS::VFS::Write(&file, "XYZ", 3, &written));
    expected.replace(100, 3, "XYZ");
    REQUIRE(file.size == expected.size());
    REQUIRE(ReadWhole("/EDIT.BIN") == expected);
}

TEST_CASE("FAT16 truncation frees the clusters a file no longer needs")
{
    MakeFat16Disk("contents");
    REQUIRE(FeatherOS::VFS::MountBlockDevice());
    FeatherOS::VFS::FileHandle file{};
    REQUIRE(FeatherOS::VFS::Create("/SHRINK.TXT", &file));
    const std::string contents = Pattern(2000);
    uint64_t written = 0;
    REQUIRE(FeatherOS::VFS::Write(&file, contents.data(), contents.size(), &written));
    const uint64_t free_full = FreeDiskBlocks();

    REQUIRE(FeatherOS::VFS::Truncate(&file, 600));
    REQUIRE(FreeDiskBlocks() == free_full + 2);
    REQUIRE(ReadWhole("/SHRINK.TXT") == contents.substr(0, 600));
    REQUIRE_FALSE(FeatherOS::VFS::Truncate(&file, 601));

    REQUIRE(FeatherOS::VFS::Truncate(&file, 0));
    REQUIRE(FreeDiskBlocks() == free_full + 4);
    // An empty file owns no cluster.
    REQUIRE(disk[RootDirectorySector][32 + 26] == 0);
    REQUIRE(disk[RootDirectorySector][32 + 27] == 0);
    REQUIRE(ReadWhole("/SHRINK.TXT").empty());
}

TEST_CASE("FAT16 removal frees the chain and the directory slot")
{
    MakeFat16Disk(std::string(700, 'x'));
    REQUIRE(FeatherOS::VFS::MountBlockDevice());
    const uint64_t free_before = FreeDiskBlocks();
    REQUIRE(FeatherOS::VFS::Remove("/BLOCK.TXT"));
    FeatherOS::VFS::FileInfo info{};
    REQUIRE_FALSE(FeatherOS::VFS::Stat("/BLOCK.TXT", &info));
    REQUIRE(FreeDiskBlocks() == free_before + 2);
    REQUIRE(FatEntry(2) == 0);
    REQUIRE(FatEntry(3) == 0);
    REQUIRE(disk[RootDirectorySector][0] == 0xE5);
    REQUIRE_FALSE(FeatherOS::VFS::Remove("/BLOCK.TXT"));

    FeatherOS::VFS::FileHandle file{};
    REQUIRE(FeatherOS::VFS::Create("/AGAIN.TXT", &file));
    REQUIRE(file.node.id == 0);
}

TEST_CASE("FAT16 rejects bad names, duplicates, read-only paths, and a full root directory")
{
    MakeFat16Disk("contents");
    REQUIRE(FeatherOS::VFS::MountBlockDevice());
    FeatherOS::VFS::FileHandle file{};
    REQUIRE_FALSE(FeatherOS::VFS::Create("/BLOCK.TXT", &file));
    REQUIRE_FALSE(FeatherOS::VFS::Create("/BAD*.TXT", &file));
    REQUIRE_FALSE(FeatherOS::VFS::Create(("/" + std::string(64, 'n')).c_str(), &file));
    REQUIRE_FALSE(FeatherOS::VFS::Create("/trailing.", &file));
    REQUIRE_FALSE(FeatherOS::VFS::Create("/a:b", &file));
    REQUIRE_FALSE(FeatherOS::VFS::Create("/system/hello.txt", &file));
    REQUIRE_FALSE(FeatherOS::VFS::Remove("/system/hello.txt"));
    REQUIRE_FALSE(FeatherOS::VFS::MakeDirectory("/system/sub"));

    // The fixture's root directory has 16 entries, and BLOCK.TXT uses one.
    for (int index = 0; index < 15; ++index)
    {
        const std::string path = "/F" + std::to_string(index) + ".TXT";
        REQUIRE(FeatherOS::VFS::Create(path.c_str(), &file));
    }
    REQUIRE_FALSE(FeatherOS::VFS::Create("/FULL.TXT", &file));
}

TEST_CASE("FAT16 stops a write cleanly when the disk is full")
{
    MakeFat16Disk("contents");
    REQUIRE(FeatherOS::VFS::MountBlockDevice());
    // Leave exactly one free cluster.
    const uint64_t free_clusters = FreeDiskBlocks();
    uint32_t marked = 0;
    for (uint32_t cluster = 3; marked + 1 < free_clusters; ++cluster)
    {
        uint8_t* entry = disk[PartitionStart + 1 + cluster / 256].data() + (cluster % 256) * 2;
        if (entry[0] == 0 && entry[1] == 0)
        {
            entry[0] = 0xFF;
            entry[1] = 0xFF;
            ++marked;
        }
    }
    HostPageCache::InvalidateAll();
    REQUIRE(FreeDiskBlocks() == 1);

    FeatherOS::VFS::FileHandle file{};
    REQUIRE(FeatherOS::VFS::Create("/FULL.TXT", &file));
    const std::string contents = Pattern(1000);
    uint64_t written = 0;
    REQUIRE_FALSE(FeatherOS::VFS::Write(&file, contents.data(), contents.size(), &written));
    REQUIRE(written == 512);
    REQUIRE(file.size == 512);
    REQUIRE(ReadWhole("/FULL.TXT") == contents.substr(0, 512));
}

TEST_CASE("FAT16 refuses to free a looping cluster chain")
{
    MakeFat16Disk(std::string(700, 'x'));
    REQUIRE(FeatherOS::VFS::MountBlockDevice());
    WriteLittleEndian16(disk[PartitionStart + 1].data() + 6, 2);
    HostPageCache::InvalidateAll();
    REQUIRE_FALSE(FeatherOS::VFS::Remove("/BLOCK.TXT"));
}

namespace
{

using FeatherOS::User::OpenAppend;
using FeatherOS::User::OpenCreate;
using FeatherOS::User::OpenExclusive;
using FeatherOS::User::OpenRead;
using FeatherOS::User::OpenTruncate;
using FeatherOS::User::OpenWrite;

} // namespace

TEST_CASE("file descriptors start at 3, and the table grows to the soft limit")
{
    using namespace FeatherOS;
    MakeFat16Disk("contents");
    REQUIRE(VFS::MountBlockDevice());
    Files::Table table{};
    REQUIRE(Files::OpenConsole(&table, nullptr));
    REQUIRE(table.capacity == 32);
    std::vector<uint64_t> descriptors;
    for (uint64_t index = 0; index < User::DefaultDescriptorLimit - 3; ++index)
    {
        const uint64_t descriptor =
            Files::Open(&table, "/BLOCK.TXT", OpenRead, FeatherOS::Testing::Root());
        REQUIRE(descriptor == User::StandardError + 1 + index);
        descriptors.push_back(descriptor);
    }
    REQUIRE(table.capacity == User::DefaultDescriptorLimit);
    REQUIRE(Files::Open(&table, "/BLOCK.TXT", OpenRead, FeatherOS::Testing::Root()) ==
            User::SyscallErrorTooManyOpenFiles);
    REQUIRE(Files::CountOpen(&table) == User::DefaultDescriptorLimit);
    REQUIRE(Files::Close(&table, 100) == 0);
    REQUIRE(Files::Open(&table, "/BLOCK.TXT", OpenRead, FeatherOS::Testing::Root()) == 100);
    Files::CloseAll(&table);
    REQUIRE(table.slots == nullptr);
    REQUIRE(table.capacity == 0);
    REQUIRE(Files::Close(&table, 0) == User::SyscallErrorBadDescriptor);
    REQUIRE(Files::Close(&table, descriptors[0]) == User::SyscallErrorBadDescriptor);
}

TEST_CASE("descriptor numbers are bounded by the soft limit, lookups by the capacity")
{
    using namespace FeatherOS;
    MakeFat16Disk("contents");
    REQUIRE(VFS::MountBlockDevice());
    Files::Table table{};
    REQUIRE(Files::OpenConsole(&table, nullptr));
    const uint64_t file = Files::Open(&table, "/BLOCK.TXT", OpenRead, FeatherOS::Testing::Root());
    REQUIRE(file == 3);
    REQUIRE(Files::Duplicate(&table, file, 200, 0) == 200);
    REQUIRE(table.capacity == 256);
    REQUIRE(Files::Duplicate(&table, file, 255, User::DuplicateExact) == 255);
    REQUIRE(Files::Duplicate(&table, file, 256, User::DuplicateExact) ==
            User::SyscallErrorBadDescriptor);
    REQUIRE(Files::Duplicate(&table, file, 256, 0) == User::SyscallErrorInvalidArgument);
    REQUIRE(Files::Duplicate(&table, file, 900, User::DuplicateExact) ==
            User::SyscallErrorBadDescriptor);
    REQUIRE(Files::Close(&table, 5000) == User::SyscallErrorBadDescriptor);
    REQUIRE(Files::KindOf(&table, 1ULL << 40) == Files::Kind::None);
    REQUIRE(Files::KindOf(&table, 255) == Files::Kind::File);
    REQUIRE(Files::KindOf(&table, 256) == Files::Kind::None);
    Files::CloseAll(&table);
}

TEST_CASE("an exact duplicate far above the capacity grows the table to the limit")
{
    using namespace FeatherOS;
    MakeFat16Disk("contents");
    REQUIRE(VFS::MountBlockDevice());
    Files::Table table{};
    REQUIRE(Files::OpenConsole(&table, nullptr));
    const User::ResourceLimits raised = {1024, 1024};
    REQUIRE(Files::DescriptorLimits(&table, &raised, nullptr) == 0);
    const uint64_t file = Files::Open(&table, "/BLOCK.TXT", OpenRead, FeatherOS::Testing::Root());
    REQUIRE(table.capacity == 32);
    REQUIRE(Files::Duplicate(&table, file, 900, User::DuplicateExact) == 900);
    REQUIRE(table.capacity == 1024);
    REQUIRE(Files::KindOf(&table, file) == Files::Kind::File);
    REQUIRE(Files::Duplicate(&table, file, 1023, 0) == 1023);
    REQUIRE(Files::Duplicate(&table, file, 1024, User::DuplicateExact) ==
            User::SyscallErrorBadDescriptor);
    Files::CloseAll(&table);
}

TEST_CASE("the descriptor limits are read, lowered, raised and checked")
{
    using namespace FeatherOS;
    MakeFat16Disk("contents");
    REQUIRE(VFS::MountBlockDevice());
    Files::Table table{};
    REQUIRE(Files::OpenConsole(&table, nullptr));
    User::ResourceLimits limits = {};
    REQUIRE(Files::DescriptorLimits(&table, nullptr, &limits) == 0);
    REQUIRE(limits.current == 256);
    REQUIRE(limits.maximum == 1024);

    for (uint64_t index = 3; index <= 50; ++index)
    {
        REQUIRE(Files::Open(&table, "/BLOCK.TXT", OpenRead, FeatherOS::Testing::Root()) == index);
    }
    const User::ResourceLimits lowered = {40, 1024};
    REQUIRE(Files::DescriptorLimits(&table, &lowered, &limits) == 0);
    REQUIRE(limits.current == 256);
    REQUIRE(Files::Open(&table, "/BLOCK.TXT", OpenRead, FeatherOS::Testing::Root()) ==
            User::SyscallErrorTooManyOpenFiles);
    char byte[1];
    for (uint64_t index = 41; index <= 50; ++index)
    {
        REQUIRE(Files::Read(&table, index, byte, 1) == 1);
        REQUIRE(Files::Close(&table, index) == 0);
    }
    REQUIRE(Files::Open(&table, "/BLOCK.TXT", OpenRead, FeatherOS::Testing::Root()) ==
            User::SyscallErrorTooManyOpenFiles);
    REQUIRE(Files::Close(&table, 10) == 0);
    REQUIRE(Files::Open(&table, "/BLOCK.TXT", OpenRead, FeatherOS::Testing::Root()) == 10);

    const User::ResourceLimits wider = {300, 1024};
    REQUIRE(Files::DescriptorLimits(&table, &wider, nullptr) == 0);
    uint64_t last = 0;
    for (;;)
    {
        const uint64_t descriptor =
            Files::Open(&table, "/BLOCK.TXT", OpenRead, FeatherOS::Testing::Root());
        if (User::IsSyscallError(descriptor))
        {
            REQUIRE(descriptor == User::SyscallErrorTooManyOpenFiles);
            break;
        }
        last = descriptor;
    }
    REQUIRE(last == 299);
    REQUIRE(table.capacity == 300);

    const User::ResourceLimits soft_above_hard = {500, 400};
    const User::ResourceLimits hard_above_ceiling = {10, 2000};
    const User::ResourceLimits infinite = {10, UINT64_MAX};
    REQUIRE(Files::DescriptorLimits(&table, &soft_above_hard, nullptr) ==
            User::SyscallErrorInvalidArgument);
    REQUIRE(Files::DescriptorLimits(&table, &hard_above_ceiling, nullptr) ==
            User::SyscallErrorNotPermitted);
    REQUIRE(Files::DescriptorLimits(&table, &infinite, nullptr) == User::SyscallErrorNotPermitted);
    REQUIRE(Files::DescriptorLimits(&table, nullptr, &limits) == 0);
    REQUIRE(limits.current == 300);
    REQUIRE(limits.maximum == 1024);
    const User::ResourceLimits low_hard = {10, 100};
    const User::ResourceLimits high_again = {10, 1024};
    REQUIRE(Files::DescriptorLimits(&table, &low_hard, nullptr) == 0);
    REQUIRE(Files::DescriptorLimits(&table, &high_again, nullptr) == 0);
    REQUIRE(Files::DescriptorLimits(&table, nullptr, &limits) == 0);
    REQUIRE(limits.current == 10);
    REQUIRE(limits.maximum == 1024);
    Files::CloseAll(&table);
}

TEST_CASE("a child inherits the open descriptors that are not close-on-exec, and the limits")
{
    using namespace FeatherOS;
    MakeFat16Disk("contents");
    REQUIRE(VFS::MountBlockDevice());
    Files::Table parent{};
    REQUIRE(Files::OpenConsole(&parent, nullptr));
    const User::ResourceLimits limits = {300, 1024};
    REQUIRE(Files::DescriptorLimits(&parent, &limits, nullptr) == 0);
    REQUIRE(Files::Open(&parent, "/BLOCK.TXT", OpenRead | User::OpenCloseOnExec,
                        FeatherOS::Testing::Root()) == 3);
    const uint64_t shared =
        Files::Open(&parent, "/BLOCK.TXT", OpenRead, FeatherOS::Testing::Root());
    REQUIRE(Files::Duplicate(&parent, shared, 200, 0) == 200);
    REQUIRE(parent.capacity == 256);

    Files::Table child{};
    REQUIRE(Files::Inherit(&child, &parent));
    REQUIRE(child.capacity == 256);
    REQUIRE(child.soft_limit == 300);
    REQUIRE(child.hard_limit == 1024);
    REQUIRE(Files::KindOf(&child, 0) == Files::Kind::Terminal);
    REQUIRE(Files::KindOf(&child, 2) == Files::Kind::Terminal);
    REQUIRE(Files::KindOf(&child, 3) == Files::Kind::None);
    REQUIRE(Files::KindOf(&child, 200) == Files::Kind::File);
    REQUIRE(Files::CountOpen(&child) == 5);
    char text[3] = {};
    REQUIRE(Files::Read(&child, 200, text, 3) == 3);
    REQUIRE(Files::Read(&parent, 200, text, 3) == 3);
    REQUIRE(std::string(text, 3) == "ten");
    Files::CloseAll(&parent);
    Files::CloseAll(&child);
    REQUIRE(Files::Remove("/BLOCK.TXT", FeatherOS::Testing::Root()) == 0);
}

TEST_CASE("Inherit with a bound gives only the descriptors below it, exactly")
{
    using namespace FeatherOS;
    MakeFat16Disk("contents");
    REQUIRE(VFS::MountBlockDevice());
    Files::Table parent{};
    REQUIRE(Files::OpenConsole(&parent, nullptr));
    REQUIRE(Files::Open(&parent, "/BLOCK.TXT", OpenRead, FeatherOS::Testing::Root()) == 3);
    REQUIRE(Files::Open(&parent, "/BLOCK.TXT", OpenRead | User::OpenCloseOnExec,
                        FeatherOS::Testing::Root()) == 4);
    REQUIRE(Files::Open(&parent, "/BLOCK.TXT", OpenRead, FeatherOS::Testing::Root()) == 5);
    REQUIRE(Files::Duplicate(&parent, 5, 40, 0) == 40);

    // The number of descriptors the child ends up with, and which ones, for each bound.
    struct Case
    {
        uint32_t bound;
        uint32_t open;
        int64_t last;
    };
    const Case cases[] = {
        {0, 0, -1}, {1, 1, 0},  {2, 2, 1},   {3, 3, 2},   {4, 4, 3},     {5, 4, 3},
        {6, 5, 5},  {40, 5, 5}, {41, 6, 40}, {42, 6, 40}, {1024, 6, 40}, {Files::InheritAll, 6, 40},
    };
    for (const Case& expected : cases)
    {
        INFO("bound " << expected.bound);
        Files::Table child{};
        REQUIRE(Files::Inherit(&child, &parent, expected.bound));
        REQUIRE(Files::CountOpen(&child) == expected.open);
        int64_t last = -1;
        for (uint32_t descriptor = 0; descriptor < 64; ++descriptor)
        {
            if (Files::KindOf(&child, descriptor) != Files::Kind::None)
            {
                last = descriptor;
                REQUIRE(descriptor < expected.bound);
            }
        }
        REQUIRE(last == expected.last);
        // The limits come along whatever the bound.
        REQUIRE(child.soft_limit == parent.soft_limit);
        REQUIRE(child.hard_limit == parent.hard_limit);
        Files::CloseAll(&child);
    }
    // What was left out is still the parent's alone, and what was shared is closed once by each.
    REQUIRE(Files::CountOpen(&parent) == 7);
    char text[3] = {};
    REQUIRE(Files::Read(&parent, 40, text, 3) == 3);
    Files::CloseAll(&parent);
    REQUIRE(Files::Remove("/BLOCK.TXT", FeatherOS::Testing::Root()) == 0);
}

TEST_CASE("a pipe's two ends can straddle a growth of the table")
{
    using namespace FeatherOS;
    MakeFat16Disk("contents");
    REQUIRE(VFS::MountBlockDevice());
    Files::Table table{};
    REQUIRE(Files::OpenConsole(&table, nullptr));
    for (uint64_t index = 3; index < 31; ++index)
    {
        REQUIRE(Files::Open(&table, "/BLOCK.TXT", OpenRead, FeatherOS::Testing::Root()) == index);
    }
    uint64_t read_end = 0;
    uint64_t write_end = 0;
    REQUIRE(Files::CreatePipe(&table, 0, &read_end, &write_end) == 0);
    REQUIRE(read_end == 31);
    REQUIRE(write_end == 32);
    REQUIRE(table.capacity == 64);
    REQUIRE(Files::Write(&table, write_end, "ok", 2) == 2);
    char text[2] = {};
    REQUIRE(Files::Read(&table, read_end, text, 2) == 2);
    REQUIRE(std::string(text, 2) == "ok");
    REQUIRE(Files::KindOf(&table, 3) == Files::Kind::File);
    Files::CloseAll(&table);
}

TEST_CASE("a table that cannot grow fails with no memory and keeps what it has")
{
    using namespace FeatherOS;
    MakeFat16Disk("contents");
    REQUIRE(VFS::MountBlockDevice());
    Files::Table table{};
    REQUIRE(Files::OpenConsole(&table, nullptr));
    for (uint64_t index = 3; index < 32; ++index)
    {
        REQUIRE(Files::Open(&table, "/BLOCK.TXT", OpenRead, FeatherOS::Testing::Root()) == index);
    }
    {
        const Memory::Testing::FailZeroedAllocations fail(64, sizeof(Files::Slot));
        REQUIRE(Files::Open(&table, "/BLOCK.TXT", OpenRead, FeatherOS::Testing::Root()) ==
                User::SyscallErrorNoMemory);
        REQUIRE(Files::Duplicate(&table, 3, 40, User::DuplicateExact) ==
                User::SyscallErrorNoMemory);
        uint64_t read_end = 0;
        uint64_t write_end = 0;
        REQUIRE(Files::CreatePipe(&table, 0, &read_end, &write_end) == User::SyscallErrorNoMemory);
        REQUIRE(table.capacity == 32);
    }
    REQUIRE(Files::CountOpen(&table) == 32);
    REQUIRE(Files::Open(&table, "/BLOCK.TXT", OpenRead, FeatherOS::Testing::Root()) == 32);
    REQUIRE(table.capacity == 64);

    Files::Table child{};
    {
        const Memory::Testing::FailZeroedAllocations fail(64, sizeof(Files::Slot));
        REQUIRE_FALSE(Files::Inherit(&child, &table));
        REQUIRE(child.slots == nullptr);
        REQUIRE(child.capacity == 0);
    }
    REQUIRE(Files::Inherit(&child, &table));
    Files::CloseAll(&child);
    Files::CloseAll(&table);
    REQUIRE(Files::Remove("/BLOCK.TXT", FeatherOS::Testing::Root()) == 0);
}

TEST_CASE("file descriptors validate flags and access modes")
{
    MakeFat16Disk("contents");
    REQUIRE(FeatherOS::VFS::MountBlockDevice());
    const std::vector<uint8_t> archive = MakeTarArchive("system/hello.txt", "archive");
    REQUIRE(FeatherOS::Initramfs::Mount(archive.data(), archive.size()));
    FeatherOS::Files::Table table{};
    FeatherOS::Files::OpenConsole(&table, nullptr);
    REQUIRE(FeatherOS::Files::Open(&table, "/BLOCK.TXT", 0, FeatherOS::Testing::Root()) ==
            FeatherOS::User::SyscallErrorInvalidArgument);
    REQUIRE(
        FeatherOS::Files::Open(&table, "/BLOCK.TXT", OpenRead | 512, FeatherOS::Testing::Root()) ==
        FeatherOS::User::SyscallErrorInvalidArgument);
    REQUIRE(FeatherOS::Files::Open(&table, "/NEW.TXT", OpenRead | OpenCreate,
                                   FeatherOS::Testing::Root()) ==
            FeatherOS::User::SyscallErrorInvalidArgument);
    REQUIRE(FeatherOS::Files::Open(&table, "/NEW.TXT", OpenWrite, FeatherOS::Testing::Root()) ==
            FeatherOS::User::SyscallErrorNotFound);
    REQUIRE(FeatherOS::Files::Open(&table, "hello.txt", OpenWrite, FeatherOS::Testing::Root()) ==
            FeatherOS::User::SyscallErrorReadOnly);
    REQUIRE(FeatherOS::Files::Remove("hello.txt", FeatherOS::Testing::Root()) ==
            FeatherOS::User::SyscallErrorReadOnly);

    const uint64_t reader =
        FeatherOS::Files::Open(&table, "hello.txt", OpenRead, FeatherOS::Testing::Root());
    char buffer[16];
    REQUIRE(FeatherOS::Files::Read(&table, reader, buffer, sizeof(buffer)) == 7);
    REQUIRE(FeatherOS::Files::Write(&table, reader, buffer, 1) ==
            FeatherOS::User::SyscallErrorBadDescriptor);
    const uint64_t writer = FeatherOS::Files::Open(&table, "/NEW.TXT", OpenWrite | OpenCreate,
                                                   FeatherOS::Testing::Root());
    REQUIRE(FeatherOS::Files::Read(&table, writer, buffer, 1) ==
            FeatherOS::User::SyscallErrorBadDescriptor);
    FeatherOS::Files::CloseAll(&table);
}

TEST_CASE("file descriptors read, write, seek, and truncate disk files")
{
    MakeFat16Disk("contents");
    REQUIRE(FeatherOS::VFS::MountBlockDevice());
    FeatherOS::Files::Table table{};
    FeatherOS::Files::OpenConsole(&table, nullptr);
    const uint64_t writer = FeatherOS::Files::Open(
        &table, "/DATA.TXT", OpenWrite | OpenCreate | OpenTruncate, FeatherOS::Testing::Root());
    REQUIRE_FALSE(FeatherOS::User::IsSyscallError(writer));
    const std::string contents = Pattern(1200);
    REQUIRE(FeatherOS::Files::Write(&table, writer, contents.data(), contents.size()) ==
            contents.size());
    REQUIRE(FeatherOS::Files::Seek(&table, writer, 1201, FeatherOS::User::SeekFromStart) ==
            FeatherOS::User::SyscallErrorInvalidArgument);
    REQUIRE(FeatherOS::Files::Seek(&table, writer, 1200, FeatherOS::User::SeekFromStart) == 1200);
    REQUIRE(FeatherOS::Files::Write(&table, writer, "END", 3) == 3);
    REQUIRE(FeatherOS::Files::Close(&table, writer) == 0);

    const uint64_t reader =
        FeatherOS::Files::Open(&table, "/DATA.TXT", OpenRead, FeatherOS::Testing::Root());
    REQUIRE(FeatherOS::Files::Seek(&table, reader, 1190, FeatherOS::User::SeekFromStart) == 1190);
    REQUIRE(FeatherOS::Files::Seek(&table, reader, static_cast<uint64_t>(-10),
                                   FeatherOS::User::SeekFromCurrent) == 1180);
    REQUIRE(FeatherOS::Files::Seek(&table, reader, static_cast<uint64_t>(-3),
                                   FeatherOS::User::SeekFromEnd) == 1200);
    REQUIRE(FeatherOS::Files::Seek(&table, reader, static_cast<uint64_t>(-1204),
                                   FeatherOS::User::SeekFromEnd) ==
            FeatherOS::User::SyscallErrorInvalidArgument);
    REQUIRE(FeatherOS::Files::Seek(&table, reader, 0, 3) ==
            FeatherOS::User::SyscallErrorInvalidArgument);
    REQUIRE(FeatherOS::Files::Seek(&table, reader, 1190, FeatherOS::User::SeekFromStart) == 1190);
    char tail[32];
    REQUIRE(FeatherOS::Files::Read(&table, reader, tail, sizeof(tail)) == 13);
    REQUIRE(std::string(tail, 13) == contents.substr(1190) + "END");
    REQUIRE(FeatherOS::Files::Read(&table, reader, tail, sizeof(tail)) == 0);
    REQUIRE(FeatherOS::Files::Close(&table, reader) == 0);

    const uint64_t truncating = FeatherOS::Files::Open(
        &table, "/DATA.TXT", OpenWrite | OpenTruncate, FeatherOS::Testing::Root());
    REQUIRE(FeatherOS::Files::Close(&table, truncating) == 0);
    REQUIRE(ReadWhole("/DATA.TXT").empty());
}

TEST_CASE("disk files allow one writer or many readers, and open files cannot be removed")
{
    MakeFat16Disk("contents");
    REQUIRE(FeatherOS::VFS::MountBlockDevice());
    FeatherOS::Files::Table first{};
    FeatherOS::Files::OpenConsole(&first, nullptr);
    FeatherOS::Files::Table second{};
    FeatherOS::Files::OpenConsole(&second, nullptr);
    const uint64_t reader =
        FeatherOS::Files::Open(&first, "/BLOCK.TXT", OpenRead, FeatherOS::Testing::Root());
    REQUIRE_FALSE(FeatherOS::User::IsSyscallError(
        FeatherOS::Files::Open(&second, "/BLOCK.TXT", OpenRead, FeatherOS::Testing::Root())));
    REQUIRE(FeatherOS::Files::Open(&second, "/BLOCK.TXT", OpenWrite, FeatherOS::Testing::Root()) ==
            FeatherOS::User::SyscallErrorBusy);
    REQUIRE(FeatherOS::Files::Remove("/BLOCK.TXT", FeatherOS::Testing::Root()) ==
            FeatherOS::User::SyscallErrorBusy);
    FeatherOS::Files::CloseAll(&second);
    REQUIRE(FeatherOS::Files::Close(&first, reader) == 0);

    const uint64_t writer =
        FeatherOS::Files::Open(&first, "/BLOCK.TXT", OpenWrite, FeatherOS::Testing::Root());
    REQUIRE_FALSE(FeatherOS::User::IsSyscallError(writer));
    REQUIRE(FeatherOS::Files::Open(&second, "/BLOCK.TXT", OpenRead, FeatherOS::Testing::Root()) ==
            FeatherOS::User::SyscallErrorBusy);
    // Exiting processes close everything, which makes the file removable again.
    FeatherOS::Files::CloseAll(&first);
    REQUIRE(FeatherOS::Files::Remove("/BLOCK.TXT", FeatherOS::Testing::Root()) == 0);
    REQUIRE(FeatherOS::Files::Remove("/BLOCK.TXT", FeatherOS::Testing::Root()) ==
            FeatherOS::User::SyscallErrorNotFound);
}

TEST_CASE("pin T15: a disk file in flight stays in use, and its last unpin closes it")
{
    namespace Files = FeatherOS::Files;
    namespace User = FeatherOS::User;
    MakeFat16Disk("contents");
    REQUIRE(FeatherOS::VFS::MountBlockDevice());
    Files::Table sender{};
    Files::OpenConsole(&sender, nullptr);
    Files::Table receiver{};
    Files::OpenConsole(&receiver, nullptr);
    const uint32_t pins = Files::PinnedCount();
    const uint64_t reader =
        Files::Open(&sender, "/BLOCK.TXT", OpenRead, FeatherOS::Testing::Root());
    REQUIRE_FALSE(User::IsSyscallError(reader));
    Files::OpenFile* file = nullptr;
    REQUIRE(Files::Pin(&sender, reader, &file) == 0);
    REQUIRE(Files::Close(&sender, reader) == 0);
    // The sender no longer has it, and nothing may write to or remove it while it travels.
    REQUIRE(Files::Open(&receiver, "/BLOCK.TXT", OpenWrite, FeatherOS::Testing::Root()) ==
            User::SyscallErrorBusy);
    REQUIRE(Files::Remove("/BLOCK.TXT", FeatherOS::Testing::Root()) == User::SyscallErrorBusy);
    const uint64_t installed = Files::Install(&receiver, file, 0);
    REQUIRE_FALSE(User::IsSyscallError(installed));
    char buffer[16] = {};
    REQUIRE(Files::Read(&receiver, installed, buffer, sizeof(buffer)) == 8);
    REQUIRE(std::string(buffer, 8) == "contents");
    // Sent again, and dropped unreceived: the last reference closes the file, and the disk's
    // volume lock and the use of the file are given up.
    REQUIRE(Files::Pin(&receiver, installed, &file) == 0);
    REQUIRE(Files::Close(&receiver, installed) == 0);
    REQUIRE(Files::Remove("/BLOCK.TXT", FeatherOS::Testing::Root()) == User::SyscallErrorBusy);
    Files::Unpin(file);
    REQUIRE(Files::PinnedCount() == pins);
    REQUIRE(Files::Remove("/BLOCK.TXT", FeatherOS::Testing::Root()) == 0);
    Files::CloseAll(&sender);
    Files::CloseAll(&receiver);
}

TEST_CASE("a full system-wide disk table gives ENFILE, and only for a file not open yet")
{
    using namespace FeatherOS;
    MakeManyFilesDisk();
    REQUIRE(VFS::MountBlockDevice());
    Files::Table first{};
    Files::Table second{};
    REQUIRE(Files::OpenConsole(&first, nullptr));
    REQUIRE(Files::OpenConsole(&second, nullptr));
    const User::ResourceLimits limits = {1024, 1024};
    REQUIRE(Files::DescriptorLimits(&first, &limits, nullptr) == 0);
    REQUIRE(Files::DescriptorLimits(&second, &limits, nullptr) == 0);

    std::vector<uint64_t> first_files;
    for (uint32_t number = 0; number < 600; ++number)
    {
        first_files.push_back(Files::Open(&first, ManyFileName(number).c_str(), OpenRead,
                                          FeatherOS::Testing::Root()));
        REQUIRE_FALSE(User::IsSyscallError(first_files.back()));
    }
    for (uint32_t number = 600; number < 1024; ++number)
    {
        REQUIRE_FALSE(User::IsSyscallError(Files::Open(&second, ManyFileName(number).c_str(),
                                                       OpenRead, FeatherOS::Testing::Root())));
    }
    const std::string last = ManyFileName(1024);
    REQUIRE(Files::Open(&second, last.c_str(), OpenRead, FeatherOS::Testing::Root()) ==
            User::SyscallErrorTooManyFilesInSystem);
    const uint64_t writes_before = write_sector_count;
    REQUIRE(Files::Open(&second, last.c_str(), OpenWrite, FeatherOS::Testing::Root()) ==
            User::SyscallErrorTooManyFilesInSystem);
    REQUIRE(write_sector_count == writes_before);

    REQUIRE_FALSE(User::IsSyscallError(
        Files::Open(&second, ManyFileName(0).c_str(), OpenRead, FeatherOS::Testing::Root())));

    User::FileStatus status;
    REQUIRE(Files::Open(&second, "/NEWFILE.TXT", OpenWrite | OpenCreate,
                        FeatherOS::Testing::Root()) == User::SyscallErrorTooManyFilesInSystem);
    REQUIRE(Files::Stat("/NEWFILE.TXT", &status, FeatherOS::Testing::Root()) ==
            User::SyscallErrorNotFound);

    REQUIRE(Files::Close(&first, first_files[5]) == 0);
    REQUIRE_FALSE(User::IsSyscallError(
        Files::Open(&second, last.c_str(), OpenRead, FeatherOS::Testing::Root())));
    Files::CloseAll(&first);
    Files::CloseAll(&second);
}

TEST_CASE("the disk-file table grows and keeps every entry and every open file's offset")
{
    using namespace FeatherOS;
    REQUIRE(Files::ResetDiskFileTable());
    MakeManyFilesDisk();
    REQUIRE(VFS::MountBlockDevice());
    Files::Table table{};
    REQUIRE(Files::OpenConsole(&table, nullptr));
    const User::ResourceLimits limits = {1024, 1024};
    REQUIRE(Files::DescriptorLimits(&table, &limits, nullptr) == 0);

    std::vector<uint64_t> descriptors;
    const uint64_t writer =
        Files::Open(&table, ManyFileName(0).c_str(), OpenWrite, FeatherOS::Testing::Root());
    REQUIRE_FALSE(User::IsSyscallError(writer));
    descriptors.push_back(writer);
    const auto check_all_busy = [&descriptors]
    {
        for (uint32_t number = 0; number < descriptors.size(); ++number)
        {
            REQUIRE(Files::Remove(ManyFileName(number).c_str(), FeatherOS::Testing::Root()) ==
                    User::SyscallErrorBusy);
        }
        REQUIRE(Files::Remount("/", Filesystem::MountMode::ReadOnly, FeatherOS::Testing::Root()) ==
                User::SyscallErrorBusy);
    };
    const auto open_up_to = [&](uint32_t count)
    {
        while (descriptors.size() < count)
        {
            const auto number = static_cast<uint32_t>(descriptors.size());
            const uint64_t descriptor = Files::Open(&table, ManyFileName(number).c_str(), OpenRead,
                                                    FeatherOS::Testing::Root());
            REQUIRE_FALSE(User::IsSyscallError(descriptor));
            char first[1];
            REQUIRE(Files::Read(&table, descriptor, first, 1) == 1);
            REQUIRE(first[0] == 'A' + static_cast<char>(number % 26));
            descriptors.push_back(descriptor);
        }
    };
    open_up_to(64);
    check_all_busy();
    open_up_to(65);
    check_all_busy();
    open_up_to(129);
    check_all_busy();
    open_up_to(300);
    check_all_busy();
    for (uint32_t number = 1; number < descriptors.size(); ++number)
    {
        char second[1];
        REQUIRE(Files::Read(&table, descriptors[number], second, 1) == 1);
        REQUIRE(second[0] == 'a' + static_cast<char>(number % 26));
    }

    Files::CloseAll(&table);
    REQUIRE(Files::Remount("/", Filesystem::MountMode::ReadOnly, FeatherOS::Testing::Root()) == 0);
}

TEST_CASE("a disk table that cannot grow gives no memory and creates nothing")
{
    using namespace FeatherOS;
    REQUIRE(Files::ResetDiskFileTable());
    MakeManyFilesDisk();
    REQUIRE(VFS::MountBlockDevice());
    Files::Table table{};
    REQUIRE(Files::OpenConsole(&table, nullptr));
    for (uint32_t number = 0; number < 64; ++number)
    {
        REQUIRE_FALSE(User::IsSyscallError(Files::Open(&table, ManyFileName(number).c_str(),
                                                       OpenRead, FeatherOS::Testing::Root())));
    }
    {
        const Memory::Testing::FailZeroedAllocations fail(128, 32);
        User::FileStatus status;
        REQUIRE(Files::Open(&table, ManyFileName(64).c_str(), OpenRead,
                            FeatherOS::Testing::Root()) == User::SyscallErrorNoMemory);
        REQUIRE(Files::Open(&table, "/NEWFILE.TXT", OpenWrite | OpenCreate,
                            FeatherOS::Testing::Root()) == User::SyscallErrorNoMemory);
        REQUIRE(Files::Stat("/NEWFILE.TXT", &status, FeatherOS::Testing::Root()) ==
                User::SyscallErrorNotFound);
        REQUIRE(Files::CountOpen(&table) == 3 + 64);
        REQUIRE_FALSE(User::IsSyscallError(
            Files::Open(&table, ManyFileName(3).c_str(), OpenRead, FeatherOS::Testing::Root())));
    }
    REQUIRE_FALSE(User::IsSyscallError(
        Files::Open(&table, ManyFileName(64).c_str(), OpenRead, FeatherOS::Testing::Root())));
    Files::CloseAll(&table);
}

TEST_CASE("every open disk file counts, however many are open, for a remount's busy check")
{
    using namespace FeatherOS;
    MakeManyFilesDisk();
    REQUIRE(VFS::MountBlockDevice());
    Files::Table table{};
    REQUIRE(Files::OpenConsole(&table, nullptr));
    for (uint32_t number = 0; number < 70; ++number)
    {
        REQUIRE_FALSE(User::IsSyscallError(Files::Open(&table, ManyFileName(number).c_str(),
                                                       OpenRead, FeatherOS::Testing::Root())));
    }
    const uint64_t writer =
        Files::Open(&table, "/tmp/held.txt", OpenWrite | OpenCreate, FeatherOS::Testing::Root());
    REQUIRE_FALSE(User::IsSyscallError(writer));
    REQUIRE(Files::Remount("/tmp", Filesystem::MountMode::ReadOnly, FeatherOS::Testing::Root()) ==
            User::SyscallErrorBusy);
    REQUIRE(Files::Close(&table, writer) == 0);
    REQUIRE(Files::Remount("/tmp", Filesystem::MountMode::ReadOnly, FeatherOS::Testing::Root()) ==
            0);
    REQUIRE(Files::Remount("/tmp", Filesystem::MountMode::ReadWrite, FeatherOS::Testing::Root()) ==
            0);
    REQUIRE(Files::Remove("/tmp/held.txt", FeatherOS::Testing::Root()) == 0);
    Files::CloseAll(&table);
}

TEST_CASE("directory listing skips deleted entries and names files as NAME.EXT")
{
    MakeFat16Disk("contents");
    REQUIRE(FeatherOS::VFS::MountBlockDevice());
    FeatherOS::VFS::FileHandle file{};
    REQUIRE(FeatherOS::VFS::Create("/GONE.TXT", &file));
    REQUIRE(FeatherOS::VFS::Create("/README", &file));
    REQUIRE(FeatherOS::VFS::Remove("/GONE.TXT"));

    FeatherOS::Files::Table table{};
    FeatherOS::Files::OpenConsole(&table, nullptr);
    const uint64_t writer = FeatherOS::Files::Open(&table, "/README", OpenWrite | OpenAppend,
                                                   FeatherOS::Testing::Root());
    REQUIRE(FeatherOS::Files::Write(&table, writer, "abc", 3) == 3);
    REQUIRE(FeatherOS::Files::Close(&table, writer) == 0);

    FeatherOS::User::DirectoryEntry entry{};
    // Indices 0-4 of the root are the mount points.
    REQUIRE(FeatherOS::Files::ReadDirectory("/", 0, &entry, FeatherOS::Testing::Root()) == 0);
    REQUIRE(std::string(entry.name) == "system");
    REQUIRE(entry.type == FeatherOS::User::ModeDirectory >> FeatherOS::User::EntryTypeShift);
    REQUIRE(FeatherOS::Files::ReadDirectory("/", 5, &entry, FeatherOS::Testing::Root()) == 0);
    REQUIRE(std::string(entry.name) == "BLOCK.TXT");
    REQUIRE(entry.size == 8);
    REQUIRE(FeatherOS::Files::ReadDirectory("/", 6, &entry, FeatherOS::Testing::Root()) == 0);
    REQUIRE(std::string(entry.name) == "README");
    REQUIRE(entry.size == 3);
    REQUIRE(FeatherOS::Files::ReadDirectory("/", 7, &entry, FeatherOS::Testing::Root()) ==
            FeatherOS::User::SyscallErrorNotFound);
    REQUIRE(FeatherOS::Files::ReadDirectory("/missing", 0, &entry, FeatherOS::Testing::Root()) ==
            FeatherOS::User::SyscallErrorNotFound);
    REQUIRE(FeatherOS::Files::ReadDirectory("/README", 0, &entry, FeatherOS::Testing::Root()) ==
            FeatherOS::User::SyscallErrorNotDirectory);
}

TEST_CASE("appending opens at the end of the file")
{
    MakeFat16Disk("contents");
    REQUIRE(FeatherOS::VFS::MountBlockDevice());
    FeatherOS::Files::Table table{};
    FeatherOS::Files::OpenConsole(&table, nullptr);
    REQUIRE(FeatherOS::Files::Open(&table, "/BLOCK.TXT", OpenRead | OpenAppend,
                                   FeatherOS::Testing::Root()) ==
            FeatherOS::User::SyscallErrorInvalidArgument);
    const uint64_t appender = FeatherOS::Files::Open(&table, "/BLOCK.TXT", OpenWrite | OpenAppend,
                                                     FeatherOS::Testing::Root());
    REQUIRE(FeatherOS::Files::Write(&table, appender, "+more", 5) == 5);
    REQUIRE(FeatherOS::Files::Close(&table, appender) == 0);
    REQUIRE(ReadWhole("/BLOCK.TXT") == "contents+more");
}

namespace
{

constexpr uint32_t GptPartitionStart = 64;
constexpr uint32_t GptEntryCount = 128;
constexpr uint32_t GptEntrySize = 128;

uint32_t Crc32(const uint8_t* bytes, size_t length)
{
    uint32_t crc = 0xFFFFFFFFU;
    for (size_t index = 0; index < length; ++index)
    {
        crc ^= bytes[index];
        for (int bit = 0; bit < 8; ++bit)
        {
            crc = (crc >> 1) ^ ((crc & 1U) != 0 ? 0xEDB88320U : 0U);
        }
    }
    return ~crc;
}

void WriteLittleEndian64(uint8_t* destination, uint64_t value)
{
    WriteLittleEndian32(destination, static_cast<uint32_t>(value));
    WriteLittleEndian32(destination + 4, static_cast<uint32_t>(value >> 32));
}

// Moves the fixture's FAT16 partition, repeated copies times, behind a protective MBR and a GUID
// partition table.
void ConvertToGpt(size_t copies = 1)
{
    const std::vector<std::array<uint8_t, FeatherOS::BlockDevice::SectorSize>> partition(
        disk.begin() + PartitionStart, disk.end());
    disk.assign(GptPartitionStart + partition.size() * copies + 33, {});
    for (size_t copy = 0; copy < copies; ++copy)
    {
        std::copy(partition.begin(), partition.end(),
                  disk.begin() + GptPartitionStart + copy * partition.size());
    }

    uint8_t* mbr = disk[0].data();
    mbr[446 + 4] = 0xEE;
    WriteLittleEndian32(mbr + 446 + 8, 1);
    WriteLittleEndian32(mbr + 446 + 12, 0xFFFFFFFFU);
    mbr[510] = 0x55;
    mbr[511] = 0xAA;

    std::vector<uint8_t> entries(GptEntryCount * GptEntrySize, 0);
    for (size_t copy = 0; copy < copies; ++copy)
    {
        uint8_t* entry = entries.data() + copy * GptEntrySize;
        const uint64_t first = GptPartitionStart + copy * partition.size();
        entry[0] = 0xA2; // Any non-zero type GUID marks the entry as used.
        WriteLittleEndian64(entry + 32, first);
        WriteLittleEndian64(entry + 40, first + partition.size() - 1);
    }
    for (size_t sector = 0; sector < entries.size() / FeatherOS::BlockDevice::SectorSize; ++sector)
    {
        std::memcpy(disk[2 + sector].data(),
                    entries.data() + sector * FeatherOS::BlockDevice::SectorSize,
                    FeatherOS::BlockDevice::SectorSize);
    }

    uint8_t* header = disk[1].data();
    std::memcpy(header, "EFI PART", 8);
    WriteLittleEndian32(header + 8, 0x00010000);
    WriteLittleEndian32(header + 12, 92);
    WriteLittleEndian64(header + 24, 1);
    WriteLittleEndian64(header + 32, disk.size() - 1);
    WriteLittleEndian64(header + 40, 34);
    WriteLittleEndian64(header + 48, disk.size() - 34);
    WriteLittleEndian64(header + 72, 2);
    WriteLittleEndian32(header + 80, GptEntryCount);
    WriteLittleEndian32(header + 84, GptEntrySize);
    WriteLittleEndian32(header + 88, Crc32(entries.data(), entries.size()));
    WriteLittleEndian32(header + 16, Crc32(header, 92));
}

// "<source> <type> <ro|rw>" of the mount at point, as /proc/mounts lists it.
std::string MountSource(const std::string& point)
{
    FeatherOS::Procfs::MountStatus status{};
    for (uint32_t index = 0; FeatherOS::VFS::DescribeMount(index, &status); ++index)
    {
        if (point == status.point)
        {
            return std::string(status.source) + " " + status.type +
                   (status.read_only ? " ro" : " rw");
        }
    }
    return "";
}

} // namespace

TEST_CASE("FAT16 mounts a partition from a GUID partition table")
{
    MakeFat16Disk("gpt contents");
    ConvertToGpt();
    REQUIRE(FeatherOS::VFS::MountBlockDevice());
    REQUIRE(ReadWhole("/BLOCK.TXT") == "gpt contents");
    FeatherOS::VFS::FileHandle file{};
    REQUIRE(FeatherOS::VFS::Create("/NEW.TXT", &file));
    uint64_t written = 0;
    REQUIRE(FeatherOS::VFS::Write(&file, "x", 1, &written));
    REQUIRE(ReadWhole("/NEW.TXT") == "x");
}

TEST_CASE("the disk's FAT16 mount skips a Linux partition listed before it")
{
    using FeatherOS::VFS::MountResult;
    MakeFat16Disk("fat contents");
    constexpr uint32_t LinuxStart = PartitionStart + PartitionSectorCount;
    constexpr uint32_t LinuxSectors = 64;
    disk.resize(LinuxStart + LinuxSectors, {});
    // An ext2 magic number where ext2 keeps it, which FAT16's probe must not care about.
    WriteLittleEndian16(disk[LinuxStart + 2].data() + 56, 0xEF53);
    uint8_t* table = disk[0].data() + 446;
    std::memcpy(table + 16, table, 16);
    std::memset(table, 0, 16);
    table[4] = 0x83;
    WriteLittleEndian32(table + 8, LinuxStart);
    WriteLittleEndian32(table + 12, LinuxSectors);
    REQUIRE(FeatherOS::VFS::MountBlockDevice());
    REQUIRE(ReadWhole("/BLOCK.TXT") == "fat contents");
    REQUIRE(RootVolume().PartitionNumber() == 2);
    REQUIRE(MountSource("/") == "vda2 fat16 rw");
    REQUIRE(FeatherOS::VFS::Mount("ext2", "vda1", "/mnt") == MountResult::UnknownType);
}

TEST_CASE("a FAT16 volume in an extended partition is vda5")
{
    MakeFat16Disk("logical contents");
    disk.insert(disk.begin() + 1, 2, {});
    uint8_t* table = disk[0].data() + 446;
    table[4] = 0x05;
    WriteLittleEndian32(table + 8, 1);
    WriteLittleEndian32(table + 12, 5002);
    uint8_t* ebr = disk[1].data();
    ebr[446 + 4] = 0x06;
    WriteLittleEndian32(ebr + 446 + 8, 2);
    WriteLittleEndian32(ebr + 446 + 12, PartitionSectorCount);
    ebr[510] = 0x55;
    ebr[511] = 0xAA;
    REQUIRE(FeatherOS::VFS::MountBlockDevice());
    REQUIRE(ReadWhole("/BLOCK.TXT") == "logical contents");
    REQUIRE(RootVolume().PartitionNumber() == 5);
    REQUIRE(MountSource("/") == "vda5 fat16 rw");
}

TEST_CASE("disk sources are named as Linux names the first virtio disk's partitions")
{
    using FeatherOS::Filesystem::Drivers::PartitionSource;
    REQUIRE(std::string(PartitionSource(0)) == "vda");
    REQUIRE(std::string(PartitionSource(1)) == "vda1");
    REQUIRE(std::string(PartitionSource(2)) == "vda2");
    REQUIRE(std::string(PartitionSource(10)) == "vda10");
    REQUIRE(std::string(PartitionSource(16)) == "vda16");
    REQUIRE(PartitionSource(17) == nullptr);

    MakeFat16Disk("contents");
    REQUIRE(FeatherOS::VFS::MountBlockDevice());
    REQUIRE(RootVolume().PartitionNumber() == 1);
    REQUIRE(MountSource("/") == "vda1 fat16 rw");
}

namespace
{

std::vector<std::string> ListDirectory(const char* path)
{
    std::vector<std::string> names;
    FeatherOS::Filesystem::DirectoryEntry entry{};
    for (uint32_t index = 0; FeatherOS::VFS::ReadDirectory(path, index, &entry); ++index)
    {
        names.push_back(std::string(entry.name) +
                        (entry.type == FeatherOS::User::ModeDirectory ? "/" : ""));
    }
    return names;
}

// The disk's root entries, without the mount points listed first.
std::vector<std::string> ListDiskRoot()
{
    std::vector<std::string> names = ListDirectory("/");
    const std::vector<std::string> mounts = {"system/", "etc/", "dev/", "proc/", "tmp/"};
    REQUIRE(names.size() >= mounts.size());
    REQUIRE(std::vector<std::string>(names.begin(), names.begin() + mounts.size()) == mounts);
    names.erase(names.begin(), names.begin() + mounts.size());
    return names;
}

std::vector<std::string> Sorted(std::vector<std::string> names)
{
    std::sort(names.begin(), names.end());
    return names;
}

void WriteWhole(const char* path, const std::string& contents)
{
    FeatherOS::VFS::FileHandle file{};
    REQUIRE(FeatherOS::VFS::Create(path, &file));
    uint64_t written = 0;
    REQUIRE(FeatherOS::VFS::Write(&file, contents.data(), contents.size(), &written));
    REQUIRE(written == contents.size());
}

void WriteAndClose(const char* path, const std::string& contents)
{
    FeatherOS::VFS::FileHandle file{};
    REQUIRE(FeatherOS::VFS::Create(path, &file));
    uint64_t written = 0;
    REQUIRE(FeatherOS::VFS::Write(&file, contents.data(), contents.size(), &written));
    REQUIRE(written == contents.size());
    FeatherOS::VFS::Close(&file);
}

} // namespace

namespace
{

struct WriteFailureGuard
{
    ~WriteFailureGuard()
    {
        writes_fail = false;
        flushes_fail = false;
        on_write = nullptr;
        write_fails_at = nullptr;
    }
};

// What rename onto an existing name does under base, on a filesystem that is mounted and writable.
void CheckReplacementRules(const std::string& base, bool links, bool hard_links)
{
    namespace Files = FeatherOS::Files;
    namespace User = FeatherOS::User;
    const auto path = [&](const char* name) { return base + "/" + name; };
    const auto rename = [&](const char* from, const char* to)
    { return Files::Rename(path(from).c_str(), path(to).c_str(), FeatherOS::Testing::Root()); };
    const auto put = [&](const char* name, const std::string& bytes)
    { WriteAndClose(path(name).c_str(), bytes); };
    const auto kind = [&](const char* name)
    {
        User::FileStatus status{};
        REQUIRE(Files::LinkStat(path(name).c_str(), &status, FeatherOS::Testing::Root()) == 0);
        return status.mode & User::ModeTypeMask;
    };
    const auto missing = [&](const char* name)
    {
        User::FileStatus status{};
        return Files::LinkStat(path(name).c_str(), &status, FeatherOS::Testing::Root()) ==
               User::SyscallErrorNotFound;
    };
    const auto make_directory = [&](const char* name)
    { REQUIRE(Files::MakeDirectory(path(name).c_str(), FeatherOS::Testing::Root()) == 0); };
    REQUIRE(Files::MakeDirectory(base.c_str(), FeatherOS::Testing::Root()) == 0);
    make_directory("sub");

    put("a", "A");
    put("b", "B");
    REQUIRE(rename("a", "b") == 0);
    REQUIRE(ReadWhole(path("b").c_str()) == "A");
    REQUIRE(missing("a"));
    put("c", "C");
    put("sub/b", "old");
    REQUIRE(rename("c", "sub/b") == 0);
    REQUIRE(ReadWhole(path("sub/b").c_str()) == "C");
    REQUIRE(missing("c"));
    REQUIRE(rename("b", "b") == 0);

    if (links)
    {
        REQUIRE(Files::SymbolicLink("b", path("ln").c_str(), FeatherOS::Testing::Root()) == 0);
        put("f", "F");
        REQUIRE(rename("f", "ln") == 0);
        REQUIRE(kind("ln") == User::ModeRegular);
        REQUIRE(ReadWhole(path("ln").c_str()) == "F");
        REQUIRE(Files::SymbolicLink("nowhere", path("ln2").c_str(), FeatherOS::Testing::Root()) ==
                0);
        put("g", "G");
        REQUIRE(rename("ln2", "g") == 0);
        REQUIRE(kind("g") == User::ModeSymbolicLink);
        REQUIRE(Files::SymbolicLink("nowhere", path("ln3").c_str(), FeatherOS::Testing::Root()) ==
                0);
        REQUIRE(Files::SymbolicLink("somewhere", path("ln4").c_str(), FeatherOS::Testing::Root()) ==
                0);
        REQUIRE(rename("ln3", "ln4") == 0);
        REQUIRE(kind("ln4") == User::ModeSymbolicLink);
        make_directory("by-link");
        REQUIRE(rename("by-link", "ln4") == User::SyscallErrorNotDirectory);
    }

    make_directory("empty");
    make_directory("full");
    make_directory("full/in");
    put("full/child", "child");
    put("x", "X");
    uint64_t writes = 0;
    on_write = [&](uint64_t /*sector*/, const void* /*data*/) { ++writes; };
    const WriteFailureGuard guard;
    REQUIRE(rename("x", "empty") == User::SyscallErrorIsDirectory);
    REQUIRE(rename("empty", "x") == User::SyscallErrorNotDirectory);
    REQUIRE(rename("empty", "full") == User::SyscallErrorNotEmpty);
    REQUIRE(rename("full/in", "full") == User::SyscallErrorNotEmpty);
    REQUIRE(rename("full", "full/in/deeper") == User::SyscallErrorInvalidArgument);
    REQUIRE(rename("x", "nodir/x") == User::SyscallErrorNotFound);
    REQUIRE(rename("missing", "x") == User::SyscallErrorNotFound);
    REQUIRE(writes == 0);
    REQUIRE(ReadWhole(path("x").c_str()) == "X");
    REQUIRE(ReadWhole(path("full/child").c_str()) == "child");

    if (hard_links)
    {
        REQUIRE(Files::Link(path("x").c_str(), path("x2").c_str(), FeatherOS::Testing::Root()) ==
                0);
        writes = 0;
        REQUIRE(rename("x", "x2") == 0);
        REQUIRE(rename("x2", "x") == 0);
        REQUIRE(writes == 0);
        User::FileStatus status{};
        REQUIRE(Files::Stat(path("x").c_str(), &status, FeatherOS::Testing::Root()) == 0);
        REQUIRE(status.link_count == 2);
        REQUIRE(Files::Stat(path("x2").c_str(), &status, FeatherOS::Testing::Root()) == 0);
        REQUIRE(Files::Remove(path("x2").c_str(), FeatherOS::Testing::Root()) == 0);
    }
    on_write = nullptr;

    make_directory("p1");
    make_directory("p1/d");
    make_directory("sub/e");
    User::FileStatus before{};
    User::FileStatus after{};
    REQUIRE(Files::Stat(path("p1").c_str(), &before, FeatherOS::Testing::Root()) == 0);
    REQUIRE(rename("p1/d", "sub/e") == 0);
    REQUIRE(Files::Stat(path("p1").c_str(), &after, FeatherOS::Testing::Root()) == 0);
    if (hard_links)
    {
        REQUIRE(after.link_count + 1 == before.link_count);
    }
    REQUIRE(kind("sub/e") == User::ModeDirectory);
    REQUIRE(missing("p1/d"));
    make_directory("r1");
    make_directory("r2");
    REQUIRE(rename("r1", "r2") == 0);
    REQUIRE(missing("r1"));
    REQUIRE(kind("r2") == User::ModeDirectory);

    put("s2", "S");
    put("t2", "T");
    FeatherOS::Files::Table table{};
    const uint64_t target =
        Files::Open(&table, path("t2").c_str(), OpenRead, FeatherOS::Testing::Root());
    REQUIRE_FALSE(User::IsSyscallError(target));
    REQUIRE(rename("s2", "t2") == User::SyscallErrorBusy);
    REQUIRE(Files::Close(&table, target) == 0);
    REQUIRE(ReadWhole(path("t2").c_str()) == "T");
    REQUIRE(ReadWhole(path("s2").c_str()) == "S");
    const uint64_t source =
        Files::Open(&table, path("s2").c_str(), OpenRead, FeatherOS::Testing::Root());
    REQUIRE_FALSE(User::IsSyscallError(source));
    REQUIRE(rename("s2", "t2") == User::SyscallErrorBusy);
    REQUIRE(Files::Close(&table, source) == 0);
    REQUIRE(rename("s2", "t2") == 0);
    REQUIRE(ReadWhole(path("t2").c_str()) == "S");
}

// What rename with RenameNoReplace does under base; elsewhere is a folder on another volume.
void CheckNoReplaceRules(const std::string& base, const std::string& elsewhere, bool links,
                         bool hard_links, bool case_blind)
{
    namespace Files = FeatherOS::Files;
    namespace User = FeatherOS::User;
    const auto path = [&](const char* name) { return base + "/" + name; };
    const auto rename = [&](const char* from, const char* to, uint64_t flags = User::RenameNoReplace)
    { return Files::Rename(path(from).c_str(), path(to).c_str(), FeatherOS::Testing::Root(), flags); };
    const auto put = [&](const char* name, const std::string& bytes)
    { WriteAndClose(path(name).c_str(), bytes); };
    const auto kind = [&](const char* name)
    {
        User::FileStatus status{};
        REQUIRE(Files::LinkStat(path(name).c_str(), &status, FeatherOS::Testing::Root()) == 0);
        return status.mode & User::ModeTypeMask;
    };
    const auto missing = [&](const char* name)
    {
        User::FileStatus status{};
        return Files::LinkStat(path(name).c_str(), &status, FeatherOS::Testing::Root()) ==
               User::SyscallErrorNotFound;
    };
    const auto make_directory = [&](const char* name)
    { REQUIRE(Files::MakeDirectory(path(name).c_str(), FeatherOS::Testing::Root()) == 0); };
    REQUIRE(Files::MakeDirectory(base.c_str(), FeatherOS::Testing::Root()) == 0);

    put("a", "A");
    REQUIRE(rename("a", "free") == 0);
    REQUIRE(ReadWhole(path("free").c_str()) == "A");
    REQUIRE(missing("a"));
    make_directory("d");
    put("d/inner", "I");
    REQUIRE(rename("d", "d-moved") == 0);
    REQUIRE(missing("d"));
    REQUIRE(ReadWhole(path("d-moved/inner").c_str()) == "I");
    if (links)
    {
        REQUIRE(Files::SymbolicLink("free", path("ln").c_str(), FeatherOS::Testing::Root()) == 0);
        REQUIRE(rename("ln", "ln-moved") == 0);
        REQUIRE(missing("ln"));
        REQUIRE(kind("ln-moved") == User::ModeSymbolicLink);
    }

    put("src", "S");
    put("file", "F");
    REQUIRE(rename("src", "file") == User::SyscallErrorExists);
    REQUIRE(ReadWhole(path("src").c_str()) == "S");
    REQUIRE(ReadWhole(path("file").c_str()) == "F");
    make_directory("empty");
    REQUIRE(rename("src", "empty") == User::SyscallErrorExists);
    REQUIRE(kind("empty") == User::ModeDirectory);
    make_directory("folder");
    REQUIRE(rename("folder", "empty") == User::SyscallErrorExists);
    REQUIRE(kind("folder") == User::ModeDirectory);
    REQUIRE(kind("empty") == User::ModeDirectory);
    REQUIRE(rename("src", "src") == User::SyscallErrorExists);
    REQUIRE(ReadWhole(path("src").c_str()) == "S");
    if (links)
    {
        REQUIRE(Files::SymbolicLink("nowhere", path("dangling").c_str(),
                                    FeatherOS::Testing::Root()) == 0);
        REQUIRE(rename("src", "dangling") == User::SyscallErrorExists);
        REQUIRE(kind("dangling") == User::ModeSymbolicLink);
        REQUIRE(ReadWhole(path("src").c_str()) == "S");
    }
    if (hard_links)
    {
        REQUIRE(Files::Link(path("src").c_str(), path("src2").c_str(),
                            FeatherOS::Testing::Root()) == 0);
        REQUIRE(rename("src", "src2") == User::SyscallErrorExists);
        REQUIRE(rename("src2", "src") == User::SyscallErrorExists);
        REQUIRE(ReadWhole(path("src").c_str()) == "S");
        REQUIRE(ReadWhole(path("src2").c_str()) == "S");
        REQUIRE(Files::Remove(path("src2").c_str(), FeatherOS::Testing::Root()) == 0);
    }
    if (case_blind)
    {
        put("Keep.TXT", "K");
        REQUIRE(rename("src", "keep.txt") == User::SyscallErrorExists);
        REQUIRE(ReadWhole(path("Keep.TXT").c_str()) == "K");
        REQUIRE(ReadWhole(path("src").c_str()) == "S");
    }

    FeatherOS::Files::Table table{};
    const uint64_t target =
        Files::Open(&table, path("file").c_str(), OpenRead, FeatherOS::Testing::Root());
    REQUIRE_FALSE(User::IsSyscallError(target));
    REQUIRE(rename("src", "file") == User::SyscallErrorExists);
    REQUIRE(Files::Close(&table, target) == 0);
    REQUIRE(ReadWhole(path("file").c_str()) == "F");

    REQUIRE(rename("src", "x1", 2) == User::SyscallErrorInvalidArgument);
    REQUIRE(rename("src", "x1", User::RenameNoReplace | 4) == User::SyscallErrorInvalidArgument);
    REQUIRE(rename("src", "file", 2) == User::SyscallErrorInvalidArgument);
    REQUIRE(ReadWhole(path("src").c_str()) == "S");
    REQUIRE(ReadWhole(path("file").c_str()) == "F");
    REQUIRE(missing("x1"));

    make_directory("outer");
    make_directory("outer/in");
    REQUIRE(rename("outer", "outer/in/deeper") == User::SyscallErrorInvalidArgument);
    REQUIRE(kind("outer/in") == User::ModeDirectory);

    REQUIRE(Files::Rename(path("src").c_str(), (elsewhere + "/x").c_str(),
                          FeatherOS::Testing::Root(),
                          User::RenameNoReplace) == User::SyscallErrorCrossDevice);
    REQUIRE(ReadWhole(path("src").c_str()) == "S");
}

} // namespace

TEST_CASE("DescribeVolume reports a FAT16 volume's cluster counts and nothing for /proc (T10)")
{
    MakeFat16Disk("counts");
    REQUIRE(FeatherOS::VFS::MountBlockDevice());
    FeatherDisk::VolumeStatistics statistics{};
    REQUIRE(RootVolume().Statistics(&statistics));

    FeatherOS::Procfs::VolumeStatus status{};
    bool found = false;
    for (uint32_t index = 0; FeatherOS::VFS::DescribeVolume(index, &status); ++index)
    {
        if (std::string(status.point) == "/")
        {
            found = true;
            REQUIRE(status.block_bytes == statistics.block_size);
            REQUIRE(status.total_blocks == statistics.total_blocks);
            REQUIRE(status.free_blocks == statistics.free_blocks);
            REQUIRE(status.total_nodes == 0);
            REQUIRE_FALSE(status.read_only);
        }
        else if (std::string(status.point) == "/proc")
        {
            REQUIRE(status.total_blocks == 0);
            REQUIRE(status.free_blocks == 0);
            REQUIRE(status.read_only);
        }
    }
    REQUIRE(found);
    REQUIRE(statistics.total_blocks > statistics.free_blocks);
}

#if defined(FEATHEROS_EXT2_TEST_IMAGE)
namespace
{

constexpr FeatherOS::Filesystem::MountMode ReadOnly = FeatherOS::Filesystem::MountMode::ReadOnly;

// One of the core's images at the end of the disk, as the MBR's entry; false without the image.
bool AppendExtImage(const char* path, uint32_t entry)
{
    std::FILE* image = std::fopen(path, "rb");
    if (image == nullptr)
    {
        return false;
    }
    const uint32_t start = static_cast<uint32_t>(disk.size());
    std::array<uint8_t, FeatherOS::BlockDevice::SectorSize> sector{};
    while (std::fread(sector.data(), 1, sector.size(), image) == sector.size())
    {
        disk.push_back(sector);
    }
    std::fclose(image);
    uint8_t* table = disk[0].data() + 446 + 16 * entry;
    table[4] = 0x83;
    WriteLittleEndian32(table + 8, start);
    WriteLittleEndian32(table + 12, static_cast<uint32_t>(disk.size()) - start);
    return true;
}

// The core's 1 KiB ext2 image as the disk's second partition, after a FAT16 one; false without
// the image.
bool AttachExt2Image()
{
    MakeFat16Disk("fat contents");
    return AppendExtImage(FEATHEROS_EXT2_TEST_IMAGE, 1);
}

// As make_ext2_image.sh names it.
std::string LongName()
{
    std::string name;
    while (name.size() < 200)
    {
        name += "a-long-name-";
    }
    name.resize(200);
    return name;
}

} // namespace

TEST_CASE("an ext2 partition after the FAT16 one mounts read-only by its partition name")
{
    using FeatherOS::VFS::MountResult;
    if (!AttachExt2Image())
    {
        SKIP("no ext2 image from mke2fs");
    }

    REQUIRE(FeatherOS::VFS::MountBlockDevice());
    REQUIRE(MountSource("/") == "vda1 fat16 rw");
    REQUIRE(FeatherOS::VFS::Mount("ext2", "vda1", "/mnt", ReadOnly) == MountResult::NotFound);
    REQUIRE(FeatherOS::VFS::Mount("ext2", "vda2", "/mnt", ReadOnly) == MountResult::Done);
    REQUIRE(MountSource("/mnt") == "vda2 ext2 ro");
    REQUIRE(ReadWhole("/mnt/hello.txt") == "Hello from ext2.\n");
    REQUIRE(ReadWhole("/mnt/a/b/c/deep.txt") == "deep\n");
    REQUIRE(FeatherOS::VFS::IsDirectory("/mnt/a/b"));
    FeatherOS::VFS::FileInfo info{};
    REQUIRE(FeatherOS::VFS::Stat("/mnt/big.txt", &info));
    REQUIRE(info.size == 448000);

    FeatherOS::VFS::FileHandle file{};
    REQUIRE(FeatherOS::VFS::IsReadOnly("/mnt/hello.txt"));
    REQUIRE(FeatherOS::VFS::IsReadOnly("/mnt/new.txt"));
    REQUIRE_FALSE(FeatherOS::VFS::Create("/mnt/new.txt", &file));
    REQUIRE(FeatherOS::VFS::LastError() == FeatherOS::User::SyscallErrorReadOnly);
    REQUIRE_FALSE(FeatherOS::VFS::MakeDirectory("/mnt/new"));
    REQUIRE_FALSE(FeatherOS::VFS::Remove("/mnt/hello.txt"));
    REQUIRE(FeatherOS::VFS::LastError() == FeatherOS::User::SyscallErrorReadOnly);
    REQUIRE_FALSE(FeatherOS::VFS::Open("/mnt/fast-link", &file));
    REQUIRE(FeatherOS::VFS::Open("/mnt/hello.txt", &file));
    REQUIRE_FALSE(FeatherOS::VFS::IsWritable(file));
    REQUIRE(FeatherOS::VFS::Unmount("/mnt") == MountResult::Busy);
    FeatherOS::VFS::Close(&file);
    REQUIRE(FeatherOS::VFS::Unmount("/mnt") == MountResult::Done);
    REQUIRE_FALSE(FeatherOS::VFS::Stat("/mnt/hello.txt", &info));

    // A disk without the ext2 partition forgets it.
    MakeFat16Disk("contents");
    REQUIRE(FeatherOS::VFS::MountBlockDevice());
    REQUIRE(FeatherOS::VFS::Mount("ext2", "vda2", "/mnt") == MountResult::UnknownType);
}

namespace
{

struct ChainRecorder final : FeatherOS::Filesystem::ChainCheck
{
    std::vector<FeatherOS::Security::ChainNode> nodes;
    std::vector<bool> lasts;
    size_t refuse_after = SIZE_MAX;

    bool Node(const FeatherOS::Security::ChainNode& node, bool last) override
    {
        nodes.push_back(node);
        lasts.push_back(last);
        return nodes.size() != refuse_after;
    }
};

} // namespace

TEST_CASE("StatChain T2: the core's walk equals the default's Stat per prefix",
          "[security][statchain]")
{
    using FeatherOS::Filesystem::ChainEnd;
    using FeatherOS::Filesystem::Driver;
    using FeatherOS::VFS::MountResult;
    if (!AttachExt2Image())
    {
        SKIP("no ext2 image from mke2fs");
    }
    REQUIRE(FeatherOS::VFS::MountBlockDevice());
    REQUIRE(FeatherOS::VFS::Mount("ext2", "vda2", "/mnt", ReadOnly) == MountResult::Done);
    FeatherOS::Filesystem::CoreDriver* const core =
        FeatherOS::Filesystem::Drivers::VolumeOf(FeatherOS::VFS::MountedAt("/mnt"));
    REQUIRE(core != nullptr);

    struct Case
    {
        const char* path;
        ChainEnd end;
        size_t nodes;
    };
    const Case cases[] = {
        {"", ChainEnd::Whole, 1},
        {"/", ChainEnd::Whole, 1},
        {"hello.txt", ChainEnd::Whole, 2},
        {"a/b/c/deep.txt", ChainEnd::Whole, 5},
        {"/a//b/c/", ChainEnd::Whole, 4},
        {"fast-link", ChainEnd::Whole, 2},
        {"nope", ChainEnd::Missing, 1},
        {"a/b/nope", ChainEnd::Missing, 3},
        {"nope/deeper", ChainEnd::NotDirectory, 1},
        {"a/nope/deeper", ChainEnd::NotDirectory, 2},
        {"hello.txt/deeper", ChainEnd::NotDirectory, 2},
        {"a/b/c/deep.txt/x/y", ChainEnd::NotDirectory, 5},
    };
    for (const Case& test : cases)
    {
        INFO(test.path);
        ChainRecorder fast;
        ChainRecorder plain;
        const ChainEnd core_end = core->StatChain(test.path, fast);
        const ChainEnd default_end = core->Driver::StatChain(test.path, plain);
        CHECK(core_end == test.end);
        CHECK(default_end == test.end);
        CHECK(fast.nodes.size() == test.nodes);
        REQUIRE(plain.nodes.size() == fast.nodes.size());
        for (size_t index = 0; index < fast.nodes.size(); ++index)
        {
            CHECK(fast.nodes[index].mode == plain.nodes[index].mode);
            CHECK(fast.nodes[index].owner == plain.nodes[index].owner);
            CHECK(fast.nodes[index].group == plain.nodes[index].group);
        }
        CHECK(fast.lasts == plain.lasts);
        for (size_t index = 0; index + 1 < fast.lasts.size(); ++index)
        {
            CHECK_FALSE(fast.lasts[index]);
        }
        // Only a whole chain ends on a final component.
        CHECK((!fast.lasts.empty() && fast.lasts.back()) == (test.end == ChainEnd::Whole));
    }

    // The nodes are the ones Stat reports for each prefix.
    ChainRecorder chain;
    REQUIRE(core->StatChain("a/b/c/deep.txt", chain) == ChainEnd::Whole);
    const char* const prefixes[] = {"", "a", "a/b", "a/b/c", "a/b/c/deep.txt"};
    for (size_t index = 0; index < chain.nodes.size(); ++index)
    {
        FeatherOS::Filesystem::FileInfo info{};
        REQUIRE(core->Stat(prefixes[index], &info));
        CHECK(chain.nodes[index].mode == info.mode);
        CHECK(chain.nodes[index].owner == info.owner);
        CHECK(chain.nodes[index].group == info.group);
    }
    CHECK((chain.nodes[0].mode & FeatherOS::User::ModeTypeMask) == FeatherOS::User::ModeDirectory);
    CHECK((chain.nodes[4].mode & FeatherOS::User::ModeTypeMask) == FeatherOS::User::ModeRegular);

    // A refusal stops the walk at that node, in both.
    for (size_t refuse : {1, 2, 4})
    {
        ChainRecorder fast;
        ChainRecorder plain;
        fast.refuse_after = plain.refuse_after = refuse;
        CHECK(core->StatChain("a/b/c/deep.txt", fast) == ChainEnd::Stopped);
        CHECK(core->Driver::StatChain("a/b/c/deep.txt", plain) == ChainEnd::Stopped);
        CHECK(fast.nodes.size() == refuse);
        CHECK(plain.nodes.size() == refuse);
    }

    // A prefix that does not fit the default's buffer fails there.
    const std::string long_component(FeatherOS::User::MaximumPathLength + 8, 'x');
    ChainRecorder too_long;
    CHECK(core->Driver::StatChain(long_component.c_str(), too_long) == ChainEnd::Failed);
    CHECK(too_long.nodes.size() == 1);

    REQUIRE(FeatherOS::VFS::Unmount("/mnt") == MountResult::Done);
}

namespace
{

using Sector = std::array<uint8_t, FeatherOS::BlockDevice::SectorSize>;

// Superblock fields of the volume starting at sector start, which sit in the superblock's sector.
constexpr size_t SuperblockSector = 2;
constexpr size_t StateOffset = 0x3A;
constexpr size_t IncompatibleOffset = 0x60;
constexpr uint8_t NeedsRecoveryBit = 0x4;
constexpr uint8_t ErrorsBit = 2;

bool NeedsRecovery(uint32_t start)
{
    return (disk[start + SuperblockSector][IncompatibleOffset] & NeedsRecoveryBit) != 0;
}

uint8_t& State(uint32_t start)
{
    return disk[start + SuperblockSector][StateOffset];
}

std::vector<Sector> Copy(uint32_t start)
{
    return {disk.begin() + start, disk.end()};
}

bool AttachJournalledVolumes(uint32_t* ext3_start, uint32_t* ext4_start)
{
    if (!AttachExt2Image())
    {
        return false;
    }
    *ext3_start = static_cast<uint32_t>(disk.size());
    if (!AppendExtImage(FEATHEROS_EXT3_TEST_IMAGE, 2))
    {
        return false;
    }
    *ext4_start = static_cast<uint32_t>(disk.size());
    return AppendExtImage(FEATHEROS_EXT4_TEST_IMAGE, 3);
}

class CopiedPartition final : public FeatherDisk::BlockDevice
{
public:
    explicit CopiedPartition(std::vector<Sector> sectors) : sectors(std::move(sectors)) {}

    uint32_t SectorSize() const override
    {
        return FeatherOS::BlockDevice::SectorSize;
    }

    uint64_t SectorCount() const override
    {
        return sectors.size();
    }

    FeatherDisk::Status Read(uint64_t first_sector, std::span<uint8_t> buffer) override
    {
        for (size_t offset = 0; offset < buffer.size(); offset += SectorSize())
        {
            const uint64_t sector = first_sector + offset / SectorSize();
            if (sector >= sectors.size())
            {
                return std::unexpected(FeatherDisk::Error::Io);
            }
            std::memcpy(buffer.data() + offset, sectors[sector].data(), SectorSize());
        }
        return {};
    }

    FeatherDisk::Status Write(uint64_t first_sector, std::span<const uint8_t> data) override
    {
        for (size_t offset = 0; offset < data.size(); offset += SectorSize())
        {
            const uint64_t sector = first_sector + offset / SectorSize();
            if (sector >= sectors.size())
            {
                return std::unexpected(FeatherDisk::Error::Io);
            }
            std::memcpy(sectors[sector].data(), data.data() + offset, SectorSize());
        }
        return {};
    }

    FeatherDisk::Status Flush() override
    {
        return {};
    }

private:
    std::vector<Sector> sectors;
};

bool NoWorkingDirectory(const char* /*point*/)
{
    return false;
}

// What the core makes of a copy of the volume when it is asked to write: whether it takes writes
// and the contents of name in the root, or "<missing>".
struct CoreView
{
    bool writable;
    std::string contents;
};

CoreView MountCopy(FeatherDisk::FilesystemType& type, std::vector<Sector> sectors, const char* name)
{
    CopiedPartition device(std::move(sectors));
    const FeatherDisk::Result<FeatherDisk::Filesystem*> mounted =
        type.Mount(device, {.read_only = false});
    REQUIRE(mounted);
    FeatherDisk::Filesystem& filesystem = **mounted;
    CoreView view{filesystem.GetCapabilities().writable, "<missing>"};
    if (const auto found = filesystem.Lookup(filesystem.Root(), name))
    {
        const auto attributes = filesystem.GetAttributes(*found);
        REQUIRE(attributes);
        std::string bytes(attributes->size, '\0');
        const auto read =
            filesystem.Read(*found, 0, {reinterpret_cast<uint8_t*>(bytes.data()), bytes.size()});
        REQUIRE(read);
        view.contents = bytes;
    }
    REQUIRE(type.Unmount(filesystem));
    return view;
}

} // namespace

TEST_CASE("ext3 and ext4 partitions register by their variant and mount read-write")
{
    using FeatherOS::VFS::MountResult;
    namespace User = FeatherOS::User;
    uint32_t ext3_start = 0;
    uint32_t ext4_start = 0;
    if (!AttachJournalledVolumes(&ext3_start, &ext4_start))
    {
        SKIP("no ext images from mke2fs");
    }

    REQUIRE(FeatherOS::VFS::MountBlockDevice());
    REQUIRE(MountSource("/") == "vda1 fat16 rw");
    REQUIRE(FeatherOS::VFS::Mount("ext2", "vda3", "/mnt") == MountResult::NotFound);
    REQUIRE(FeatherOS::VFS::Mount("ext4", "vda3", "/mnt") == MountResult::NotFound);
    REQUIRE(FeatherOS::VFS::Mount("ext3", "vda4", "/mnt") == MountResult::NotFound);
    REQUIRE(FeatherOS::VFS::Mount("ext4", "vda2", "/mnt") == MountResult::NotFound);
    for (const auto& [type, source, start] :
         {std::tuple{"ext3", "vda3", ext3_start}, std::tuple{"ext4", "vda4", ext4_start}})
    {
        INFO(type);
        const std::string description = std::string(source) + " " + type;
        REQUIRE_FALSE(NeedsRecovery(start));
        REQUIRE(FeatherOS::VFS::Mount(type, source, "/mnt") == MountResult::Done);
        REQUIRE(MountSource("/mnt") == description + " rw");
        REQUIRE(ReadWhole("/mnt/hello.txt") == "Hello from ext2.\n");
        FeatherOS::Files::Table table{};
        const uint64_t descriptor = FeatherOS::Files::Open(
            &table, "/mnt/new.txt", OpenWrite | OpenCreate, FeatherOS::Testing::Root());
        REQUIRE_FALSE(User::IsSyscallError(descriptor));
        REQUIRE(FeatherOS::Files::Write(&table, descriptor, "written\n", 8) == 8);
        REQUIRE(FeatherOS::Files::Close(&table, descriptor) == 0);
        REQUIRE(FeatherOS::Files::MakeDirectory("/mnt/dir", FeatherOS::Testing::Root()) == 0);
        REQUIRE(FeatherOS::Files::Link("/mnt/new.txt", "/mnt/dir/hard.txt",
                                       FeatherOS::Testing::Root()) == 0);
        REQUIRE(FeatherOS::Files::SymbolicLink("../new.txt", "/mnt/dir/soft",
                                               FeatherOS::Testing::Root()) == 0);
        REQUIRE(NeedsRecovery(start));
        REQUIRE(FeatherOS::VFS::Unmount("/mnt") == MountResult::Done);
        REQUIRE_FALSE(NeedsRecovery(start));

        REQUIRE(FeatherOS::VFS::Mount(type, source, "/mnt") == MountResult::Done);
        REQUIRE(MountSource("/mnt") == description + " rw");
        REQUIRE(ReadWhole("/mnt/dir/hard.txt") == "written\n");
        char link_target[16] = {};
        REQUIRE(FeatherOS::Files::ReadLink("/mnt/dir/soft", link_target, sizeof(link_target),
                                           FeatherOS::Testing::Root()) == 10);
        REQUIRE(FeatherOS::VFS::Unmount("/mnt") == MountResult::Done);

        const std::vector<Sector> before = Copy(start);
        REQUIRE(FeatherOS::VFS::Mount(type, source, "/mnt", ReadOnly) == MountResult::Done);
        REQUIRE(MountSource("/mnt") == description + " ro");
        REQUIRE(ReadWhole("/mnt/dir/hard.txt") == "written\n");
        char target[16] = {};
        REQUIRE(FeatherOS::Files::ReadLink("/mnt/dir/soft", target, sizeof(target),
                                           FeatherOS::Testing::Root()) == 10);
        REQUIRE(FeatherOS::Files::Remove("/mnt/new.txt", FeatherOS::Testing::Root()) ==
                User::SyscallErrorReadOnly);
        REQUIRE(FeatherOS::Files::MakeDirectory("/mnt/more", FeatherOS::Testing::Root()) ==
                User::SyscallErrorReadOnly);
        REQUIRE(FeatherOS::VFS::Unmount("/mnt") == MountResult::Done);
        REQUIRE(Copy(start) == before);
    }
}

TEST_CASE("a journalled volume the core refuses mounts read-only and stays untouched")
{
    using FeatherOS::VFS::MountResult;
    namespace User = FeatherOS::User;
    uint32_t ext3_start = 0;
    uint32_t ext4_start = 0;
    if (!AttachJournalledVolumes(&ext3_start, &ext4_start))
    {
        SKIP("no ext images from mke2fs");
    }
    State(ext3_start) |= ErrorsBit;
    REQUIRE(FeatherOS::VFS::MountBlockDevice());
    const std::vector<Sector> before = Copy(ext3_start);

    REQUIRE(FeatherOS::VFS::Mount("ext3", "vda3", "/mnt") == MountResult::Done);
    REQUIRE(MountSource("/mnt") == "vda3 ext3 ro");
    FeatherOS::Files::Table table{};
    REQUIRE(FeatherOS::Files::Open(&table, "/mnt/new.txt", OpenWrite | OpenCreate,
                                   FeatherOS::Testing::Root()) == User::SyscallErrorReadOnly);
    REQUIRE(ReadWhole("/mnt/hello.txt") == "Hello from ext2.\n");
    REQUIRE(FeatherOS::VFS::Unmount("/mnt") == MountResult::Done);
    REQUIRE(Copy(ext3_start) == before);
}

TEST_CASE("the periodic sync commits a journalled change a stop would otherwise lose")
{
    using FeatherOS::VFS::MountResult;
    uint32_t ext3_start = 0;
    uint32_t ext4_start = 0;
    if (!AttachJournalledVolumes(&ext3_start, &ext4_start))
    {
        SKIP("no ext images from mke2fs");
    }
    REQUIRE(FeatherOS::VFS::MountBlockDevice());
    REQUIRE(FeatherOS::VFS::Mount("ext4", "vda4", "/mnt") == MountResult::Done);
    WriteAndClose("/mnt/p.txt", "periodic\n");
    const std::vector<Sector> before_pass = Copy(ext4_start);
    REQUIRE(FeatherOS::Files::SyncPeriodic() == 0);
    const std::vector<Sector> after_pass = Copy(ext4_start);

    const CoreView lost = MountCopy(FeatherDisk::Ext::Ext4Type(), before_pass, "p.txt");
    REQUIRE(lost.writable);
    REQUIRE(lost.contents == "<missing>");
    const CoreView kept = MountCopy(FeatherDisk::Ext::Ext4Type(), after_pass, "p.txt");
    REQUIRE(kept.writable);
    REQUIRE(kept.contents == "periodic\n");
    REQUIRE(FeatherOS::VFS::Unmount("/mnt") == MountResult::Done);
}

TEST_CASE("DetachAll closes journals and keeps the mounts")
{
    using FeatherOS::VFS::MountResult;
    uint32_t ext3_start = 0;
    uint32_t ext4_start = 0;
    if (!AttachJournalledVolumes(&ext3_start, &ext4_start))
    {
        SKIP("no ext images from mke2fs");
    }
    REQUIRE(FeatherOS::VFS::MountBlockDevice());
    REQUIRE(FeatherOS::VFS::Mount("ext4", "vda4", "/mnt") == MountResult::Done);
    WriteAndClose("/mnt/p.txt", "detached\n");
    REQUIRE(NeedsRecovery(ext4_start));

    REQUIRE(FeatherOS::VFS::DetachAll());
    REQUIRE_FALSE(NeedsRecovery(ext4_start));
    REQUIRE(MountSource("/mnt") == "vda4 ext4 rw");
    REQUIRE(MountSource("/") == "vda1 fat16 rw");
    REQUIRE(ReadWhole("/mnt/p.txt") == "detached\n");
    const std::vector<Sector> closed = Copy(ext4_start);
    REQUIRE(FeatherOS::VFS::DetachAll());
    REQUIRE(Copy(ext4_start) == closed);
    REQUIRE(FeatherOS::VFS::Unmount("/mnt") == MountResult::Done);
    REQUIRE(Copy(ext4_start) == closed);
}

namespace
{

std::string RootDescription();

void SwapPartitionEntries(size_t first, size_t second)
{
    uint8_t* table = disk[0].data() + 446;
    std::array<uint8_t, 16> saved{};
    std::memcpy(saved.data(), table + 16 * first, saved.size());
    std::memcpy(table + 16 * first, table + 16 * second, saved.size());
    std::memcpy(table + 16 * second, saved.data(), saved.size());
}

} // namespace

TEST_CASE("root= puts an ext4 volume at /, written, synced and closed like any mount")
{
    using FeatherOS::VFS::MountResult;
    uint32_t ext3_start = 0;
    uint32_t ext4_start = 0;
    if (!AttachJournalledVolumes(&ext3_start, &ext4_start))
    {
        SKIP("no ext images from mke2fs");
    }

    bool honored = false;
    REQUIRE(FeatherOS::VFS::MountBlockDevice(4, &honored));
    REQUIRE(honored);
    REQUIRE(RootDescription() == "vda4 ext4 rw");
    REQUIRE(MountSource("/") == "vda4 ext4 rw");
    REQUIRE(ReadWhole("/hello.txt") == "Hello from ext2.\n");
    REQUIRE(FeatherOS::VFS::Mount("ext4", "vda4", "/mnt") == MountResult::Busy);
    REQUIRE(FeatherOS::VFS::Mount("fat16", "vda1", "/fat") == MountResult::Done);
    REQUIRE(ReadWhole("/fat/BLOCK.TXT") == "fat contents");
    REQUIRE(FeatherOS::VFS::Unmount("/fat") == MountResult::Done);

    WriteAndClose("/root.txt", "on the root\n");
    REQUIRE(NeedsRecovery(ext4_start));
    const std::vector<Sector> before_pass = Copy(ext4_start);
    REQUIRE(FeatherOS::Files::SyncPeriodic() == 0);
    const CoreView lost = MountCopy(FeatherDisk::Ext::Ext4Type(), before_pass, "root.txt");
    REQUIRE(lost.contents == "<missing>");
    const CoreView kept = MountCopy(FeatherDisk::Ext::Ext4Type(), Copy(ext4_start), "root.txt");
    REQUIRE(kept.contents == "on the root\n");

    REQUIRE(FeatherOS::VFS::DetachAll());
    REQUIRE_FALSE(NeedsRecovery(ext4_start));
    REQUIRE(MountSource("/") == "vda4 ext4 rw");
    REQUIRE(ReadWhole("/root.txt") == "on the root\n");
}

TEST_CASE("root= replays the journal of an ext3 root that needs recovery")
{
    uint32_t ext3_start = 0;
    uint32_t ext4_start = 0;
    if (!AttachJournalledVolumes(&ext3_start, &ext4_start))
    {
        SKIP("no ext images from mke2fs");
    }
    REQUIRE(FeatherOS::VFS::MountBlockDevice(3));
    REQUIRE(RootDescription() == "vda3 ext3 rw");
    WriteAndClose("/lost.txt", "kept by the journal\n");
    REQUIRE(FeatherOS::Files::SyncPeriodic() == 0);
    const std::vector<Sector> crashed = Copy(ext3_start);
    REQUIRE(FeatherOS::VFS::DetachAll());
    REQUIRE_FALSE(NeedsRecovery(ext3_start));

    std::copy(crashed.begin(), crashed.end(), disk.begin() + ext3_start);
    REQUIRE(NeedsRecovery(ext3_start));
    REQUIRE(FeatherOS::VFS::MountBlockDevice(3));
    REQUIRE(RootDescription() == "vda3 ext3 rw");
    REQUIRE(ReadWhole("/lost.txt") == "kept by the journal\n");
}

TEST_CASE("without root= the lowest-numbered of the four types is the root")
{
    uint32_t ext3_start = 0;
    uint32_t ext4_start = 0;
    if (!AttachJournalledVolumes(&ext3_start, &ext4_start))
    {
        SKIP("no ext images from mke2fs");
    }
    SwapPartitionEntries(0, 3);
    bool honored = false;
    REQUIRE(FeatherOS::VFS::MountBlockDevice(0, &honored));
    REQUIRE(honored);
    REQUIRE(RootDescription() == "vda1 ext4 rw");
    REQUIRE(ReadWhole("/hello.txt") == "Hello from ext2.\n");

    REQUIRE(FeatherOS::VFS::MountBlockDevice(4, &honored));
    REQUIRE(honored);
    REQUIRE(RootDescription() == "vda4 fat16 rw");
    REQUIRE(FeatherOS::VFS::Mount("ext4", "vda1", "/mnt") == FeatherOS::VFS::MountResult::Done);
    REQUIRE(FeatherOS::VFS::Unmount("/mnt") == FeatherOS::VFS::MountResult::Done);

    SwapPartitionEntries(0, 3);
    SwapPartitionEntries(0, 2);
    REQUIRE(FeatherOS::VFS::MountBlockDevice());
    REQUIRE(RootDescription() == "vda1 ext3 rw");
}

TEST_CASE("a root= that names no usable partition falls back to the default root")
{
    uint32_t ext3_start = 0;
    uint32_t ext4_start = 0;
    if (!AttachJournalledVolumes(&ext3_start, &ext4_start))
    {
        SKIP("no ext images from mke2fs");
    }
    bool honored = true;
    REQUIRE(FeatherOS::VFS::MountBlockDevice(9, &honored));
    REQUIRE_FALSE(honored);
    REQUIRE(RootDescription() == "vda1 fat16 rw");
    REQUIRE(FeatherOS::VFS::MountBlockDevice(5, &honored));
    REQUIRE_FALSE(honored);
    REQUIRE(RootDescription() == "vda1 fat16 rw");

    REQUIRE(FeatherOS::VFS::MountBlockDevice(2, &honored));
    REQUIRE(honored);
    REQUIRE(RootDescription() == "vda2 ext2 rw");
    REQUIRE(FeatherOS::VFS::MountBlockDevice(0, &honored));
    REQUIRE(honored);
    REQUIRE(RootDescription() == "vda1 fat16 rw");
}

TEST_CASE("with no disk the root is a tmpfs with /home, and a disk's root replaces it")
{
    namespace VFS = FeatherOS::VFS;
    REQUIRE(VFS::ChooseRoot(nullptr, 0, 0) == VFS::NoRoot);

    REQUIRE(VFS::MountRamRoot());
    REQUIRE(VFS::MountRamRoot());
    REQUIRE(RootDescription() == "root tmpfs rw");
    REQUIRE(MountSource("/") == "root tmpfs rw");
    REQUIRE(MountSource("/etc") == "etc tmpfs rw");
    REQUIRE(VFS::IsDirectory("/home"));
    REQUIRE(ListDirectory("/") ==
            std::vector<std::string>{"system/", "etc/", "dev/", "proc/", "tmp/", "home/", "srv/"});
    REQUIRE(VFS::IsDirectory("/srv/www"));

    VFS::FileHandle file{};
    uint64_t written = 0;
    REQUIRE(VFS::Create("/home/note.txt", &file));
    REQUIRE(VFS::Write(&file, "no disk", 7, &written));
    VFS::Close(&file);
    REQUIRE(ReadWhole("/home/note.txt") == "no disk");
    REQUIRE(VFS::MakeDirectory("/docs"));
    REQUIRE(ListDirectory("/home") == std::vector<std::string>{"note.txt"});
    REQUIRE(VFS::SyncAll());
    REQUIRE(VFS::SyncPeriodic());
    REQUIRE(VFS::DetachAll());
    REQUIRE(VFS::Unmount("/") == FeatherOS::VFS::MountResult::Busy);

    MakeFat16Disk("contents");
    REQUIRE(VFS::MountBlockDevice());
    REQUIRE(RootDescription() == "vda1 fat16 rw");
    REQUIRE(ReadWhole("/BLOCK.TXT") == "contents");
    REQUIRE_FALSE(VFS::IsDirectory("/home"));
    REQUIRE_FALSE(VFS::IsDirectory("/docs"));

    REQUIRE(VFS::MountRamRoot());
    REQUIRE(ReadWhole("/home/note.txt") == "no disk");
    REQUIRE(VFS::Remove("/home/note.txt"));
    REQUIRE(VFS::RemoveDirectory("/docs"));
    REQUIRE(VFS::MountBlockDevice());
    REQUIRE(RootDescription() == "vda1 fat16 rw");
}

TEST_CASE("an ext4 root the core refuses to write is mounted read-only")
{
    uint32_t ext3_start = 0;
    uint32_t ext4_start = 0;
    if (!AttachJournalledVolumes(&ext3_start, &ext4_start))
    {
        SKIP("no ext images from mke2fs");
    }
    State(ext3_start) |= ErrorsBit;
    const std::vector<Sector> before = Copy(ext3_start);
    bool honored = false;
    REQUIRE(FeatherOS::VFS::MountBlockDevice(3, &honored));
    REQUIRE(honored);
    REQUIRE(RootDescription() == "vda3 ext3 ro");
    FeatherOS::VFS::FileHandle file{};
    REQUIRE_FALSE(FeatherOS::VFS::Create("/new.txt", &file));
    REQUIRE(FeatherOS::VFS::LastError() == FeatherOS::User::SyscallErrorReadOnly);
    REQUIRE(FeatherOS::VFS::DetachAll());
    REQUIRE(Copy(ext3_start) == before);
}

TEST_CASE("a failed unmount keeps the mount; an aborted journal then unmounts")
{
    using FeatherOS::VFS::MountResult;
    namespace User = FeatherOS::User;
    uint32_t ext3_start = 0;
    uint32_t ext4_start = 0;
    if (!AttachJournalledVolumes(&ext3_start, &ext4_start))
    {
        SKIP("no ext images from mke2fs");
    }
    REQUIRE(FeatherOS::VFS::MountBlockDevice());
    REQUIRE(FeatherOS::VFS::Mount("ext4", "vda4", "/mnt") == MountResult::Done);
    FeatherOS::VFS::FileHandle file{};
    REQUIRE(FeatherOS::VFS::Open("/mnt/hello.txt", &file));
    REQUIRE(FeatherOS::VFS::Unmount("/mnt") == MountResult::Busy);
    FeatherOS::VFS::Close(&file);

    WriteAndClose("/mnt/p.txt", "lost\n");
    const WriteFailureGuard guard;
    writes_fail = true;
    REQUIRE(FeatherOS::Files::Unmount("/mnt", NoWorkingDirectory, FeatherOS::Testing::Root()) ==
            User::SyscallErrorInputOutput);
    REQUIRE(MountSource("/mnt") == "vda4 ext4 rw");
    REQUIRE(FeatherOS::VFS::Unmount("/mnt") == MountResult::Done);
    REQUIRE(MountSource("/mnt").empty());
    writes_fail = false;
    REQUIRE(NeedsRecovery(ext4_start));
}

TEST_CASE("ext2 attributes reach stat and directory entries through the core driver")
{
    using FeatherOS::User::FileStatus;
    using FeatherOS::User::FileType;
    namespace User = FeatherOS::User;
    if (!AttachExt2Image())
    {
        SKIP("no ext2 image from mke2fs");
    }
    REQUIRE(FeatherOS::VFS::MountBlockDevice());
    REQUIRE(FeatherOS::VFS::Mount("ext2", "vda2", "/mnt", ReadOnly) ==
            FeatherOS::VFS::MountResult::Done);

    FileStatus status{};
    REQUIRE(FeatherOS::Files::Stat("/mnt/hello.txt", &status, FeatherOS::Testing::Root()) == 0);
    REQUIRE(status.mode == (User::ModeRegular | 0640));
    REQUIRE(status.type == FileType::Regular);
    REQUIRE(status.link_count == 2);
    REQUIRE(status.owner == 100000);
    REQUIRE(status.group == 4242);
    REQUIRE(status.size == 17);
    REQUIRE(status.access_time.seconds == 1600000000);
    REQUIRE(status.modify_time.seconds == 1577934245);
    REQUIRE(status.change_time.seconds == 1614834367);
    REQUIRE(status.read_only);
    const uint64_t hello_node = status.node;
    const uint64_t ext2_device = status.device;
    REQUIRE(FeatherOS::Files::Stat("/mnt/hard.txt", &status, FeatherOS::Testing::Root()) == 0);
    REQUIRE(status.node == hello_node);
    REQUIRE(FeatherOS::Files::Stat("/mnt", &status, FeatherOS::Testing::Root()) == 0);
    REQUIRE(status.mode == (User::ModeDirectory | 0755));
    REQUIRE(status.node == 2);
    REQUIRE(status.size == 1024);
    REQUIRE(FeatherOS::Files::Stat("/mnt/tool", &status, FeatherOS::Testing::Root()) == 0);
    REQUIRE(status.mode == (User::ModeRegular | 04755));
    REQUIRE(FeatherOS::Files::LinkStat("/mnt/fast-link", &status, FeatherOS::Testing::Root()) == 0);
    REQUIRE(status.mode == (User::ModeSymbolicLink | 0777));
    REQUIRE(status.type == FileType::SymbolicLink);
    REQUIRE(status.size == 14);
    // The core does not say what kind of special node a FIFO is.
    REQUIRE(FeatherOS::Files::Stat("/mnt/pipe", &status, FeatherOS::Testing::Root()) == 0);
    REQUIRE(status.mode == 0644);
    REQUIRE(status.type == FileType::Unknown);
    REQUIRE(FeatherOS::Files::Stat("/BLOCK.TXT", &status, FeatherOS::Testing::Root()) == 0);
    REQUIRE(status.device != ext2_device);

    FeatherOS::Files::Table table{};
    const uint64_t descriptor = FeatherOS::Files::Open(
        &table, "/mnt/hello.txt", FeatherOS::User::OpenRead, FeatherOS::Testing::Root());
    REQUIRE(FeatherOS::Files::StatDescriptor(&table, descriptor, &status) == 0);
    REQUIRE(status.node == hello_node);
    REQUIRE(status.device == ext2_device);
    REQUIRE(status.owner == 100000);
    REQUIRE(status.size == 17);
    FeatherOS::Files::CloseAll(&table);

    std::map<std::string, User::DirectoryEntry> entries;
    User::DirectoryEntry entry{};
    for (uint64_t index = 0;
         FeatherOS::Files::ReadDirectory("/mnt", index, &entry, FeatherOS::Testing::Root()) == 0;
         ++index)
    {
        entries[entry.name] = entry;
    }
    REQUIRE(entries.at("a").type == User::ModeDirectory >> User::EntryTypeShift);
    REQUIRE(entries.at("hello.txt").type == User::ModeRegular >> User::EntryTypeShift);
    REQUIRE(entries.at("hello.txt").node == hello_node);
    REQUIRE(entries.at("hello.txt").size == 17);
    REQUIRE(entries.at("fast-link").type == User::ModeSymbolicLink >> User::EntryTypeShift);
    REQUIRE(entries.at("pipe").type == 0);
    REQUIRE(FeatherOS::VFS::Unmount("/mnt") == FeatherOS::VFS::MountResult::Done);
}

TEST_CASE("ext2 links are followed by the VFS walk, into and out of other mounts")
{
    namespace User = FeatherOS::User;
    using FeatherOS::User::FileType;
    if (!AttachExt2Image())
    {
        SKIP("no ext2 image from mke2fs");
    }
    REQUIRE(FeatherOS::VFS::MountBlockDevice());
    REQUIRE(FeatherOS::VFS::Mount("ext2", "vda2", "/mnt", ReadOnly) ==
            FeatherOS::VFS::MountResult::Done);
    FeatherOS::Tmpfs::Reset();
    FeatherOS::Files::Table table{};

    // fast-link holds "a/b/c/deep.txt" in its inode; slow-link a 64-byte target that does not
    // exist, in a block of its own.
    User::FileStatus status{};
    REQUIRE(FeatherOS::Files::Stat("/mnt/fast-link", &status, FeatherOS::Testing::Root()) == 0);
    REQUIRE(status.type == FileType::Regular);
    REQUIRE(status.size == 5);
    uint64_t descriptor = FeatherOS::Files::Open(&table, "/mnt/fast-link", User::OpenRead,
                                                 FeatherOS::Testing::Root());
    char contents[16] = {};
    REQUIRE(FeatherOS::Files::Read(&table, descriptor, contents, sizeof(contents)) == 5);
    REQUIRE(std::string(contents, 5) == "deep\n");
    REQUIRE(FeatherOS::Files::Close(&table, descriptor) == 0);
    REQUIRE(FeatherOS::Files::Open(&table, "/mnt/fast-link", User::OpenRead | User::OpenNoFollow,
                                   FeatherOS::Testing::Root()) == User::SyscallErrorLoop);
    REQUIRE(FeatherOS::Files::Open(&table, "/mnt/slow-link", User::OpenRead,
                                   FeatherOS::Testing::Root()) == User::SyscallErrorNotFound);
    char target[User::MaximumPathLength];
    const std::string slow_target =
        "a/b/c/a-symbolic-link-target-that-is-longer-than-sixty-bytes.txt";
    REQUIRE(FeatherOS::Files::ReadLink("/mnt/slow-link", target, sizeof(target),
                                       FeatherOS::Testing::Root()) == slow_target.size());
    REQUIRE(std::string(target, slow_target.size()) == slow_target);
    REQUIRE(FeatherOS::Files::LinkStat("/mnt/slow-link", &status, FeatherOS::Testing::Root()) == 0);
    REQUIRE(status.size == slow_target.size());

    // From /tmp into the ext2 mount and through its own link, and out again with "..".
    REQUIRE(FeatherOS::Files::SymbolicLink("/mnt/fast-link", "/tmp/to-ext2",
                                           FeatherOS::Testing::Root()) == 0);
    REQUIRE(FeatherOS::Files::SymbolicLink("../mnt/a/b/c/..", "/tmp/up",
                                           FeatherOS::Testing::Root()) == 0);
    REQUIRE(FeatherOS::Files::ResolvePath("/tmp/to-ext2", target, sizeof(target),
                                          FeatherOS::Testing::Root()) == 19);
    REQUIRE(std::string(target) == "/mnt/a/b/c/deep.txt");
    REQUIRE(FeatherOS::Files::ResolvePath("/tmp/up/../../../tmp", target, sizeof(target),
                                          FeatherOS::Testing::Root()) == 4);
    REQUIRE(std::string(target) == "/tmp");
    descriptor =
        FeatherOS::Files::Open(&table, "/tmp/to-ext2", User::OpenRead, FeatherOS::Testing::Root());
    REQUIRE(FeatherOS::Files::Read(&table, descriptor, contents, sizeof(contents)) == 5);
    REQUIRE(FeatherOS::Files::Close(&table, descriptor) == 0);
    char working_directory[User::MaximumPathLength] = "/";
    REQUIRE(FeatherOS::Files::ChangeDirectory("/tmp/up", working_directory,
                                              FeatherOS::Testing::Root()) == 0);
    REQUIRE(std::string(working_directory) == "/mnt/a/b");

    // This ext2 mount is read-only, and FAT16 holds no links at all.
    REQUIRE(FeatherOS::Files::SymbolicLink("x", "/mnt/new-link", FeatherOS::Testing::Root()) ==
            User::SyscallErrorReadOnly);
    REQUIRE(FeatherOS::Files::Link("/mnt/hello.txt", "/mnt/hard2", FeatherOS::Testing::Root()) ==
            User::SyscallErrorReadOnly);
    REQUIRE(FeatherOS::Files::Remove("/mnt/fast-link", FeatherOS::Testing::Root()) ==
            User::SyscallErrorReadOnly);
    REQUIRE(FeatherOS::Files::SymbolicLink("x", "/fat-link", FeatherOS::Testing::Root()) ==
            User::SyscallErrorNotPermitted);
    REQUIRE(FeatherOS::Files::Link("/BLOCK.TXT", "/BLOCK2.TXT", FeatherOS::Testing::Root()) ==
            User::SyscallErrorNotPermitted);
    REQUIRE(FeatherOS::Files::Link("/mnt/hello.txt", "/tmp/hard", FeatherOS::Testing::Root()) ==
            User::SyscallErrorCrossDevice);
    REQUIRE(FeatherOS::Files::Stat("/fat-link", &status, FeatherOS::Testing::Root()) ==
            User::SyscallErrorNotFound);

    FeatherOS::Tmpfs::Reset();
    REQUIRE(FeatherOS::VFS::Unmount("/mnt") == FeatherOS::VFS::MountResult::Done);
}

TEST_CASE("ext2 names of 200 bytes and paths near PATH_MAX pass through the VFS whole")
{
    if (!AttachExt2Image())
    {
        SKIP("no ext2 image from mke2fs");
    }
    REQUIRE(FeatherOS::VFS::MountBlockDevice());
    REQUIRE(FeatherOS::VFS::Mount("ext2", "vda2", "/mnt") == FeatherOS::VFS::MountResult::Done);
    const std::string name = LongName();
    REQUIRE(Sorted(ListDirectory("/mnt/a")) == std::vector<std::string>{name + "/", "b/"});
    std::string path = "/mnt/a";
    for (int level = 0; level < 5; ++level)
    {
        path += "/" + name;
    }
    REQUIRE(path.size() == 1011);
    REQUIRE(path.size() < FeatherOS::User::MaximumPathLength);
    REQUIRE(ReadWhole(path.c_str()) == "far\n");
    FeatherOS::User::FileStatus status{};
    REQUIRE(FeatherOS::Files::Stat(path.c_str(), &status, FeatherOS::Testing::Root()) == 0);
    REQUIRE(status.size == 4);
    FeatherOS::User::DirectoryEntry entry{};
    const std::string directory = path.substr(0, path.size() - name.size() - 1);
    REQUIRE(FeatherOS::Files::ReadDirectory(directory.c_str(), 0, &entry,
                                            FeatherOS::Testing::Root()) == 0);
    REQUIRE(std::string(entry.name) == name);
    REQUIRE(FeatherOS::VFS::Unmount("/mnt") == FeatherOS::VFS::MountResult::Done);
}

TEST_CASE("an ext2 partition mounted read-write takes changes through the file syscalls")
{
    namespace User = FeatherOS::User;
    using FeatherOS::VFS::MountResult;
    if (!AttachExt2Image())
    {
        SKIP("no ext2 image from mke2fs");
    }
    REQUIRE(FeatherOS::VFS::MountBlockDevice());
    REQUIRE(FeatherOS::VFS::Mount("ext2", "vda2", "/mnt") == MountResult::Done);
    REQUIRE(MountSource("/mnt") == "vda2 ext2 rw");
    FeatherOS::Files::Table table{};

    uint64_t descriptor = FeatherOS::Files::Open(&table, "/mnt/new.txt", OpenWrite | OpenCreate,
                                                 FeatherOS::Testing::Root());
    REQUIRE_FALSE(User::IsSyscallError(descriptor));
    REQUIRE(FeatherOS::Files::Write(&table, descriptor, "written\n", 8) == 8);
    REQUIRE(FeatherOS::Files::Close(&table, descriptor) == 0);
    REQUIRE(FeatherOS::Files::MakeDirectory("/mnt/dir", FeatherOS::Testing::Root()) == 0);
    REQUIRE(FeatherOS::Files::Link("/mnt/new.txt", "/mnt/dir/hard.txt",
                                   FeatherOS::Testing::Root()) == 0);
    REQUIRE(FeatherOS::Files::SymbolicLink("../new.txt", "/mnt/dir/soft",
                                           FeatherOS::Testing::Root()) == 0);
    REQUIRE(FeatherOS::Files::Rename("/mnt/hello.txt", "/mnt/dir/hello.txt",
                                     FeatherOS::Testing::Root()) == 0);
    User::FileStatus status{};
    REQUIRE(FeatherOS::Files::Stat("/mnt/dir/soft", &status, FeatherOS::Testing::Root()) == 0);
    REQUIRE(status.link_count == 2);
    REQUIRE_FALSE(status.read_only);
    REQUIRE(ReadWhole("/mnt/dir/hard.txt") == "written\n");
    REQUIRE(ReadWhole("/mnt/dir/hello.txt") == "Hello from ext2.\n");

    // Linux's answers for "." and "..", and errors that come from the core.
    REQUIRE(FeatherOS::Files::RemoveDirectory("/mnt/dir/.", FeatherOS::Testing::Root()) ==
            User::SyscallErrorInvalidArgument);
    REQUIRE(FeatherOS::Files::RemoveDirectory("/mnt/dir/sub/..", FeatherOS::Testing::Root()) ==
            User::SyscallErrorNotFound);
    REQUIRE(FeatherOS::Files::MakeDirectory("/mnt/dir/sub", FeatherOS::Testing::Root()) == 0);
    REQUIRE(FeatherOS::Files::RemoveDirectory("/mnt/dir/sub/..", FeatherOS::Testing::Root()) ==
            User::SyscallErrorNotEmpty);
    REQUIRE(FeatherOS::Files::RemoveDirectory("/mnt/dir/sub/./", FeatherOS::Testing::Root()) ==
            User::SyscallErrorInvalidArgument);
    REQUIRE(FeatherOS::Files::Rename("/mnt/dir/.", "/mnt/elsewhere", FeatherOS::Testing::Root()) ==
            User::SyscallErrorBusy);
    REQUIRE(FeatherOS::Files::Rename("/mnt/new.txt", "/mnt/dir/..", FeatherOS::Testing::Root()) ==
            User::SyscallErrorBusy);
    REQUIRE(FeatherOS::Files::Rename("/mnt/missing/.", "/mnt/x", FeatherOS::Testing::Root()) ==
            User::SyscallErrorNotFound);
    REQUIRE(FeatherOS::Files::RemoveDirectory("/mnt/dir", FeatherOS::Testing::Root()) ==
            User::SyscallErrorNotEmpty);
    REQUIRE(FeatherOS::Files::Link("/mnt/dir", "/mnt/dir-link", FeatherOS::Testing::Root()) ==
            User::SyscallErrorNotPermitted);
    REQUIRE(
        FeatherOS::Files::Rename("/mnt/dir", "/mnt/dir/sub/inside", FeatherOS::Testing::Root()) ==
        User::SyscallErrorInvalidArgument);
    REQUIRE(FeatherOS::Files::RemoveDirectory("/mnt/dir/sub", FeatherOS::Testing::Root()) == 0);

    // A full volume: the write that fills it is short, and the next one fails with ENOSPC.
    descriptor = FeatherOS::Files::Open(&table, "/mnt/fill.bin", OpenWrite | OpenCreate,
                                        FeatherOS::Testing::Root());
    REQUIRE_FALSE(User::IsSyscallError(descriptor));
    const std::vector<char> chunk(1024 * 1024, 'f');
    uint64_t result = 0;
    for (int round = 0; round < 16; ++round)
    {
        result = FeatherOS::Files::Write(&table, descriptor, chunk.data(), chunk.size());
        if (User::IsSyscallError(result) || result < chunk.size())
        {
            break;
        }
    }
    REQUIRE(result < chunk.size());
    REQUIRE(FeatherOS::Files::Write(&table, descriptor, chunk.data(), chunk.size()) ==
            User::SyscallErrorNoSpace);
    REQUIRE(FeatherOS::Files::Close(&table, descriptor) == 0);
    REQUIRE(FeatherOS::Files::Remove("/mnt/fill.bin", FeatherOS::Testing::Root()) == 0);

    // Unmounting syncs; mounted again read-only, the changes are there and nothing changes.
    REQUIRE(FeatherOS::VFS::Unmount("/mnt") == MountResult::Done);
    REQUIRE(FeatherOS::VFS::Mount("ext2", "vda2", "/mnt", ReadOnly) == MountResult::Done);
    REQUIRE(MountSource("/mnt") == "vda2 ext2 ro");
    REQUIRE(ReadWhole("/mnt/dir/hard.txt") == "written\n");
    REQUIRE(ReadWhole("/mnt/dir/hello.txt") == "Hello from ext2.\n");
    char target[16] = {};
    REQUIRE(FeatherOS::Files::ReadLink("/mnt/dir/soft", target, sizeof(target),
                                       FeatherOS::Testing::Root()) == 10);
    REQUIRE(std::string(target, 10) == "../new.txt");
    REQUIRE(FeatherOS::Files::Stat("/mnt/hello.txt", &status, FeatherOS::Testing::Root()) ==
            User::SyscallErrorNotFound);
    REQUIRE(FeatherOS::Files::Remove("/mnt/new.txt", FeatherOS::Testing::Root()) ==
            User::SyscallErrorReadOnly);
    REQUIRE(FeatherOS::Files::Open(&table, "/mnt/new.txt", OpenWrite, FeatherOS::Testing::Root()) ==
            User::SyscallErrorReadOnly);
    REQUIRE(FeatherOS::Files::Rename("/mnt/dir/.", "/mnt/x", FeatherOS::Testing::Root()) ==
            User::SyscallErrorBusy);
    REQUIRE(FeatherOS::VFS::Unmount("/mnt") == MountResult::Done);
}

namespace
{

// The ext2 volume as the disk's first partition and FAT16 as its second, as on the QEMU test
// disk; the first sector of the ext2 partition, or 0 without the image.
uint32_t AttachExt2Root()
{
    if (!AttachExt2Image())
    {
        return 0;
    }
    uint8_t* table = disk[0].data() + 446;
    std::array<uint8_t, 16> first{};
    std::memcpy(first.data(), table, first.size());
    std::memmove(table, table + 16, first.size());
    std::memcpy(table + 16, first.data(), first.size());
    return static_cast<uint32_t>(table[8] | table[9] << 8 | table[10] << 16 | table[11] << 24);
}

std::string RootDescription()
{
    const char* type = nullptr;
    const char* source = nullptr;
    bool read_only = false;
    REQUIRE(FeatherOS::VFS::DescribeRoot(&type, &source, &read_only));
    return std::string(source) + " " + type + (read_only ? " ro" : " rw");
}

} // namespace

TEST_CASE("the first partition's ext2 volume becomes the root, read-only if it refuses writes")
{
    using FeatherOS::VFS::MountResult;
    uint32_t ext2_start = AttachExt2Root();
    if (ext2_start == 0)
    {
        SKIP("no ext2 image from mke2fs");
    }

    // s_state, 58 bytes into the superblock 1024 bytes into the volume: not cleanly unmounted.
    disk[ext2_start + 2][58] = 0;
    REQUIRE(FeatherOS::VFS::MountBlockDevice());
    REQUIRE(RootDescription() == "vda1 ext2 ro");
    REQUIRE(MountSource("/") == "vda1 ext2 ro");
    REQUIRE(ReadWhole("/hello.txt") == "Hello from ext2.\n");
    FeatherOS::VFS::FileHandle file{};
    REQUIRE_FALSE(FeatherOS::VFS::Create("/new.txt", &file));
    REQUIRE(FeatherOS::VFS::LastError() == FeatherOS::User::SyscallErrorReadOnly);

    ext2_start = AttachExt2Root();
    REQUIRE(FeatherOS::VFS::MountBlockDevice());
    REQUIRE(RootDescription() == "vda1 ext2 rw");
    REQUIRE(ReadWhole("/hello.txt") == "Hello from ext2.\n");
    REQUIRE(FeatherOS::VFS::Create("/new.txt", &file));
    uint64_t written = 0;
    REQUIRE(FeatherOS::VFS::Write(&file, "root\n", 5, &written));
    FeatherOS::VFS::Close(&file);
    REQUIRE(disk[ext2_start + 2][58] == 0);
    REQUIRE(FeatherOS::Files::SyncAll() == 0);
    REQUIRE(disk[ext2_start + 2][58] == 1);
    REQUIRE(ReadWhole("/new.txt") == "root\n");

    REQUIRE(FeatherOS::VFS::Mount("fat16", "vda1", "/mnt") == MountResult::NotFound);
    REQUIRE(FeatherOS::VFS::Mount("ext2", "vda1", "/mnt") == MountResult::Busy);
    REQUIRE(FeatherOS::VFS::Mount("fat16", "vda2", "/mnt") == MountResult::Done);
    REQUIRE(MountSource("/mnt") == "vda2 fat16 rw");
    REQUIRE(ReadWhole("/mnt/BLOCK.TXT") == "fat contents");
    REQUIRE(FeatherOS::VFS::Unmount("/mnt") == MountResult::Done);

    // The core read-only again, so changing the disk below it writes nothing; then a FAT16 disk
    // gives a FAT16 root again.
    REQUIRE(FeatherOS::VFS::Remount("/", FeatherOS::Filesystem::MountMode::ReadOnly) ==
            MountResult::Done);
    MakeFat16Disk("contents");
    REQUIRE(FeatherOS::VFS::MountBlockDevice());
    REQUIRE(RootDescription() == "vda1 fat16 rw");
    REQUIRE(FeatherOS::VFS::Mount("ext2", "vda2", "/mnt") == MountResult::UnknownType);
}

TEST_CASE("an idle periodic sync writes nothing")
{
    using FeatherOS::VFS::MountResult;
    const uint32_t ext2_start = AttachExt2Root();
    uint32_t ext4_start = 0;
    if (ext2_start == 0 || !AppendExtImage(FEATHEROS_EXT3_TEST_IMAGE, 2))
    {
        SKIP("no ext images from mke2fs");
    }
    ext4_start = static_cast<uint32_t>(disk.size());
    REQUIRE(AppendExtImage(FEATHEROS_EXT4_TEST_IMAGE, 3));
    REQUIRE(FeatherOS::VFS::MountBlockDevice());
    REQUIRE(RootDescription() == "vda1 ext2 rw");
    REQUIRE(FeatherOS::VFS::Mount("ext4", "vda4", "/mnt") == MountResult::Done);
    REQUIRE(MountSource("/mnt") == "vda4 ext4 rw");
    WriteAndClose("/root.txt", "root\n");
    WriteAndClose("/mnt/p.txt", "periodic\n");

    REQUIRE(FeatherOS::Files::SyncPeriodic() == 0);
    const std::vector<Sector> settled = disk;
    for (int pass = 0; pass < 3; ++pass)
    {
        REQUIRE(FeatherOS::Files::SyncPeriodic() == 0);
        REQUIRE(disk == settled);
    }
    REQUIRE(State(ext2_start) == 1);
    REQUIRE(NeedsRecovery(ext4_start));
    REQUIRE(FeatherOS::VFS::Unmount("/mnt") == MountResult::Done);
    REQUIRE(FeatherOS::Files::SyncAll() == 0);
}

TEST_CASE("the periodic sync leaves a written ext2 root clean and consistent")
{
    const uint32_t start = AttachExt2Root();
    if (start == 0)
    {
        SKIP("no ext2 image from mke2fs");
    }
    REQUIRE(FeatherOS::VFS::MountBlockDevice());
    REQUIRE(RootDescription() == "vda1 ext2 rw");
    WriteAndClose("/new.txt", "periodic root\n");
    REQUIRE(State(start) == 0);
    const std::vector<Sector> unclean = Copy(start);
    REQUIRE(FeatherOS::Files::SyncPeriodic() == 0);
    REQUIRE(State(start) == 1);
    const std::vector<Sector> clean = Copy(start);

    const CoreView refused = MountCopy(FeatherDisk::Ext::Ext2Type(), unclean, "new.txt");
    REQUIRE_FALSE(refused.writable);
    const CoreView taken = MountCopy(FeatherDisk::Ext::Ext2Type(), clean, "new.txt");
    REQUIRE(taken.writable);
    REQUIRE(taken.contents == "periodic root\n");

    const WriteFailureGuard guard;
    std::vector<std::pair<uint64_t, uint8_t>> first_write;
    on_write = [&](uint64_t sector, const void* data)
    {
        if (first_write.empty())
        {
            first_write.emplace_back(sector, static_cast<const uint8_t*>(data)[StateOffset]);
        }
    };
    WriteAndClose("/second.txt", "second\n");
    REQUIRE(first_write.size() == 1);
    REQUIRE(first_write[0].first == start + SuperblockSector);
    REQUIRE(first_write[0].second == 0);
    on_write = nullptr;
    REQUIRE(FeatherOS::Files::SyncAll() == 0);
}
namespace
{

constexpr FeatherOS::Filesystem::MountMode ReadWrite = FeatherOS::Filesystem::MountMode::ReadWrite;

uint64_t CreateFile(const char* path)
{
    FeatherOS::Files::Table table{};
    const uint64_t descriptor =
        FeatherOS::Files::Open(&table, path, OpenWrite | OpenCreate, FeatherOS::Testing::Root());
    if (!FeatherOS::User::IsSyscallError(descriptor))
    {
        FeatherOS::Files::Close(&table, descriptor);
        return 0;
    }
    return descriptor;
}

bool MountExt4AtMnt(uint32_t* ext4_start)
{
    uint32_t ext3_start = 0;
    if (!AttachJournalledVolumes(&ext3_start, ext4_start))
    {
        return false;
    }
    REQUIRE(FeatherOS::VFS::MountBlockDevice());
    REQUIRE(FeatherOS::VFS::Mount("ext4", "vda4", "/mnt") == FeatherOS::VFS::MountResult::Done);
    return true;
}

} // namespace

TEST_CASE("remount switches an ext4 mount between read-only and read-write")
{
    using FeatherOS::VFS::MountResult;
    namespace User = FeatherOS::User;
    uint32_t start = 0;
    if (!MountExt4AtMnt(&start))
    {
        SKIP("no ext images from mke2fs");
    }
    WriteAndClose("/mnt/r.txt", "remount\n");
    REQUIRE(NeedsRecovery(start));

    REQUIRE(FeatherOS::Files::Remount("/mnt", ReadOnly, FeatherOS::Testing::Root()) == 0);
    REQUIRE(MountSource("/mnt") == "vda4 ext4 ro");
    REQUIRE_FALSE(NeedsRecovery(start));
    REQUIRE(CreateFile("/mnt/new.txt") == User::SyscallErrorReadOnly);
    REQUIRE(ReadWhole("/mnt/r.txt") == "remount\n");
    REQUIRE(ReadWhole("/mnt/hello.txt") == "Hello from ext2.\n");

    const std::vector<Sector> snapshot = disk;
    for (int pass = 0; pass < 3; ++pass)
    {
        REQUIRE(FeatherOS::Files::SyncPeriodic() == 0);
    }
    REQUIRE(FeatherOS::Files::SyncAll() == 0);
    REQUIRE(FeatherOS::VFS::DetachAll());
    REQUIRE(FeatherOS::Files::Remount("/mnt", ReadOnly, FeatherOS::Testing::Root()) == 0);
    REQUIRE(disk == snapshot);

    REQUIRE(FeatherOS::Files::Remount("/mnt", ReadWrite, FeatherOS::Testing::Root()) == 0);
    REQUIRE(MountSource("/mnt") == "vda4 ext4 rw");
    REQUIRE(FeatherOS::Files::Remount("/mnt", ReadWrite, FeatherOS::Testing::Root()) == 0);
    WriteAndClose("/mnt/w.txt", "again\n");
    REQUIRE(NeedsRecovery(start));
    REQUIRE(FeatherOS::VFS::Unmount("/mnt") == MountResult::Done);
    REQUIRE_FALSE(NeedsRecovery(start));
    REQUIRE(FeatherOS::VFS::Mount("ext4", "vda4", "/mnt", ReadOnly) == MountResult::Done);
    REQUIRE(ReadWhole("/mnt/r.txt") == "remount\n");
    REQUIRE(ReadWhole("/mnt/w.txt") == "again\n");
    REQUIRE(FeatherOS::VFS::Unmount("/mnt") == MountResult::Done);
}

namespace
{

// The root remounted read-only and back, with /etc as the root's own directory; /etc is the
// tmpfs again after.
void CheckRootRemount(const char* description, const std::function<bool()>& marked_clean)
{
    namespace User = FeatherOS::User;
    REQUIRE(RootDescription() == std::string(description) + " rw");
    // UseRootEtc reads the initramfs, which would otherwise be an earlier test's freed archive.
    const std::vector<uint8_t> archive = MakeTarArchive("etc/hosts", "127.0.0.1 localhost\n");
    REQUIRE(FeatherOS::Initramfs::Mount(archive.data(), archive.size()));
    REQUIRE(FeatherOS::VFS::UseRootEtc());
    WriteAndClose("/etc/kept.txt", "etc\n");
    WriteAndClose("/data.txt", "data\n");

    REQUIRE(FeatherOS::Files::Remount("/", ReadOnly, FeatherOS::Testing::Root()) == 0);
    REQUIRE(RootDescription() == std::string(description) + " ro");
    REQUIRE(marked_clean());
    REQUIRE(CreateFile("/etc/new.txt") == User::SyscallErrorReadOnly);
    REQUIRE(CreateFile("/new.txt") == User::SyscallErrorReadOnly);
    REQUIRE(CreateFile("/tmp/new.txt") == 0);
    REQUIRE(FeatherOS::Files::Remove("/tmp/new.txt", FeatherOS::Testing::Root()) == 0);
    REQUIRE(ReadWhole("/etc/kept.txt") == "etc\n");
    REQUIRE(ReadWhole("/data.txt") == "data\n");

    const std::vector<Sector> snapshot = disk;
    REQUIRE(FeatherOS::VFS::DetachAll());
    REQUIRE(disk == snapshot);

    REQUIRE(FeatherOS::Files::Remount("/", ReadWrite, FeatherOS::Testing::Root()) == 0);
    REQUIRE(RootDescription() == std::string(description) + " rw");
    WriteAndClose("/etc/second.txt", "back\n");
    REQUIRE(ReadWhole("/etc/second.txt") == "back\n");
    REQUIRE(FeatherOS::VFS::DetachAll());
    REQUIRE(MountSource("/etc").empty());
    REQUIRE(FeatherOS::VFS::Mount("tmpfs", "etc", "/etc") == FeatherOS::VFS::MountResult::Done);
}

} // namespace

TEST_CASE("the ext2 root remounts read-only and back, and /etc follows it")
{
    const uint32_t start = AttachExt2Root();
    if (start == 0)
    {
        SKIP("no ext2 image from mke2fs");
    }
    REQUIRE(FeatherOS::VFS::MountBlockDevice());
    CheckRootRemount("vda1 ext2", [&] { return State(start) == 1; });
}

TEST_CASE("the ext4 root remounts read-only and back, and /etc follows it")
{
    uint32_t ext3_start = 0;
    uint32_t ext4_start = 0;
    if (!AttachJournalledVolumes(&ext3_start, &ext4_start))
    {
        SKIP("no ext images from mke2fs");
    }
    REQUIRE(FeatherOS::VFS::MountBlockDevice(4));
    CheckRootRemount("vda4 ext4", [&] { return !NeedsRecovery(ext4_start); });
}

namespace
{

using AccountFiles = std::vector<std::pair<std::string, std::string>>;

// The mounted root gets its own /etc with files, becomes read-only, and /etc is the RAM copy of
// an initramfs that holds a passwd of its own, as after MountAndVerifyDisk.
void ReadOnlyRootWithEtc(const AccountFiles& files, const std::function<void()>& more = nullptr)
{
    const std::vector<uint8_t> first = MakeTarArchive("etc/hosts", "127.0.0.1 localhost\n");
    REQUIRE(FeatherOS::Initramfs::Mount(first.data(), first.size()));
    REQUIRE(FeatherOS::VFS::UseRootEtc());
    for (const auto& [name, text] : files)
    {
        WriteAndClose(("/etc/" + name).c_str(), text);
    }
    if (more)
    {
        more();
    }
    REQUIRE(FeatherOS::Files::Remount("/", ReadOnly, FeatherOS::Testing::Root()) == 0);
    REQUIRE(FeatherOS::VFS::DetachAll());
    const std::vector<uint8_t> archive =
        MakeTarArchive({{"etc/passwd", "initramfs:x:0:0::/:\n"},
                        {"etc/security-version", "9\n"},
                        {"etc/hosts", "127.0.0.1 localhost\n"}});
    REQUIRE(FeatherOS::Initramfs::Mount(archive.data(), archive.size()));
    FeatherOS::Tmpfs::Reset();
    REQUIRE(FeatherOS::VFS::LoadEtc());
    REQUIRE(FeatherOS::VFS::Mount("tmpfs", "etc", "/etc") == FeatherOS::VFS::MountResult::Done);
}

struct AccountReadFailure
{
    AccountReadFailure()
    {
        HostPageCache::InvalidateAll();
        reads_fail = true;
    }
    ~AccountReadFailure()
    {
        reads_fail = false;
    }
};

bool InEtc(const char* name)
{
    FeatherOS::VFS::FileInfo info{};
    return FeatherOS::VFS::Stat((std::string("/etc/") + name).c_str(), &info);
}

void CheckOwnerAndMode(const char* name, uint32_t mode)
{
    FeatherOS::VFS::FileInfo info{};
    REQUIRE(FeatherOS::VFS::Stat((std::string("/etc/") + name).c_str(), &info));
    CHECK(info.owner == 0);
    CHECK(info.group == 0);
    CHECK((info.mode & 07777) == mode);
}

const AccountFiles StoredAccounts = {{"passwd", "root:x:0:0:Root:/:/system/shell\n"},
                                     {"group", "root:x:0:\n"},
                                     {"shadow", "root:00ab:9\n"},
                                     {"security-version", "2\n"}};

void CheckStoredAccountsCopied()
{
    using FeatherOS::VFS::RootAccounts;
    REQUIRE(FeatherOS::VFS::LoadRootAccounts() == RootAccounts::Copied);
    for (const auto& [name, text] : StoredAccounts)
    {
        INFO(name);
        CHECK(ReadWhole(("/etc/" + name).c_str()) == text);
        CheckOwnerAndMode(name.c_str(), name == "shadow" ? 0600 : 0644);
    }
    CHECK(ReadWhole("/etc/hosts") == "127.0.0.1 localhost\n");
    // Again: the same, and no second copy of anything.
    REQUIRE(FeatherOS::VFS::LoadRootAccounts() == RootAccounts::Copied);
    CHECK(ReadWhole("/etc/passwd") == StoredAccounts[0].second);
}

} // namespace

TEST_CASE("T29c: a read-only ext2 root's accounts replace the initramfs's in the RAM /etc",
          "[root_accounts]")
{
    if (AttachExt2Root() == 0)
    {
        SKIP("no ext2 image from mke2fs");
    }
    REQUIRE(FeatherOS::VFS::MountBlockDevice());
    ReadOnlyRootWithEtc(StoredAccounts);
    REQUIRE(RootDescription() == "vda1 ext2 ro");
    CheckStoredAccountsCopied();
}

TEST_CASE("T29c: a read-only FAT16 root's accounts are copied too", "[root_accounts]")
{
    MakeFat16Disk("contents");
    REQUIRE(FeatherOS::VFS::MountBlockDevice());
    ReadOnlyRootWithEtc(StoredAccounts);
    CheckStoredAccountsCopied();
}

TEST_CASE("T29c: a root with none of the four files leaves none of the initramfs's",
          "[root_accounts]")
{
    MakeFat16Disk("contents");
    REQUIRE(FeatherOS::VFS::MountBlockDevice());
    ReadOnlyRootWithEtc({});
    REQUIRE(FeatherOS::VFS::LoadRootAccounts() == FeatherOS::VFS::RootAccounts::None);
    for (const char* name : {"passwd", "group", "shadow", "security-version"})
    {
        INFO(name);
        CHECK_FALSE(InEtc(name));
    }
    CHECK(ReadWhole("/etc/hosts") == "127.0.0.1 localhost\n");
}

TEST_CASE("T29c: a file that is too big is unreadable: shadow empty, the version kept",
          "[root_accounts]")
{
    using FeatherOS::VFS::RootAccounts;
    MakeFat16Disk("contents");
    REQUIRE(FeatherOS::VFS::MountBlockDevice());
    AccountFiles files = StoredAccounts;
    files[2].second = std::string(FeatherOS::VFS::MaximumAccountFileSize + 1, 'x');
    ReadOnlyRootWithEtc(files);
    REQUIRE(FeatherOS::VFS::LoadRootAccounts() == RootAccounts::Unreadable);
    CHECK(ReadWhole("/etc/passwd") == StoredAccounts[0].second);
    CHECK(ReadWhole("/etc/group") == StoredAccounts[1].second);
    CHECK(ReadWhole("/etc/shadow").empty());
    CheckOwnerAndMode("shadow", 0600);
    CHECK(ReadWhole("/etc/security-version") == "2\n");

    files[2].second = std::string(FeatherOS::VFS::MaximumAccountFileSize, 'x');
    MakeFat16Disk("contents");
    REQUIRE(FeatherOS::VFS::MountBlockDevice());
    ReadOnlyRootWithEtc(files);
    REQUIRE(FeatherOS::VFS::LoadRootAccounts() == RootAccounts::Copied);
}

TEST_CASE("T29c: a version that cannot be read becomes 2, which the migration leaves alone",
          "[root_accounts]")
{
    using FeatherOS::VFS::RootAccounts;
    MakeFat16Disk("contents");
    REQUIRE(FeatherOS::VFS::MountBlockDevice());
    AccountFiles files = StoredAccounts;
    files.pop_back();
    ReadOnlyRootWithEtc(files, [] { REQUIRE(FeatherOS::VFS::MakeDirectory("/etc/security-version")); });
    REQUIRE(FeatherOS::VFS::LoadRootAccounts() == RootAccounts::Unreadable);
    CHECK(ReadWhole("/etc/security-version") == "2\n");
    CHECK(ReadWhole("/etc/shadow").empty());
    CHECK(ReadWhole("/etc/passwd") == StoredAccounts[0].second);
}

TEST_CASE("T29c: a root that fails every read leaves an empty shadow and version 2",
          "[root_accounts]")
{
    using FeatherOS::VFS::RootAccounts;
    MakeFat16Disk("contents");
    REQUIRE(FeatherOS::VFS::MountBlockDevice());
    ReadOnlyRootWithEtc(StoredAccounts);
    const AccountReadFailure failure;
    REQUIRE(FeatherOS::VFS::LoadRootAccounts() == RootAccounts::Unreadable);
    reads_fail = false;
    CHECK(ReadWhole("/etc/shadow").empty());
    CHECK(ReadWhole("/etc/security-version") == "2\n");
    CHECK_FALSE(InEtc("passwd"));
    CHECK_FALSE(InEtc("group"));
}

namespace
{

void FillTmpfs()
{
    uint32_t node = 0;
    for (int index = 0; index < 1000; ++index)
    {
        if (!FeatherOS::Tmpfs::Create(FeatherOS::Tmpfs::Root::Tmp,
                                      ("fill" + std::to_string(index)).c_str(), &node))
        {
            return;
        }
    }
    FAIL("the RAM file system never filled");
}

} // namespace

TEST_CASE("T29c: a RAM /etc too full for the stand-in is Failed, with the version written first",
          "[root_accounts]")
{
    using FeatherOS::VFS::RootAccounts;
    MakeFat16Disk("contents");
    REQUIRE(FeatherOS::VFS::MountBlockDevice());
    ReadOnlyRootWithEtc(StoredAccounts);
    // Only the initramfs's version is there to give up its slot: the version takes it, the shadow
    // finds none.
    REQUIRE(FeatherOS::Tmpfs::Remove(FeatherOS::Tmpfs::Root::Etc, "passwd"));
    FillTmpfs();
    const AccountReadFailure failure;
    REQUIRE(FeatherOS::VFS::LoadRootAccounts() == RootAccounts::Failed);
    reads_fail = false;
    CHECK(ReadWhole("/etc/security-version") == "2\n");
    CHECK_FALSE(InEtc("shadow"));
    CHECK_FALSE(InEtc("passwd"));
}

TEST_CASE("T29c: the RAM root keeps the initramfs's /etc and nothing is copied", "[root_accounts]")
{
    const std::vector<uint8_t> archive = MakeTarArchive("etc/passwd", "initramfs:x:0:0::/:\n");
    REQUIRE(FeatherOS::Initramfs::Mount(archive.data(), archive.size()));
    FeatherOS::Tmpfs::Reset();
    REQUIRE(FeatherOS::VFS::LoadEtc());
    REQUIRE(FeatherOS::VFS::MountRamRoot());
    REQUIRE(FeatherOS::VFS::LoadRootAccounts() == FeatherOS::VFS::RootAccounts::None);
    CHECK(ReadWhole("/etc/passwd") == "initramfs:x:0:0::/:\n");
}

TEST_CASE("remount refuses while a file on the mount is open for writing")
{
    using FeatherOS::VFS::MountResult;
    namespace User = FeatherOS::User;
    uint32_t start = 0;
    if (!MountExt4AtMnt(&start))
    {
        SKIP("no ext images from mke2fs");
    }
    FeatherOS::Files::Table table{};
    const uint64_t writer = FeatherOS::Files::Open(&table, "/mnt/f.txt", OpenWrite | OpenCreate,
                                                   FeatherOS::Testing::Root());
    REQUIRE_FALSE(User::IsSyscallError(writer));
    REQUIRE(FeatherOS::Files::Write(&table, writer, "held\n", 5) == 5);

    const std::vector<Sector> snapshot = disk;
    REQUIRE(FeatherOS::Files::Remount("/mnt", ReadOnly, FeatherOS::Testing::Root()) ==
            User::SyscallErrorBusy);
    REQUIRE(disk == snapshot);
    REQUIRE(MountSource("/mnt") == "vda4 ext4 rw");
    REQUIRE(FeatherOS::Files::Write(&table, writer, "more\n", 5) == 5);
    REQUIRE(FeatherOS::Files::Close(&table, writer) == 0);

    const uint64_t reader =
        FeatherOS::Files::Open(&table, "/mnt/f.txt", OpenRead, FeatherOS::Testing::Root());
    REQUIRE_FALSE(User::IsSyscallError(reader));
    REQUIRE(FeatherOS::Files::Remount("/mnt", ReadOnly, FeatherOS::Testing::Root()) == 0);
    REQUIRE(MountSource("/mnt") == "vda4 ext4 ro");
    char contents[16] = {};
    REQUIRE(FeatherOS::Files::Read(&table, reader, contents, sizeof(contents)) == 10);
    REQUIRE(std::string(contents, 10) == "held\nmore\n");
    REQUIRE(FeatherOS::Files::Remount("/mnt", ReadWrite, FeatherOS::Testing::Root()) == 0);
    REQUIRE(FeatherOS::Files::Close(&table, reader) == 0);
    REQUIRE(FeatherOS::VFS::Unmount("/mnt") == MountResult::Done);
}

TEST_CASE("a remount to read-write that the core refuses gives EROFS and writes nothing")
{
    using FeatherOS::VFS::MountResult;
    namespace User = FeatherOS::User;
    uint32_t ext3_start = 0;
    uint32_t ext4_start = 0;
    if (!AttachJournalledVolumes(&ext3_start, &ext4_start))
    {
        SKIP("no ext images from mke2fs");
    }
    State(ext3_start) |= ErrorsBit;
    REQUIRE(FeatherOS::VFS::MountBlockDevice());
    REQUIRE(FeatherOS::VFS::Mount("ext3", "vda3", "/mnt") == MountResult::Done);
    REQUIRE(MountSource("/mnt") == "vda3 ext3 ro");
    std::vector<Sector> snapshot = disk;
    REQUIRE(FeatherOS::Files::Remount("/mnt", ReadWrite, FeatherOS::Testing::Root()) ==
            User::SyscallErrorReadOnly);
    REQUIRE(MountSource("/mnt") == "vda3 ext3 ro");
    REQUIRE(CreateFile("/mnt/new.txt") == User::SyscallErrorReadOnly);
    REQUIRE(FeatherOS::Files::Remount("/mnt", ReadWrite, FeatherOS::Testing::Root()) ==
            User::SyscallErrorReadOnly);
    REQUIRE(disk == snapshot);
    REQUIRE(FeatherOS::VFS::Unmount("/mnt") == MountResult::Done);

    // An ext2 volume that was not cleanly unmounted.
    State(DiskSectorCount) = 0;
    REQUIRE(FeatherOS::VFS::MountBlockDevice());
    REQUIRE(FeatherOS::VFS::Mount("ext2", "vda2", "/mnt") == MountResult::Done);
    REQUIRE(MountSource("/mnt") == "vda2 ext2 ro");
    snapshot = disk;
    REQUIRE(FeatherOS::Files::Remount("/mnt", ReadWrite, FeatherOS::Testing::Root()) ==
            User::SyscallErrorReadOnly);
    REQUIRE(MountSource("/mnt") == "vda2 ext2 ro");
    REQUIRE(disk == snapshot);
    REQUIRE(FeatherOS::VFS::Unmount("/mnt") == MountResult::Done);

    // A clean volume mounted read-only takes writes after a remount.
    REQUIRE(FeatherOS::VFS::MountBlockDevice());
    REQUIRE(FeatherOS::VFS::Mount("ext4", "vda4", "/mnt", ReadOnly) == MountResult::Done);
    REQUIRE(MountSource("/mnt") == "vda4 ext4 ro");
    REQUIRE(FeatherOS::Files::Remount("/mnt", ReadWrite, FeatherOS::Testing::Root()) == 0);
    REQUIRE(MountSource("/mnt") == "vda4 ext4 rw");
    WriteAndClose("/mnt/now.txt", "writable\n");
    REQUIRE(FeatherOS::VFS::Unmount("/mnt") == MountResult::Done);
}

TEST_CASE("an aborted journal shows read-only in /proc/mounts and stays that way")
{
    using FeatherOS::VFS::MountResult;
    namespace User = FeatherOS::User;
    for (const bool abort_in_sync : {false, true})
    {
        INFO(std::string("abort in a periodic sync: ") + (abort_in_sync ? "yes" : "no"));
        uint32_t start = 0;
        if (!MountExt4AtMnt(&start))
        {
            SKIP("no ext images from mke2fs");
        }
        WriteAndClose("/mnt/kept.txt", "committed\n");
        REQUIRE(FeatherOS::Files::SyncPeriodic() == 0);
        WriteAndClose("/mnt/lost.txt", "running\n");
        {
            const WriteFailureGuard guard;
            writes_fail = true;
            if (abort_in_sync)
            {
                REQUIRE(FeatherOS::Files::SyncPeriodic() == User::SyscallErrorInputOutput);
            }
            else
            {
                // Changes fill the running transaction until one of them has to commit it.
                uint64_t result = 0;
                for (int index = 0; result == 0 && index < 4000; ++index)
                {
                    result = FeatherOS::Files::MakeDirectory(
                        ("/mnt/directory-" + std::to_string(index)).c_str(),
                        FeatherOS::Testing::Root());
                }
                REQUIRE(result != 0);
            }
            REQUIRE(MountSource("/mnt") == "vda4 ext4 ro");
            REQUIRE(CreateFile("/mnt/more.txt") == User::SyscallErrorReadOnly);
        }

        const uint32_t flushes = flush_count;
        REQUIRE(FeatherOS::Files::SyncPeriodic() == 0);
        REQUIRE(flush_count == flushes);
        const std::vector<Sector> snapshot = disk;
        REQUIRE(FeatherOS::Files::Remount("/mnt", ReadWrite, FeatherOS::Testing::Root()) ==
                User::SyscallErrorReadOnly);
        REQUIRE(MountSource("/mnt") == "vda4 ext4 ro");
        REQUIRE(FeatherOS::Files::Remount("/mnt", ReadOnly, FeatherOS::Testing::Root()) == 0);
        REQUIRE(disk == snapshot);
        REQUIRE(NeedsRecovery(start));

        REQUIRE(FeatherOS::VFS::Unmount("/mnt") == MountResult::Done);
        REQUIRE(FeatherOS::VFS::Mount("ext4", "vda4", "/mnt") == MountResult::Done);
        REQUIRE(MountSource("/mnt") == "vda4 ext4 rw");
        REQUIRE(ReadWhole("/mnt/kept.txt") == "committed\n");
        REQUIRE(FeatherOS::VFS::Unmount("/mnt") == MountResult::Done);
    }
}

TEST_CASE("a failed close keeps the mount and shows it read-only")
{
    using FeatherOS::VFS::MountResult;
    namespace User = FeatherOS::User;
    uint32_t start = 0;
    if (!MountExt4AtMnt(&start))
    {
        SKIP("no ext images from mke2fs");
    }
    WriteAndClose("/mnt/p.txt", "pending\n");
    {
        const WriteFailureGuard guard;
        writes_fail = true;
        REQUIRE(FeatherOS::Files::Remount("/mnt", ReadOnly, FeatherOS::Testing::Root()) ==
                User::SyscallErrorInputOutput);
        REQUIRE(MountSource("/mnt") == "vda4 ext4 ro");
    }
    const std::vector<Sector> snapshot = disk;
    REQUIRE(FeatherOS::Files::Remount("/mnt", ReadOnly, FeatherOS::Testing::Root()) == 0);
    REQUIRE(disk == snapshot);
    REQUIRE(NeedsRecovery(start));
    REQUIRE(FeatherOS::VFS::Unmount("/mnt") == MountResult::Done);
}

namespace
{

struct ReadFailureGuard
{
    ~ReadFailureGuard()
    {
        reads_fail = false;
    }
};

void CheckFailedReopen(const char* point)
{
    namespace User = FeatherOS::User;
    FeatherOS::Files::Table table{};
    {
        const ReadFailureGuard guard;
        // Reads fail only once the call has passed its own checks, which read the volume too.
        FeatherOS::Files::Testing::SetPauseHook(
            [](const char* point_name)
            {
                if (std::string_view(point_name) == "remount.held")
                {
                    HostPageCache::InvalidateAll();
                    reads_fail = true;
                }
            });
        const uint64_t remounted =
            FeatherOS::Files::Remount(point, ReadWrite, FeatherOS::Testing::Root());
        FeatherOS::Files::Testing::SetPauseHook(nullptr);
        REQUIRE(remounted == User::SyscallErrorInputOutput);
    }
    REQUIRE(MountSource(point) == "vda4 ext4 ro");
    const std::string file = std::string(point) + "/r.txt";
    REQUIRE(User::IsSyscallError(
        FeatherOS::Files::Open(&table, file.c_str(), User::OpenRead, FeatherOS::Testing::Root())));
    FeatherOS::VFS::FileHandle handle{};
    REQUIRE_FALSE(FeatherOS::VFS::Open(file.c_str(), &handle));
    REQUIRE(CreateFile((std::string(point) + "/new.txt").c_str()) == User::SyscallErrorReadOnly);
    REQUIRE(FeatherOS::Files::SyncAll() == 0);
    REQUIRE(FeatherOS::Files::SyncPeriodic() == 0);
}

} // namespace

TEST_CASE("a remount whose reopen fails leaves a mount that fails cleanly and reopens later")
{
    using FeatherOS::VFS::MountResult;
    uint32_t start = 0;
    if (!MountExt4AtMnt(&start))
    {
        SKIP("no ext images from mke2fs");
    }
    WriteAndClose("/mnt/r.txt", "remount\n");

    SECTION("after a read-only remount, then a second remount")
    {
        REQUIRE(FeatherOS::Files::Remount("/mnt", ReadOnly, FeatherOS::Testing::Root()) == 0);
        CheckFailedReopen("/mnt");
        REQUIRE(FeatherOS::Files::Remount("/mnt", ReadWrite, FeatherOS::Testing::Root()) == 0);
        REQUIRE(MountSource("/mnt") == "vda4 ext4 rw");
        REQUIRE(ReadWhole("/mnt/r.txt") == "remount\n");
        WriteAndClose("/mnt/w.txt", "again\n");
    }
    SECTION("after a read-only mount, then unmount and mount")
    {
        REQUIRE(FeatherOS::VFS::Unmount("/mnt") == MountResult::Done);
        REQUIRE(FeatherOS::VFS::Mount("ext4", "vda4", "/mnt", ReadOnly) == MountResult::Done);
        CheckFailedReopen("/mnt");
        REQUIRE(FeatherOS::VFS::Unmount("/mnt") == MountResult::Done);
        REQUIRE(FeatherOS::VFS::Mount("ext4", "vda4", "/mnt") == MountResult::Done);
        REQUIRE(MountSource("/mnt") == "vda4 ext4 rw");
        REQUIRE(ReadWhole("/mnt/r.txt") == "remount\n");
        WriteAndClose("/mnt/w.txt", "again\n");
    }
    REQUIRE(FeatherOS::VFS::Unmount("/mnt") == MountResult::Done);
    REQUIRE_FALSE(NeedsRecovery(start));
}

TEST_CASE("a remount to read-write that replays the journal waits for open files")
{
    using FeatherOS::VFS::MountResult;
    namespace User = FeatherOS::User;
    uint32_t start = 0;
    if (!MountExt4AtMnt(&start))
    {
        SKIP("no ext images from mke2fs");
    }
    WriteAndClose("/mnt/lost.txt", "replayed\n");
    REQUIRE(FeatherOS::Files::SyncPeriodic() == 0);
    const std::vector<Sector> crashed = Copy(start);
    REQUIRE(FeatherOS::VFS::Unmount("/mnt") == MountResult::Done);
    std::copy(crashed.begin(), crashed.end(), disk.begin() + start);
    REQUIRE(NeedsRecovery(start));

    REQUIRE(FeatherOS::VFS::MountBlockDevice());
    REQUIRE(FeatherOS::VFS::Mount("ext4", "vda4", "/mnt", ReadOnly) == MountResult::Done);
    FeatherOS::VFS::FileInfo info{};
    REQUIRE_FALSE(FeatherOS::VFS::Stat("/mnt/lost.txt", &info));
    const std::vector<Sector> snapshot = disk;

    FeatherOS::Files::Table table{};
    const uint64_t reader =
        FeatherOS::Files::Open(&table, "/mnt/hello.txt", OpenRead, FeatherOS::Testing::Root());
    REQUIRE_FALSE(User::IsSyscallError(reader));
    REQUIRE(FeatherOS::Files::Remount("/mnt", ReadWrite, FeatherOS::Testing::Root()) ==
            User::SyscallErrorBusy);
    REQUIRE(MountSource("/mnt") == "vda4 ext4 ro");
    REQUIRE(disk == snapshot);
    REQUIRE(FeatherOS::Files::Close(&table, reader) == 0);

    REQUIRE(FeatherOS::Files::Remount("/mnt", ReadWrite, FeatherOS::Testing::Root()) == 0);
    REQUIRE(MountSource("/mnt") == "vda4 ext4 rw");
    REQUIRE(ReadWhole("/mnt/lost.txt") == "replayed\n");
    REQUIRE(FeatherOS::VFS::Unmount("/mnt") == MountResult::Done);
}

TEST_CASE("FAT16 remounts read-only with a flush and back")
{
    using FeatherOS::VFS::MountResult;
    namespace User = FeatherOS::User;
    uint32_t ext3_start = 0;
    uint32_t ext4_start = 0;
    if (!AttachJournalledVolumes(&ext3_start, &ext4_start))
    {
        SKIP("no ext images from mke2fs");
    }
    REQUIRE(FeatherOS::VFS::MountBlockDevice(4));
    REQUIRE(FeatherOS::VFS::Mount("fat16", "vda1", "/fat") == MountResult::Done);
    WriteAndClose("/fat/FIRST.TXT", "first");

    const uint32_t flushes = flush_count;
    REQUIRE(FeatherOS::Files::Remount("/fat", ReadOnly, FeatherOS::Testing::Root()) == 0);
    REQUIRE(flush_count == flushes + 1);
    REQUIRE(MountSource("/fat") == "vda1 fat16 ro");
    REQUIRE(CreateFile("/fat/SECOND.TXT") == User::SyscallErrorReadOnly);
    REQUIRE(ReadWhole("/fat/FIRST.TXT") == "first");
    REQUIRE(ReadWhole("/fat/BLOCK.TXT") == "fat contents");

    REQUIRE(FeatherOS::Files::Remount("/fat", ReadWrite, FeatherOS::Testing::Root()) == 0);
    REQUIRE(MountSource("/fat") == "vda1 fat16 rw");
    WriteAndClose("/fat/SECOND.TXT", "second");
    REQUIRE(ReadWhole("/fat/FIRST.TXT") == "first");
    REQUIRE(FeatherOS::VFS::Unmount("/fat") == MountResult::Done);
}

namespace
{

using Recorded = std::vector<std::pair<uint64_t, Sector>>;

// What the target name holds on a copy of base after each prefix of writes; "<missing>" for none.
std::set<std::string> TargetsAfterPrefixes(FeatherDisk::FilesystemType& type,
                                           const std::vector<Sector>& base, const Recorded& writes,
                                           const char* source, const char* target)
{
    std::set<std::string> seen;
    for (size_t count = 0; count <= writes.size(); ++count)
    {
        std::vector<Sector> copy = base;
        for (size_t index = 0; index < count; ++index)
        {
            copy[writes[index].first] = writes[index].second;
        }
        const std::string held = MountCopy(type, copy, target).contents;
        INFO("after " << count << " of " << writes.size() << " writes");
        if (held == "<missing>")
        {
            REQUIRE(MountCopy(type, copy, source).contents == "new");
        }
        else
        {
            REQUIRE((held == "old" || held == "new"));
        }
        seen.insert(held);
    }
    return seen;
}

struct UnmountGuard
{
    UnmountGuard() = default;
    UnmountGuard(const UnmountGuard&) = delete;
    UnmountGuard& operator=(const UnmountGuard&) = delete;

    ~UnmountGuard()
    {
        FeatherOS::VFS::Unmount("/mnt");
    }
};

void RecordWrites(Recorded* writes, uint32_t start)
{
    on_write = [writes, start](uint64_t sector, const void* data)
    {
        Sector copy;
        std::memcpy(copy.data(), data, copy.size());
        writes->emplace_back(sector - start, copy);
    };
}

} // namespace

TEST_CASE("a replacing rename on ext2 is one core call: the target is old or new after every write")
{
    using FeatherOS::VFS::MountResult;
    if (!AttachExt2Image())
    {
        SKIP("no ext2 image from mke2fs");
    }
    const uint32_t start = DiskSectorCount;
    const UnmountGuard unmounter;
    REQUIRE(FeatherOS::VFS::MountBlockDevice());
    REQUIRE(FeatherOS::VFS::Mount("ext2", "vda2", "/mnt") == MountResult::Done);
    WriteAndClose("/mnt/dst.txt", "old");
    WriteAndClose("/mnt/src.txt", "new");
    REQUIRE(FeatherOS::Files::SyncPeriodic() == 0);
    const std::vector<Sector> base = Copy(start);

    const WriteFailureGuard guard;
    Recorded writes;
    RecordWrites(&writes, start);
    REQUIRE(FeatherOS::Files::Rename("/mnt/src.txt", "/mnt/dst.txt", FeatherOS::Testing::Root()) ==
            0);
    REQUIRE(FeatherOS::Files::SyncPeriodic() == 0);
    on_write = nullptr;
    REQUIRE(writes.size() > 1);

    const std::set<std::string> seen =
        TargetsAfterPrefixes(FeatherDisk::Ext::Ext2Type(), base, writes, "src.txt", "dst.txt");
    REQUIRE(seen == std::set<std::string>{"old", "new"});
}

TEST_CASE("a replacing rename on ext4 is one core call: the target is old or new after every write")
{
    const UnmountGuard unmounter;
    uint32_t start = 0;
    if (!MountExt4AtMnt(&start))
    {
        SKIP("no ext images from mke2fs");
    }
    WriteAndClose("/mnt/dst.txt", "old");
    WriteAndClose("/mnt/src.txt", "new");
    REQUIRE(FeatherOS::Files::SyncPeriodic() == 0);
    const std::vector<Sector> base = Copy(start);

    const WriteFailureGuard guard;
    Recorded writes;
    RecordWrites(&writes, start);
    REQUIRE(FeatherOS::Files::Rename("/mnt/src.txt", "/mnt/dst.txt", FeatherOS::Testing::Root()) ==
            0);
    REQUIRE(FeatherOS::Files::SyncPeriodic() == 0);
    on_write = nullptr;
    REQUIRE(writes.size() > 1);

    const std::set<std::string> seen =
        TargetsAfterPrefixes(FeatherDisk::Ext::Ext4Type(), base, writes, "src.txt", "dst.txt");
    REQUIRE(seen == std::set<std::string>{"old", "new"});
}

TEST_CASE("FAT16's replacing rename leaves the target old or new after every write")
{
    MakeFat16Disk("contents");
    REQUIRE(FeatherOS::VFS::MountBlockDevice());
    WriteAndClose("/dst.txt", "old");
    WriteAndClose("/src.txt", "new");
    const std::vector<Sector> base = Copy(PartitionStart);

    const WriteFailureGuard guard;
    Recorded writes;
    RecordWrites(&writes, PartitionStart);
    REQUIRE(FeatherOS::Files::Rename("/src.txt", "/dst.txt", FeatherOS::Testing::Root()) == 0);
    on_write = nullptr;
    REQUIRE(writes.size() > 1);

    const std::set<std::string> seen =
        TargetsAfterPrefixes(FeatherDisk::Fat::Fat16Type(), base, writes, "src.txt", "dst.txt");
    REQUIRE(seen == std::set<std::string>{"old", "new"});
}

TEST_CASE(
    "rename onto an existing name follows one set of rules on ext2, ext3, ext4, FAT16 and tmpfs")
{
    using FeatherOS::VFS::MountResult;
    const UnmountGuard unmounter;
    uint32_t ext4_start = 0;
    if (!MountExt4AtMnt(&ext4_start))
    {
        SKIP("no ext images from mke2fs");
    }
    SECTION("ext4")
    {
        CheckReplacementRules("/mnt/r", true, true);
        CheckNoReplaceRules("/mnt/n", "/tmp", true, true, false);
    }
    SECTION("ext3")
    {
        REQUIRE(FeatherOS::VFS::Unmount("/mnt") == MountResult::Done);
        REQUIRE(FeatherOS::VFS::Mount("ext3", "vda3", "/mnt") == MountResult::Done);
        CheckReplacementRules("/mnt/r", true, true);
        CheckNoReplaceRules("/mnt/n", "/tmp", true, true, false);
    }
    SECTION("ext2")
    {
        REQUIRE(FeatherOS::VFS::Unmount("/mnt") == MountResult::Done);
        REQUIRE(FeatherOS::VFS::Mount("ext2", "vda2", "/mnt") == MountResult::Done);
        CheckReplacementRules("/mnt/r", true, true);
        CheckNoReplaceRules("/mnt/n", "/tmp", true, true, false);
        WriteAndClose("/mnt/r/old", "old");
        WriteAndClose("/mnt/r/new", "new");
        const WriteFailureGuard guard;
        writes_fail = true;
        REQUIRE(FeatherOS::Files::Rename("/mnt/r/new", "/mnt/r/old", FeatherOS::Testing::Root()) ==
                FeatherOS::User::SyscallErrorInputOutput);
        writes_fail = false;
    }
    SECTION("FAT16")
    {
        CheckReplacementRules("/r", false, false);
        CheckNoReplaceRules("/n", "/tmp", false, false, true);
    }
    SECTION("tmpfs")
    {
        FeatherOS::Tmpfs::Reset();
        CheckReplacementRules("/tmp/r", true, false);
        CheckNoReplaceRules("/tmp/n", "/mnt", true, false, false);
    }
}

namespace
{

struct SameKindVolumes
{
    uint32_t first_start;
    uint32_t first_end;
    uint32_t second_start;
    uint32_t second_end;
};

// FAT16 as vda1 and two copies of one ext image as vda3 and vda4.
bool AttachSameKindVolumes(const char* image, SameKindVolumes* volumes)
{
    MakeFat16Disk("fat contents");
    volumes->first_start = static_cast<uint32_t>(disk.size());
    if (!AppendExtImage(image, 2))
    {
        return false;
    }
    volumes->first_end = static_cast<uint32_t>(disk.size());
    volumes->second_start = volumes->first_end;
    if (!AppendExtImage(image, 3))
    {
        return false;
    }
    volumes->second_end = static_cast<uint32_t>(disk.size());
    return true;
}

std::vector<Sector> CopyRange(uint32_t start, uint32_t end)
{
    return {disk.begin() + start, disk.begin() + end};
}

void MountBoth(const char* kind)
{
    using FeatherOS::VFS::MountResult;
    REQUIRE(FeatherOS::VFS::MountBlockDevice());
    REQUIRE(MountSource("/") == "vda1 fat16 rw");
    REQUIRE(FeatherOS::VFS::Mount(kind, "vda3", "/a") == MountResult::Done);
    REQUIRE(FeatherOS::VFS::Mount(kind, "vda4", "/b") == MountResult::Done);
}

void CheckTwoVolumes(const char* kind, const SameKindVolumes& volumes)
{
    using FeatherOS::VFS::MountResult;
    namespace Files = FeatherOS::Files;
    namespace User = FeatherOS::User;
    MountBoth(kind);
    REQUIRE(MountSource("/a") == std::string("vda3 ") + kind + " rw");
    REQUIRE(MountSource("/b") == std::string("vda4 ") + kind + " rw");

    WriteAndClose("/a/own.txt", "from a\n");
    WriteAndClose("/b/own.txt", "from b\n");
    REQUIRE(ReadWhole("/a/own.txt") == "from a\n");
    REQUIRE(ReadWhole("/b/own.txt") == "from b\n");
    User::FileStatus first{};
    User::FileStatus second{};
    REQUIRE(Files::Stat("/a/hello.txt", &first, FeatherOS::Testing::Root()) == 0);
    REQUIRE(Files::Stat("/b/hello.txt", &second, FeatherOS::Testing::Root()) == 0);
    REQUIRE(first.device != second.device);
    REQUIRE(first.node == second.node);

    REQUIRE(Files::SyncAll() == 0);
    const WriteFailureGuard guard;
    std::vector<uint64_t> writes;
    on_write = [&writes](uint64_t sector, const void*) { writes.push_back(sector); };
    WriteAndClose("/a/x.txt", "x\n");
    REQUIRE(Files::SyncAll() == 0);
    REQUIRE_FALSE(writes.empty());
    for (const uint64_t sector : writes)
    {
        REQUIRE(sector >= volumes.first_start);
        REQUIRE(sector < volumes.first_end);
    }
    writes.clear();
    WriteAndClose("/b/y.txt", "y\n");
    REQUIRE(Files::SyncAll() == 0);
    REQUIRE_FALSE(writes.empty());
    for (const uint64_t sector : writes)
    {
        REQUIRE(sector >= volumes.second_start);
        REQUIRE(sector < volumes.second_end);
    }
    on_write = nullptr;

    REQUIRE(FeatherOS::VFS::Mount(kind, "vda3", "/c") == MountResult::Busy);
    REQUIRE(FeatherOS::VFS::Mount(kind, "vda4", "/c") == MountResult::Busy);
    REQUIRE(FeatherOS::VFS::Mount("fat16", "vda3", "/c") == MountResult::NotFound);
    REQUIRE(FeatherOS::VFS::Mount(kind, "vda1", "/c") == MountResult::NotFound);
    REQUIRE(FeatherOS::VFS::Unmount("/a") == MountResult::Done);
    REQUIRE(FeatherOS::VFS::Unmount("/b") == MountResult::Done);
}

} // namespace

TEST_CASE("two ext2 volumes mount at once and keep their own files and writes")
{
    SameKindVolumes volumes{};
    if (!AttachSameKindVolumes(FEATHEROS_EXT2_TEST_IMAGE, &volumes))
    {
        SKIP("no ext2 image from mke2fs");
    }
    CheckTwoVolumes("ext2", volumes);
}

TEST_CASE("two ext3 volumes mount at once and keep their own files and writes")
{
    SameKindVolumes volumes{};
    if (!AttachSameKindVolumes(FEATHEROS_EXT3_TEST_IMAGE, &volumes))
    {
        SKIP("no ext3 image from mke2fs");
    }
    CheckTwoVolumes("ext3", volumes);
}

TEST_CASE("two ext4 volumes mount at once and keep their own files and writes")
{
    SameKindVolumes volumes{};
    if (!AttachSameKindVolumes(FEATHEROS_EXT4_TEST_IMAGE, &volumes))
    {
        SKIP("no ext4 image from mke2fs");
    }
    CheckTwoVolumes("ext4", volumes);
}

TEST_CASE("two ext4 volumes keep their own journals")
{
    using FeatherOS::VFS::MountResult;
    SameKindVolumes volumes{};
    if (!AttachSameKindVolumes(FEATHEROS_EXT4_TEST_IMAGE, &volumes))
    {
        SKIP("no ext4 image from mke2fs");
    }
    MountBoth("ext4");
    WriteAndClose("/a/p.txt", "a\n");
    WriteAndClose("/b/p.txt", "b\n");
    REQUIRE(NeedsRecovery(volumes.first_start));
    REQUIRE(NeedsRecovery(volumes.second_start));

    const std::vector<Sector> a_before = CopyRange(volumes.first_start, volumes.first_end);
    const std::vector<Sector> b_before = CopyRange(volumes.second_start, volumes.second_end);
    REQUIRE(FeatherOS::Files::SyncPeriodic() == 0);
    REQUIRE(MountCopy(FeatherDisk::Ext::Ext4Type(), a_before, "p.txt").contents == "<missing>");
    REQUIRE(MountCopy(FeatherDisk::Ext::Ext4Type(), b_before, "p.txt").contents == "<missing>");
    REQUIRE(MountCopy(FeatherDisk::Ext::Ext4Type(),
                      CopyRange(volumes.first_start, volumes.first_end), "p.txt")
                .contents == "a\n");
    REQUIRE(MountCopy(FeatherDisk::Ext::Ext4Type(),
                      CopyRange(volumes.second_start, volumes.second_end), "p.txt")
                .contents == "b\n");

    REQUIRE(FeatherOS::VFS::Unmount("/a") == MountResult::Done);
    REQUIRE_FALSE(NeedsRecovery(volumes.first_start));
    REQUIRE(NeedsRecovery(volumes.second_start));

    REQUIRE(FeatherOS::VFS::Mount("ext4", "vda3", "/a") == MountResult::Done);
    WriteAndClose("/a/q.txt", "q\n");
    REQUIRE(NeedsRecovery(volumes.first_start));
    REQUIRE(FeatherOS::VFS::DetachAll());
    REQUIRE_FALSE(NeedsRecovery(volumes.first_start));
    REQUIRE_FALSE(NeedsRecovery(volumes.second_start));
    REQUIRE(FeatherOS::VFS::Unmount("/a") == MountResult::Done);
    REQUIRE(FeatherOS::VFS::Unmount("/b") == MountResult::Done);
}

TEST_CASE("the same inode number on two volumes is two files")
{
    using FeatherOS::VFS::MountResult;
    namespace Files = FeatherOS::Files;
    namespace User = FeatherOS::User;
    SameKindVolumes volumes{};
    if (!AttachSameKindVolumes(FEATHEROS_EXT4_TEST_IMAGE, &volumes))
    {
        SKIP("no ext4 image from mke2fs");
    }
    MountBoth("ext4");
    User::FileStatus first{};
    User::FileStatus second{};
    REQUIRE(Files::Stat("/a/hello.txt", &first, FeatherOS::Testing::Root()) == 0);
    REQUIRE(Files::Stat("/b/hello.txt", &second, FeatherOS::Testing::Root()) == 0);
    REQUIRE(first.node == second.node);

    Files::Table table{};
    REQUIRE(Files::OpenConsole(&table, nullptr));
    const uint64_t writer =
        Files::Open(&table, "/a/hello.txt", OpenWrite, FeatherOS::Testing::Root());
    REQUIRE_FALSE(User::IsSyscallError(writer));
    REQUIRE(Files::Remove("/b/hello.txt", FeatherOS::Testing::Root()) == 0);
    REQUIRE(Files::Remove("/a/hello.txt", FeatherOS::Testing::Root()) == User::SyscallErrorBusy);
    REQUIRE(Files::Remount("/b", FeatherOS::Filesystem::MountMode::ReadOnly,
                           FeatherOS::Testing::Root()) == 0);
    REQUIRE(Files::Remount("/a", FeatherOS::Filesystem::MountMode::ReadOnly,
                           FeatherOS::Testing::Root()) == User::SyscallErrorBusy);
    Files::CloseAll(&table);
    REQUIRE(FeatherOS::VFS::Unmount("/a") == MountResult::Done);
    REQUIRE(FeatherOS::VFS::Unmount("/b") == MountResult::Done);
}

TEST_CASE("rename and link between two volumes give EXDEV and write nothing")
{
    using FeatherOS::VFS::MountResult;
    namespace Files = FeatherOS::Files;
    namespace User = FeatherOS::User;
    SameKindVolumes volumes{};
    if (!AttachSameKindVolumes(FEATHEROS_EXT4_TEST_IMAGE, &volumes))
    {
        SKIP("no ext4 image from mke2fs");
    }
    MountBoth("ext4");
    REQUIRE(Files::SyncAll() == 0);
    const WriteFailureGuard guard;
    uint32_t writes = 0;
    on_write = [&writes](uint64_t, const void*) { ++writes; };
    REQUIRE(Files::Rename("/a/hello.txt", "/b/moved.txt", FeatherOS::Testing::Root()) ==
            User::SyscallErrorCrossDevice);
    REQUIRE(Files::Link("/a/hello.txt", "/b/linked.txt", FeatherOS::Testing::Root()) ==
            User::SyscallErrorCrossDevice);
    REQUIRE(Files::SyncAll() == 0);
    REQUIRE(writes == 0);
    on_write = nullptr;
    REQUIRE(FeatherOS::VFS::Unmount("/a") == MountResult::Done);
    REQUIRE(FeatherOS::VFS::Unmount("/b") == MountResult::Done);
}

TEST_CASE("a volume whose writes fail turns read-only while its neighbour keeps writing")
{
    using FeatherOS::VFS::MountResult;
    namespace Files = FeatherOS::Files;
    namespace User = FeatherOS::User;
    SameKindVolumes volumes{};
    if (!AttachSameKindVolumes(FEATHEROS_EXT4_TEST_IMAGE, &volumes))
    {
        SKIP("no ext4 image from mke2fs");
    }
    MountBoth("ext4");

    REQUIRE(Files::Remount("/b", ReadOnly, FeatherOS::Testing::Root()) == 0);
    WriteAndClose("/a/early.txt", "early\n");
    REQUIRE(Files::SyncPeriodic() == 0);
    REQUIRE(MountCopy(FeatherDisk::Ext::Ext4Type(),
                      CopyRange(volumes.first_start, volumes.first_end), "early.txt")
                .contents == "early\n");
    REQUIRE(Files::Remount("/b", ReadWrite, FeatherOS::Testing::Root()) == 0);

    WriteAndClose("/a/p.txt", "a\n");
    WriteAndClose("/b/p.txt", "b\n");
    {
        const WriteFailureGuard guard;
        write_fails_at = [&volumes](uint64_t sector)
        { return sector >= volumes.second_start && sector < volumes.second_end; };
        REQUIRE(Files::SyncPeriodic() == User::SyscallErrorInputOutput);
        REQUIRE(MountSource("/b") == "vda4 ext4 ro");
        REQUIRE(MountSource("/a") == "vda3 ext4 rw");
        REQUIRE(CreateFile("/b/more.txt") == User::SyscallErrorReadOnly);
        REQUIRE(CreateFile("/a/more.txt") == 0);
        REQUIRE(Files::SyncPeriodic() == 0);
        const CoreView kept =
            MountCopy(FeatherDisk::Ext::Ext4Type(),
                      CopyRange(volumes.first_start, volumes.first_end), "more.txt");
        REQUIRE(kept.contents == "");
        REQUIRE(ReadWhole("/a/p.txt") == "a\n");
        REQUIRE(FeatherOS::VFS::Unmount("/a") == MountResult::Done);
        REQUIRE_FALSE(NeedsRecovery(volumes.first_start));
    }
    REQUIRE(FeatherOS::VFS::Unmount("/b") == MountResult::Done);
}

TEST_CASE("the root's own type mounts a second time on another volume")
{
    using FeatherOS::VFS::MountResult;
    SameKindVolumes volumes{};
    if (!AttachSameKindVolumes(FEATHEROS_EXT4_TEST_IMAGE, &volumes))
    {
        SKIP("no ext4 image from mke2fs");
    }
    bool honored = false;
    REQUIRE(FeatherOS::VFS::MountBlockDevice(3, &honored));
    REQUIRE(honored);
    REQUIRE(RootDescription() == "vda3 ext4 rw");
    REQUIRE(FeatherOS::VFS::Mount("ext4", "vda4", "/b") == MountResult::Done);
    REQUIRE(FeatherOS::VFS::Mount("ext4", "vda3", "/x") == MountResult::Busy);
    WriteAndClose("/r.txt", "root\n");
    WriteAndClose("/b/s.txt", "b\n");
    REQUIRE(NeedsRecovery(volumes.first_start));
    REQUIRE(NeedsRecovery(volumes.second_start));
    REQUIRE(FeatherOS::VFS::DetachAll());
    REQUIRE_FALSE(NeedsRecovery(volumes.first_start));
    REQUIRE_FALSE(NeedsRecovery(volumes.second_start));
    REQUIRE(FeatherOS::VFS::Unmount("/b") == MountResult::Done);
}

TEST_CASE("a rescan keeps a volume mounted elsewhere and registers the others as they are now")
{
    using FeatherOS::VFS::MountResult;
    namespace Drivers = FeatherOS::Filesystem::Drivers;
    uint32_t ext3_start = 0;
    uint32_t ext4_start = 0;
    if (!AttachJournalledVolumes(&ext3_start, &ext4_start))
    {
        SKIP("no ext images from mke2fs");
    }
    REQUIRE(FeatherOS::VFS::MountBlockDevice());
    REQUIRE(FeatherOS::VFS::Mount("ext3", "vda3", "/a") == MountResult::Done);
    FeatherOS::Filesystem::CoreDriver* const kept =
        Drivers::VolumeOf(FeatherOS::VFS::MountedAt("/a"));
    REQUIRE(kept == Drivers::Volume(3));
    WriteAndClose("/a/before.txt", "before\n");

    SwapPartitionEntries(1, 3);
    REQUIRE(FeatherOS::VFS::MountBlockDevice());
    REQUIRE(Drivers::VolumeOf(FeatherOS::VFS::MountedAt("/a")) == kept);
    REQUIRE(MountSource("/a") == "vda3 ext3 rw");
    WriteAndClose("/a/after.txt", "after\n");
    REQUIRE(ReadWhole("/a/before.txt") == "before\n");
    REQUIRE(ReadWhole("/a/after.txt") == "after\n");

    REQUIRE(FeatherOS::VFS::Mount("ext2", "vda2", "/m") == MountResult::NotFound);
    REQUIRE(FeatherOS::VFS::Mount("ext4", "vda4", "/m") == MountResult::NotFound);
    REQUIRE(FeatherOS::VFS::Mount("ext4", "vda2", "/m") == MountResult::Done);
    REQUIRE(MountSource("/m") == "vda2 ext4 rw");
    REQUIRE(FeatherOS::VFS::Unmount("/m") == MountResult::Done);
    REQUIRE(FeatherOS::VFS::Mount("ext2", "vda4", "/m") == MountResult::Done);
    REQUIRE(MountSource("/m") == "vda4 ext2 rw");
    REQUIRE(FeatherOS::VFS::Unmount("/m") == MountResult::Done);

    std::memset(disk[0].data() + 446 + 16 * 3, 0, 16);
    REQUIRE(FeatherOS::VFS::MountBlockDevice());
    REQUIRE(FeatherOS::VFS::Mount("ext2", "vda4", "/m") == MountResult::UnknownType);
    REQUIRE(Drivers::Volume(4)->PartitionNumber() == 0);
    REQUIRE(Drivers::Volume(4)->TypeName() == nullptr);
    REQUIRE(Drivers::Volume(2)->TypeName() == std::string("ext4"));
    REQUIRE(FeatherOS::VFS::Unmount("/a") == MountResult::Done);
}

namespace
{

bool ClosesOnDetach(const char* kind, const char* source)
{
    using FeatherOS::VFS::MountResult;
    REQUIRE(FeatherOS::VFS::Mount(kind, source, "/m") == MountResult::Done);
    FeatherOS::Filesystem::CoreDriver* const driver =
        FeatherOS::Filesystem::Drivers::VolumeOf(FeatherOS::VFS::MountedAt("/m"));
    REQUIRE(driver != nullptr);
    REQUIRE(driver->SyncsInBackground());
    REQUIRE(driver->Detach());
    const bool closed = !driver->SyncsInBackground();
    REQUIRE(FeatherOS::VFS::Unmount("/m") == MountResult::Done);
    return closed;
}

} // namespace

TEST_CASE("a volume's options follow its kind also after its slot changes kind")
{
    namespace Drivers = FeatherOS::Filesystem::Drivers;
    uint32_t ext3_start = 0;
    uint32_t ext4_start = 0;
    if (!AttachJournalledVolumes(&ext3_start, &ext4_start))
    {
        SKIP("no ext images from mke2fs");
    }
    REQUIRE(FeatherOS::VFS::MountBlockDevice());
    REQUIRE_FALSE(Drivers::VolumeOf(FeatherOS::VFS::MountedAt("/"))->SyncsInBackground());
    REQUIRE_FALSE(ClosesOnDetach("ext2", "vda2"));
    REQUIRE(ClosesOnDetach("ext3", "vda3"));
    REQUIRE(ClosesOnDetach("ext4", "vda4"));

    SwapPartitionEntries(1, 2);
    REQUIRE(FeatherOS::VFS::MountBlockDevice());
    REQUIRE(ClosesOnDetach("ext3", "vda2"));
    REQUIRE_FALSE(ClosesOnDetach("ext2", "vda3"));
}

#endif

TEST_CASE("sixteen partitions are volumes and vda17 does not exist")
{
    using FeatherOS::VFS::MountResult;
    MakeFat16Disk("contents");
    ConvertToGpt(17);
    REQUIRE(FeatherOS::VFS::MountBlockDevice());
    REQUIRE(MountSource("/") == "vda1 fat16 rw");
    const auto source = [](size_t number) { return "vda" + std::to_string(number); };
    const auto point = [](size_t number) { return "/p" + std::to_string(number); };
    for (size_t number = 2; number <= 11; ++number)
    {
        REQUIRE(FeatherOS::VFS::Mount("fat16", source(number).c_str(), point(number).c_str()) ==
                MountResult::Done);
        REQUIRE(MountSource(point(number)) == source(number) + " fat16 rw");
    }
    REQUIRE(FeatherOS::VFS::Mount("fat16", "vda12", "/p12") == MountResult::Full);
    REQUIRE(FeatherOS::VFS::Unmount("/p11") == MountResult::Done);
    REQUIRE(FeatherOS::VFS::Mount("fat16", "vda16", "/p16") == MountResult::Done);
    REQUIRE(MountSource("/p16") == "vda16 fat16 rw");
    REQUIRE(FeatherOS::VFS::Unmount("/p16") == MountResult::Done);
    REQUIRE(FeatherOS::VFS::Mount("fat16", "vda17", "/p17") == MountResult::NotFound);
    for (size_t number = 2; number <= 10; ++number)
    {
        REQUIRE(FeatherOS::VFS::Unmount(point(number).c_str()) == MountResult::Done);
    }
}

TEST_CASE("core errors become Linux's errno codes")
{
    namespace User = FeatherOS::User;
    using FeatherDisk::Error;
    using FeatherOS::Filesystem::SyscallError;
    const std::vector<std::pair<Error, uint64_t>> expected = {
        {Error::Io, User::SyscallErrorInputOutput},
        {Error::Corrupt, User::SyscallErrorInputOutput},
        {Error::NotFound, User::SyscallErrorNotFound},
        {Error::Exists, User::SyscallErrorExists},
        {Error::NotDirectory, User::SyscallErrorNotDirectory},
        {Error::IsDirectory, User::SyscallErrorIsDirectory},
        {Error::NotEmpty, User::SyscallErrorNotEmpty},
        {Error::NoSpace, User::SyscallErrorNoSpace},
        {Error::ReadOnly, User::SyscallErrorReadOnly},
        {Error::InvalidArgument, User::SyscallErrorInvalidArgument},
        {Error::NameTooLong, User::SyscallErrorNameTooLong},
        {Error::FileTooLarge, User::SyscallErrorFileTooLarge},
        {Error::TooManyLinks, User::SyscallErrorTooManyLinks},
        {Error::Busy, User::SyscallErrorBusy},
        {Error::NotPermitted, User::SyscallErrorNotPermitted},
        {Error::OutOfMemory, User::SyscallErrorNoMemory},
        {Error::Unsupported, User::SyscallErrorOperationNotSupported},
    };
    REQUIRE(expected.size() == static_cast<size_t>(Error::Unsupported) + 1);
    for (const auto& [error, code] : expected)
    {
        CAPTURE(static_cast<int>(error));
        REQUIRE(SyscallError(error) == code);
    }
}

TEST_CASE("FAT16 creates nested directories and files inside them")
{
    MakeFat16Disk("contents");
    REQUIRE(FeatherOS::VFS::MountBlockDevice());
    REQUIRE(FeatherOS::VFS::MakeDirectory("/docs"));
    REQUIRE(FeatherOS::VFS::MakeDirectory("/DOCS/old"));
    REQUIRE_FALSE(FeatherOS::VFS::MakeDirectory("/docs"));
    REQUIRE_FALSE(FeatherOS::VFS::MakeDirectory("/missing/sub"));
    WriteWhole("/docs/notes.txt", Pattern(700));
    WriteWhole("/docs/old/a.txt", "deep");

    REQUIRE(ListDiskRoot() == std::vector<std::string>{"BLOCK.TXT", "docs/"});
    REQUIRE(ListDirectory("/docs") == std::vector<std::string>{"old/", "notes.txt"});
    REQUIRE(ListDirectory("/docs/old/") == std::vector<std::string>{"a.txt"});
    REQUIRE(ReadWhole("/docs/notes.txt") == Pattern(700));
    REQUIRE(ReadWhole("/docs/old/../old/./a.txt") == "deep");
    REQUIRE(ReadWhole("/docs/old/../../BLOCK.TXT") == "contents");
    REQUIRE(ReadWhole("/../BLOCK.TXT") == "contents");

    // A directory is not a file, and a file is not a directory.
    FeatherOS::VFS::FileHandle file{};
    REQUIRE_FALSE(FeatherOS::VFS::Open("/docs", &file));
    REQUIRE_FALSE(FeatherOS::VFS::Remove("/docs"));
    REQUIRE_FALSE(FeatherOS::VFS::Open("/BLOCK.TXT/x", &file));
    REQUIRE_FALSE(FeatherOS::VFS::RemoveDirectory("/BLOCK.TXT"));
}

TEST_CASE("FAT16 grows a subdirectory past its first cluster")
{
    MakeFat16Disk("contents");
    REQUIRE(FeatherOS::VFS::MountBlockDevice());
    REQUIRE(FeatherOS::VFS::MakeDirectory("/many"));
    const uint64_t free_before = FreeDiskBlocks();
    // One-sector clusters hold 16 entries, and "." and ".." take two of them.
    std::vector<std::string> expected;
    for (int index = 0; index < 40; ++index)
    {
        const std::string name = "F" + std::to_string(index) + ".TXT";
        FeatherOS::VFS::FileHandle file{};
        REQUIRE(FeatherOS::VFS::Create(("/many/" + name).c_str(), &file));
        expected.push_back(name);
    }
    REQUIRE(FreeDiskBlocks() == free_before - 2);
    REQUIRE(ListDirectory("/many") == expected);
    REQUIRE(ReadWhole("/many/F39.TXT").empty());
}

TEST_CASE("FAT16 removes only empty directories and frees their clusters")
{
    MakeFat16Disk("contents");
    REQUIRE(FeatherOS::VFS::MountBlockDevice());
    const uint64_t free_before = FreeDiskBlocks();
    REQUIRE(FeatherOS::VFS::MakeDirectory("/scratch"));
    WriteWhole("/scratch/x.txt", "x");
    REQUIRE_FALSE(FeatherOS::VFS::RemoveDirectory("/scratch"));
    REQUIRE(FeatherOS::VFS::Remove("/scratch/x.txt"));
    REQUIRE(FeatherOS::VFS::RemoveDirectory("/scratch"));
    REQUIRE(FreeDiskBlocks() == free_before);
    REQUIRE(ListDiskRoot() == std::vector<std::string>{"BLOCK.TXT"});
    REQUIRE_FALSE(FeatherOS::VFS::RemoveDirectory("/scratch"));
    REQUIRE_FALSE(FeatherOS::VFS::RemoveDirectory("/"));
}

TEST_CASE("FAT16 renames files and directories, keeping their data")
{
    MakeFat16Disk("contents");
    REQUIRE(FeatherOS::VFS::MountBlockDevice());
    WriteWhole("/a.txt", Pattern(700));
    WriteWhole("/c.txt", "c");
    REQUIRE(FeatherOS::VFS::MakeDirectory("/docs"));
    REQUIRE(FeatherOS::VFS::MakeDirectory("/docs/old"));
    WriteWhole("/docs/old/x.txt", "deep");
    const uint64_t free_before = FreeDiskBlocks();

    REQUIRE(FeatherOS::VFS::Rename("/a.txt", "/b.txt"));
    REQUIRE(FeatherOS::VFS::Rename("/b.txt", "/A much longer name.txt"));
    REQUIRE(FeatherOS::VFS::Rename("/a much longer NAME.txt", "/a MUCH longer name.txt"));
    REQUIRE(FeatherOS::VFS::Rename("/c.txt", "/C.TXT"));
    REQUIRE(ReadWhole("/a MUCH longer name.txt") == Pattern(700));
    REQUIRE(Sorted(ListDiskRoot()) ==
            std::vector<std::string>{"BLOCK.TXT", "C.TXT", "a MUCH longer name.txt", "docs/"});

    // A moved directory's ".." follows it.
    REQUIRE(FeatherOS::VFS::Rename("/docs/old", "/old"));
    REQUIRE(ReadWhole("/old/../BLOCK.TXT") == "contents");
    REQUIRE(FeatherOS::VFS::Rename("/old", "/docs/archive"));
    REQUIRE(ReadWhole("/docs/archive/x.txt") == "deep");
    REQUIRE(ReadWhole("/docs/archive/../../BLOCK.TXT") == "contents");
    REQUIRE(ListDirectory("/docs") == std::vector<std::string>{"archive/"});
    REQUIRE(FreeDiskBlocks() == free_before);

    REQUIRE_FALSE(FeatherOS::VFS::Rename("/docs", "/docs/archive/inner"));
    REQUIRE_FALSE(FeatherOS::VFS::Rename("/docs", "/DOCS/inner"));
    REQUIRE_FALSE(FeatherOS::VFS::Rename("/C.TXT", "/missing/c.txt"));
    REQUIRE_FALSE(FeatherOS::VFS::Rename("/C.TXT", "/bad:name"));
    REQUIRE_FALSE(FeatherOS::VFS::Rename("/gone", "/here"));
    REQUIRE_FALSE(FeatherOS::VFS::Rename("/docs/..", "/up"));
    REQUIRE(ReadWhole("/C.TXT") == "c");
    REQUIRE(FeatherOS::VFS::Rename("/C.TXT", "/BLOCK.TXT"));
    REQUIRE(ReadWhole("/BLOCK.TXT") == "c");
}

TEST_CASE(
    "rename replaces files and empty directories, and refuses open files and other filesystems")
{
    MakeFat16Disk("contents");
    REQUIRE(FeatherOS::VFS::MountBlockDevice());
    FeatherOS::Files::Table table{};
    FeatherOS::Files::OpenConsole(&table, nullptr);
    WriteWhole("/new.txt", "new");
    REQUIRE(FeatherOS::Files::MakeDirectory("/docs", FeatherOS::Testing::Root()) == 0);
    REQUIRE(FeatherOS::Files::MakeDirectory("/other", FeatherOS::Testing::Root()) == 0);

    REQUIRE(FeatherOS::Files::Rename("/new.txt", "/BLOCK.TXT", FeatherOS::Testing::Root()) == 0);
    REQUIRE(ReadWhole("/BLOCK.TXT") == "new");
    REQUIRE(FeatherOS::Files::Rename("/BLOCK.TXT", "/BLOCK.TXT", FeatherOS::Testing::Root()) == 0);
    REQUIRE(FeatherOS::Files::Rename("/BLOCK.TXT", "/block.txt", FeatherOS::Testing::Root()) == 0);
    REQUIRE(Sorted(ListDiskRoot()) == std::vector<std::string>{"block.txt", "docs/", "other/"});

    REQUIRE(FeatherOS::Files::Rename("/gone", "/here", FeatherOS::Testing::Root()) ==
            FeatherOS::User::SyscallErrorNotFound);
    REQUIRE(FeatherOS::Files::Rename("/block.txt", "/tmp/block.txt", FeatherOS::Testing::Root()) ==
            FeatherOS::User::SyscallErrorCrossDevice);
    REQUIRE(
        FeatherOS::Files::Rename("/block.txt", "/system/block.txt", FeatherOS::Testing::Root()) ==
        FeatherOS::User::SyscallErrorReadOnly);
    REQUIRE(FeatherOS::Files::Rename("/tmp", "/temporary", FeatherOS::Testing::Root()) ==
            FeatherOS::User::SyscallErrorBusy);
    REQUIRE(FeatherOS::Files::Rename("/docs", "/docs/sub", FeatherOS::Testing::Root()) ==
            FeatherOS::User::SyscallErrorInvalidArgument);
    REQUIRE(FeatherOS::Files::Rename("/docs", "/block.txt", FeatherOS::Testing::Root()) ==
            FeatherOS::User::SyscallErrorNotDirectory);
    REQUIRE(FeatherOS::Files::Rename("/block.txt", "/docs", FeatherOS::Testing::Root()) ==
            FeatherOS::User::SyscallErrorIsDirectory);
    REQUIRE(FeatherOS::Files::Rename("/docs", "/other", FeatherOS::Testing::Root()) == 0);
    REQUIRE(Sorted(ListDiskRoot()) == std::vector<std::string>{"block.txt", "other/"});
    REQUIRE(FeatherOS::Files::MakeDirectory("/docs", FeatherOS::Testing::Root()) == 0);
    REQUIRE(
        FeatherOS::Files::Rename("/block.txt", "/missing/block.txt", FeatherOS::Testing::Root()) ==
        FeatherOS::User::SyscallErrorNotFound);

    const uint64_t reader =
        FeatherOS::Files::Open(&table, "/block.txt", OpenRead, FeatherOS::Testing::Root());
    REQUIRE(FeatherOS::Files::Rename("/block.txt", "/docs/block.txt", FeatherOS::Testing::Root()) ==
            FeatherOS::User::SyscallErrorBusy);
    REQUIRE(FeatherOS::Files::Close(&table, reader) == 0);
    REQUIRE(FeatherOS::Files::Rename("/block.txt", "/docs/block.txt", FeatherOS::Testing::Root()) ==
            0);
    REQUIRE(FeatherOS::Files::Rename("/docs", "/other/docs", FeatherOS::Testing::Root()) == 0);
    REQUIRE(ReadWhole("/other/docs/block.txt") == "new");
}

TEST_CASE("open-file sharing rules tell apart files with the same slot in different directories")
{
    MakeFat16Disk("contents");
    REQUIRE(FeatherOS::VFS::MountBlockDevice());
    REQUIRE(FeatherOS::VFS::MakeDirectory("/a"));
    REQUIRE(FeatherOS::VFS::MakeDirectory("/b"));
    WriteWhole("/a/same.txt", "a");
    WriteWhole("/b/same.txt", "b");
    FeatherOS::Files::Table table{};
    FeatherOS::Files::OpenConsole(&table, nullptr);
    const uint64_t first =
        FeatherOS::Files::Open(&table, "/a/same.txt", OpenWrite, FeatherOS::Testing::Root());
    const uint64_t second =
        FeatherOS::Files::Open(&table, "/b/same.txt", OpenWrite, FeatherOS::Testing::Root());
    REQUIRE_FALSE(FeatherOS::User::IsSyscallError(first));
    REQUIRE_FALSE(FeatherOS::User::IsSyscallError(second));
    REQUIRE(FeatherOS::Files::RemoveDirectory("/a", FeatherOS::Testing::Root()) ==
            FeatherOS::User::SyscallErrorNotEmpty);
    FeatherOS::Files::CloseAll(&table);
    FeatherOS::User::DirectoryEntry entry{};
    REQUIRE(FeatherOS::Files::ReadDirectory("/", 6, &entry, FeatherOS::Testing::Root()) == 0);
    REQUIRE(std::string(entry.name) == "a");
    REQUIRE(entry.type == FeatherOS::User::ModeDirectory >> FeatherOS::User::EntryTypeShift);
}

TEST_CASE("FAT16 stores long names with numbered short aliases")
{
    MakeFat16Disk("contents");
    REQUIRE(FeatherOS::VFS::MountBlockDevice());
    WriteWhole("/My Notes.txt", "first");
    WriteWhole("/My Notes2.txt", "second");
    const uint8_t* root = disk[RootDirectorySector].data();
    // Slot 1 holds the long-name entry and slot 2 the short alias.
    REQUIRE(root[32 + 11] == 0x0F);
    REQUIRE(root[32] == 0x41);
    REQUIRE(std::memcmp(root + 64, "MYNOTE~1TXT", 11) == 0);
    REQUIRE(std::memcmp(root + 128, "MYNOTE~2TXT", 11) == 0);

    REQUIRE(ListDiskRoot() ==
            std::vector<std::string>{"BLOCK.TXT", "My Notes.txt", "My Notes2.txt"});
    REQUIRE(ReadWhole("/my notes.txt") == "first");
    REQUIRE(ReadWhole("/MYNOTE~1.TXT") == "first");
    REQUIRE(ReadWhole("/MY NOTES2.TXT") == "second");
    FeatherOS::VFS::FileHandle file{};
    REQUIRE_FALSE(FeatherOS::VFS::Create("/mynote~1.txt", &file));
    REQUIRE_FALSE(FeatherOS::VFS::Create("/MY NOTES.TXT", &file));
}

TEST_CASE("FAT16 keeps lower-case 8.3 names as short entries")
{
    MakeFat16Disk("contents");
    REQUIRE(FeatherOS::VFS::MountBlockDevice());
    WriteWhole("/readme.md", "text");
    const uint8_t* root = disk[RootDirectorySector].data();
    REQUIRE(std::memcmp(root + 32, "README  MD ", 11) == 0);
    REQUIRE(root[32 + 12] == 0x18);
    REQUIRE(ListDiskRoot() == std::vector<std::string>{"BLOCK.TXT", "readme.md"});
    REQUIRE(ReadWhole("/README.MD") == "text");
}

TEST_CASE("FAT16 removes a long-named file's name entries")
{
    MakeFat16Disk("contents");
    REQUIRE(FeatherOS::VFS::MountBlockDevice());
    WriteWhole("/a much longer file name.text", "x");
    REQUIRE(FeatherOS::VFS::Remove("/A MUCH LONGER FILE NAME.TEXT"));
    const uint8_t* root = disk[RootDirectorySector].data();
    for (uint32_t slot = 1; slot <= 4; ++slot)
    {
        REQUIRE(root[slot * 32] == 0xE5);
    }
    REQUIRE(ListDiskRoot() == std::vector<std::string>{"BLOCK.TXT"});
    WriteWhole("/another long name.txt", "y");
    REQUIRE(ListDiskRoot() == std::vector<std::string>{"BLOCK.TXT", "another long name.txt"});
}

TEST_CASE("FAT16 long-named directories grow to fit a name's entries")
{
    MakeFat16Disk("contents");
    REQUIRE(FeatherOS::VFS::MountBlockDevice());
    REQUIRE(FeatherOS::VFS::MakeDirectory("/My Documents"));
    // "." and ".." plus ten short files leave four free slots in the first cluster, one too few
    // for a name needing four long-name entries and its short entry.
    for (int index = 0; index < 10; ++index)
    {
        WriteWhole(("/my documents/f" + std::to_string(index)).c_str(), "");
    }
    const std::string long_name = "a name that needs four long entries.txt";
    WriteWhole(("/My Documents/" + long_name).c_str(), "deep");
    REQUIRE(ReadWhole(("/my documents/" + long_name).c_str()) == "deep");
    REQUIRE(ListDirectory("/My Documents").back() == long_name);
    REQUIRE(ListDiskRoot() == std::vector<std::string>{"BLOCK.TXT", "My Documents/"});
    REQUIRE_FALSE(FeatherOS::VFS::RemoveDirectory("/my documents"));
}

TEST_CASE("the VFS root is the disk, with the initramfs and virtual filesystems mounted in it")
{
    MakeFat16Disk("contents");
    REQUIRE(FeatherOS::VFS::MountBlockDevice());
    const std::vector<uint8_t> archive = MakeTarArchive("system/hello.txt", "archive");
    REQUIRE(FeatherOS::Initramfs::Mount(archive.data(), archive.size()));
    REQUIRE(FeatherOS::VFS::IsDirectory("/"));
    REQUIRE(ListDirectory("/") ==
            std::vector<std::string>{"system/", "etc/", "dev/", "proc/", "tmp/", "BLOCK.TXT"});
    REQUIRE(ListDirectory("/system") == std::vector<std::string>{"hello.txt"});
    REQUIRE(ReadWhole("/system/hello.txt") == "archive");
    FeatherOS::Files::Table table{};
    FeatherOS::Files::OpenConsole(&table, nullptr);
    REQUIRE(FeatherOS::Files::CheckDirectory("/", FeatherOS::Testing::Root()) == 0);
    REQUIRE(FeatherOS::Files::CheckDirectory("/system", FeatherOS::Testing::Root()) == 0);
    REQUIRE(FeatherOS::Files::CheckDirectory("/system/hello.txt", FeatherOS::Testing::Root()) ==
            FeatherOS::User::SyscallErrorNotDirectory);
    REQUIRE(FeatherOS::Files::CheckDirectory("/system/missing", FeatherOS::Testing::Root()) ==
            FeatherOS::User::SyscallErrorNotFound);
    REQUIRE(FeatherOS::Files::Open(&table, "/system/hello.txt", OpenWrite,
                                   FeatherOS::Testing::Root()) ==
            FeatherOS::User::SyscallErrorReadOnly);
}

TEST_CASE("file syscalls report why a change failed")
{
    MakeFat16Disk("contents");
    REQUIRE(FeatherOS::VFS::MountBlockDevice());
    const std::vector<uint8_t> archive = MakeTarArchive("system/hello.txt", "archive");
    REQUIRE(FeatherOS::Initramfs::Mount(archive.data(), archive.size()));
    FeatherOS::Files::Table table{};
    FeatherOS::Files::OpenConsole(&table, nullptr);
    REQUIRE(FeatherOS::Files::MakeDirectory("/docs", FeatherOS::Testing::Root()) == 0);
    REQUIRE(FeatherOS::Files::MakeDirectory("/docs", FeatherOS::Testing::Root()) ==
            FeatherOS::User::SyscallErrorExists);
    REQUIRE(FeatherOS::Files::MakeDirectory("/BLOCK.TXT", FeatherOS::Testing::Root()) ==
            FeatherOS::User::SyscallErrorExists);
    REQUIRE(FeatherOS::Files::MakeDirectory("/missing/docs", FeatherOS::Testing::Root()) ==
            FeatherOS::User::SyscallErrorNotFound);
    REQUIRE(FeatherOS::Files::MakeDirectory("/system/docs", FeatherOS::Testing::Root()) ==
            FeatherOS::User::SyscallErrorReadOnly);
    REQUIRE(FeatherOS::Files::Open(&table, "/missing/new.txt", OpenWrite | OpenCreate,
                                   FeatherOS::Testing::Root()) ==
            FeatherOS::User::SyscallErrorNotFound);
    REQUIRE(FeatherOS::Files::Open(&table, "/system/new.txt", OpenWrite | OpenCreate,
                                   FeatherOS::Testing::Root()) ==
            FeatherOS::User::SyscallErrorReadOnly);
    REQUIRE(FeatherOS::Files::Open(&table, "/docs", OpenRead, FeatherOS::Testing::Root()) ==
            FeatherOS::User::SyscallErrorIsDirectory);
    REQUIRE(FeatherOS::Files::Remove("/docs", FeatherOS::Testing::Root()) ==
            FeatherOS::User::SyscallErrorIsDirectory);
    REQUIRE(FeatherOS::Files::RemoveDirectory("/BLOCK.TXT", FeatherOS::Testing::Root()) ==
            FeatherOS::User::SyscallErrorNotDirectory);
    REQUIRE(FeatherOS::Files::RemoveDirectory("/gone", FeatherOS::Testing::Root()) ==
            FeatherOS::User::SyscallErrorNotFound);
    REQUIRE(FeatherOS::Files::RemoveDirectory("/system", FeatherOS::Testing::Root()) ==
            FeatherOS::User::SyscallErrorReadOnly);
    REQUIRE(FeatherOS::Files::RemoveDirectory("/", FeatherOS::Testing::Root()) ==
            FeatherOS::User::SyscallErrorBusy);
    REQUIRE(FeatherOS::Files::RemoveDirectory("/docs/.", FeatherOS::Testing::Root()) ==
            FeatherOS::User::SyscallErrorInvalidArgument);
    REQUIRE(FeatherOS::Files::RemoveDirectory("/docs/..", FeatherOS::Testing::Root()) ==
            FeatherOS::User::SyscallErrorNotEmpty);
    REQUIRE(FeatherOS::Files::Rename("/docs/.", "/other", FeatherOS::Testing::Root()) ==
            FeatherOS::User::SyscallErrorBusy);
    REQUIRE(FeatherOS::Files::RemoveDirectory("/docs", FeatherOS::Testing::Root()) == 0);
    REQUIRE(FeatherOS::Files::Seek(&table, 9, 0, FeatherOS::User::SeekFromStart) ==
            FeatherOS::User::SyscallErrorBadDescriptor);
}

TEST_CASE("stat reports type, size, and whether a file is read-only")
{
    MakeFat16Disk("contents");
    REQUIRE(FeatherOS::VFS::MountBlockDevice());
    const std::vector<uint8_t> archive = MakeTarArchive("system/hello.txt", "archive");
    REQUIRE(FeatherOS::Initramfs::Mount(archive.data(), archive.size()));
    namespace User = FeatherOS::User;
    FeatherOS::User::FileStatus status{};
    REQUIRE(FeatherOS::Files::Stat("/BLOCK.TXT", &status, FeatherOS::Testing::Root()) == 0);
    REQUIRE(status.type == FeatherOS::User::FileType::Regular);
    REQUIRE(status.size == 8);
    REQUIRE_FALSE(status.read_only);
    // FAT16 through the core: fixed modes, one link, no owners and, for now, no times.
    REQUIRE(status.mode == (User::ModeRegular | 0644));
    REQUIRE(status.link_count == 1);
    REQUIRE(status.owner == 0);
    REQUIRE(status.modify_time.seconds == 0);
    const uint64_t block_node = status.node;
    const uint64_t disk_device = status.device;
    User::DirectoryEntry entry{};
    REQUIRE(FeatherOS::Files::ReadDirectory("/", 5, &entry, FeatherOS::Testing::Root()) == 0);
    REQUIRE(std::string(entry.name) == "BLOCK.TXT");
    REQUIRE(entry.node == block_node);
    REQUIRE(entry.type == User::ModeRegular >> User::EntryTypeShift);
    REQUIRE(FeatherOS::Files::Stat("/system/hello.txt", &status, FeatherOS::Testing::Root()) == 0);
    REQUIRE(status.type == FeatherOS::User::FileType::Regular);
    REQUIRE(status.size == 7);
    REQUIRE(status.read_only);
    REQUIRE(status.mode == (User::ModeRegular | 0444));
    REQUIRE(status.device != disk_device);
    REQUIRE(FeatherOS::Files::Stat("/", &status, FeatherOS::Testing::Root()) == 0);
    REQUIRE(status.type == FeatherOS::User::FileType::Directory);
    REQUIRE_FALSE(status.read_only);
    REQUIRE(status.mode == (User::ModeDirectory | 0755));
    REQUIRE(status.device == disk_device);
    REQUIRE(FeatherOS::Files::Stat("/system", &status, FeatherOS::Testing::Root()) == 0);
    REQUIRE(status.type == FeatherOS::User::FileType::Directory);
    REQUIRE(status.read_only);
    REQUIRE(status.mode == (User::ModeDirectory | 0555));
    REQUIRE(FeatherOS::Files::Stat("/missing", &status, FeatherOS::Testing::Root()) ==
            FeatherOS::User::SyscallErrorNotFound);

    FeatherOS::Files::Table table{};
    FeatherOS::Files::OpenConsole(&table, nullptr);
    const uint64_t writer = FeatherOS::Files::Open(&table, "/BLOCK.TXT", OpenWrite | OpenAppend,
                                                   FeatherOS::Testing::Root());
    REQUIRE(FeatherOS::Files::Write(&table, writer, "++", 2) == 2);
    REQUIRE(FeatherOS::Files::StatDescriptor(&table, writer, &status) == 0);
    REQUIRE(status.size == 10);
    REQUIRE_FALSE(status.read_only);
    REQUIRE(status.node == block_node);
    REQUIRE(status.device == disk_device);
    REQUIRE(status.mode == (User::ModeRegular | 0644));
    REQUIRE(FeatherOS::Files::StatDescriptor(&table, writer + 1, &status) ==
            FeatherOS::User::SyscallErrorBadDescriptor);
    FeatherOS::Files::CloseAll(&table);
}

TEST_CASE("an archive file is 0555 with the owner's execute bit and else 0444, and keeps both set-ID bits")
{
    namespace User = FeatherOS::User;
    const std::vector<uint8_t> archive = MakeTarArchiveWithModes({
        {"system/tool", "x", 0755},
        {"system/data", "y", 0644},
        {"system/mine", "z", 0100},
        {"system/others", "w", 0077},
        {"system/sudo", "s", 04755},
        {"system/plain-s", "t", 04644},
        {"system/group-s", "u", 02755},
        {"system/foreign", "v", 06755, 1000},
    });
    REQUIRE(FeatherOS::Initramfs::Mount(archive.data(), archive.size()));
    const auto mode_of = [](const char* path)
    {
        User::FileStatus status{};
        INFO(path);
        REQUIRE(FeatherOS::Files::Stat(path, &status, FeatherOS::Testing::Root()) == 0);
        REQUIRE(status.owner == 0);
        REQUIRE(status.group == 0);
        return status.mode;
    };
    CHECK(mode_of("/system/tool") == (User::ModeRegular | 0555));
    CHECK(mode_of("/system/data") == (User::ModeRegular | 0444));
    CHECK(mode_of("/system/mine") == (User::ModeRegular | 0555));
    CHECK(mode_of("/system/others") == (User::ModeRegular | 0444));
    CHECK(mode_of("/system/sudo") == (User::ModeRegular | 04555));
    CHECK(mode_of("/system/plain-s") == (User::ModeRegular | 04444));
    CHECK(mode_of("/system/group-s") == (User::ModeRegular | 02555));
    CHECK(mode_of("/system/foreign") == (User::ModeRegular | 06555));

    // An open file reports what its name did.
    FeatherOS::Files::Table table{};
    for (const auto& [path, mode] :
         {std::pair{"/system/tool", 0555U}, std::pair{"/system/sudo", 04555U},
          std::pair{"/system/data", 0444U}})
    {
        const uint64_t file =
            FeatherOS::Files::Open(&table, path, OpenRead, FeatherOS::Testing::Root());
        REQUIRE_FALSE(User::IsSyscallError(file));
        User::FileStatus status{};
        REQUIRE(FeatherOS::Files::StatDescriptor(&table, file, &status) == 0);
        CHECK(status.mode == (User::ModeRegular | mode));
    }
    FeatherOS::Files::CloseAll(&table);
    User::FileStatus status{};
    REQUIRE(FeatherOS::Files::Stat("/system", &status, FeatherOS::Testing::Root()) == 0);
    CHECK(status.mode == (User::ModeDirectory | 0555));

    // A serial number names only the start of a file's data.
    FeatherOS::Initramfs::File found;
    for (const uint64_t serial : {uint64_t{0}, uint64_t{1}, uint64_t{512}, uint64_t{514},
                                  uint64_t{700}, uint64_t{archive.size() + 1}, ~uint64_t{0}})
    {
        INFO(serial);
        CHECK_FALSE(FeatherOS::Initramfs::OpenSerial(serial, &found));
    }
    REQUIRE(FeatherOS::Initramfs::Open("system", "data", &found));
    FeatherOS::Initramfs::File again;
    REQUIRE(FeatherOS::Initramfs::OpenSerial(found.serial, &again));
    CHECK(again.data == found.data);
    CHECK(again.size == 1);
    CHECK(again.mode == 0444);
}

TEST_CASE("dup shares the open file and its offset until the last descriptor closes")
{
    MakeFat16Disk("contents");
    REQUIRE(FeatherOS::VFS::MountBlockDevice());
    FeatherOS::Files::Table table{};
    FeatherOS::Files::OpenConsole(&table, nullptr);
    const uint64_t original = FeatherOS::Files::Open(&table, "/BLOCK.TXT", OpenRead | OpenWrite,
                                                     FeatherOS::Testing::Root());
    const uint64_t copy = FeatherOS::Files::Duplicate(&table, original, 0, 0);
    REQUIRE(copy == original + 1);
    char text[8] = {};
    REQUIRE(FeatherOS::Files::Read(&table, original, text, 3) == 3);
    REQUIRE(FeatherOS::Files::Read(&table, copy, text + 3, 5) == 5);
    REQUIRE(std::string(text, 8) == "contents");
    REQUIRE(FeatherOS::Files::Close(&table, original) == 0);
    REQUIRE(FeatherOS::Files::Remove("/BLOCK.TXT", FeatherOS::Testing::Root()) ==
            FeatherOS::User::SyscallErrorBusy);
    REQUIRE(FeatherOS::Files::Seek(&table, copy, 0, FeatherOS::User::SeekFromStart) == 0);
    REQUIRE(FeatherOS::Files::Close(&table, copy) == 0);
    FeatherOS::Files::Table other{};
    FeatherOS::Files::OpenConsole(&other, nullptr);
    const uint64_t writer =
        FeatherOS::Files::Open(&other, "/BLOCK.TXT", OpenWrite, FeatherOS::Testing::Root());
    REQUIRE_FALSE(FeatherOS::User::IsSyscallError(writer));
    FeatherOS::Files::CloseAll(&other);
    FeatherOS::Files::CloseAll(&table);
}

TEST_CASE("dup2 replaces its target, and duplicates can be close-on-exec")
{
    MakeFat16Disk("contents");
    REQUIRE(FeatherOS::VFS::MountBlockDevice());
    FeatherOS::Files::Table table{};
    FeatherOS::Files::OpenConsole(&table, nullptr);
    const uint64_t file =
        FeatherOS::Files::Open(&table, "/BLOCK.TXT", OpenRead, FeatherOS::Testing::Root());
    REQUIRE(FeatherOS::Files::KindOf(&table, 1) == FeatherOS::Files::Kind::Terminal);
    REQUIRE(FeatherOS::Files::Duplicate(&table, file, 1, FeatherOS::User::DuplicateExact) == 1);
    REQUIRE(FeatherOS::Files::KindOf(&table, 1) == FeatherOS::Files::Kind::File);
    REQUIRE(FeatherOS::Files::Duplicate(&table, 1, 1, FeatherOS::User::DuplicateExact) == 1);
    REQUIRE(FeatherOS::Files::Duplicate(&table, file, 10, FeatherOS::User::DuplicateCloseOnExec) ==
            10);
    REQUIRE(FeatherOS::Files::DescriptorFlags(&table, 10, false, 0) ==
            FeatherOS::User::DescriptorCloseOnExec);
    REQUIRE(FeatherOS::Files::DescriptorFlags(&table, 10, true, 0) == 0);
    REQUIRE(FeatherOS::Files::DescriptorFlags(&table, file, true, 4) ==
            FeatherOS::User::SyscallErrorInvalidArgument);
    REQUIRE(FeatherOS::Files::Duplicate(&table, 20, 0, 0) ==
            FeatherOS::User::SyscallErrorBadDescriptor);
    REQUIRE(FeatherOS::Files::Duplicate(&table, file, FeatherOS::User::DefaultDescriptorLimit,
                                        FeatherOS::User::DuplicateExact) ==
            FeatherOS::User::SyscallErrorBadDescriptor);
    REQUIRE(FeatherOS::Files::Duplicate(&table, file, 0, 8) ==
            FeatherOS::User::SyscallErrorInvalidArgument);
    REQUIRE(FeatherOS::Files::CountOpen(&table) == 5);
    REQUIRE(FeatherOS::Files::Close(&table, 1) == 0);
    REQUIRE(FeatherOS::Files::KindOf(&table, 1) == FeatherOS::Files::Kind::None);
    REQUIRE(FeatherOS::Files::Seek(&table, 0, 0, FeatherOS::User::SeekFromStart) ==
            FeatherOS::User::SyscallErrorNotSeekable);
    FeatherOS::Files::CloseAll(&table);
}

TEST_CASE("children inherit descriptors that are not close-on-exec, sharing their offsets")
{
    MakeFat16Disk("contents");
    REQUIRE(FeatherOS::VFS::MountBlockDevice());
    FeatherOS::Files::Table parent{};
    FeatherOS::Files::OpenConsole(&parent, nullptr);
    const uint64_t shared =
        FeatherOS::Files::Open(&parent, "/BLOCK.TXT", OpenRead, FeatherOS::Testing::Root());
    const uint64_t private_file =
        FeatherOS::Files::Open(&parent, "/BLOCK.TXT", OpenRead | FeatherOS::User::OpenCloseOnExec,
                               FeatherOS::Testing::Root());
    REQUIRE(FeatherOS::Files::Duplicate(&parent, shared, 0, FeatherOS::User::DuplicateExact) == 0);
    FeatherOS::Files::Table child{};
    FeatherOS::Files::Inherit(&child, &parent);
    REQUIRE(FeatherOS::Files::KindOf(&child, 0) == FeatherOS::Files::Kind::File);
    REQUIRE(FeatherOS::Files::KindOf(&child, 1) == FeatherOS::Files::Kind::Terminal);
    REQUIRE(FeatherOS::Files::KindOf(&child, shared) == FeatherOS::Files::Kind::File);
    REQUIRE(FeatherOS::Files::KindOf(&child, private_file) == FeatherOS::Files::Kind::None);
    char text[4] = {};
    REQUIRE(FeatherOS::Files::Read(&child, 0, text, 4) == 4);
    REQUIRE(FeatherOS::Files::Read(&parent, shared, text, 4) == 4);
    REQUIRE(std::string(text, 4) == "ents");
    FeatherOS::Files::CloseAll(&parent);
    REQUIRE(FeatherOS::Files::Read(&child, shared, text, 4) == 0);
    FeatherOS::Files::CloseAll(&child);
    REQUIRE(FeatherOS::Files::Remove("/BLOCK.TXT", FeatherOS::Testing::Root()) == 0);
}

TEST_CASE("append writes land at the end through every descriptor")
{
    MakeFat16Disk("contents");
    REQUIRE(FeatherOS::VFS::MountBlockDevice());
    FeatherOS::Files::Table table{};
    FeatherOS::Files::OpenConsole(&table, nullptr);
    const uint64_t appender = FeatherOS::Files::Open(&table, "/BLOCK.TXT", OpenWrite | OpenAppend,
                                                     FeatherOS::Testing::Root());
    const uint64_t copy = FeatherOS::Files::Duplicate(&table, appender, 0, 0);
    REQUIRE(FeatherOS::Files::Seek(&table, appender, 0, FeatherOS::User::SeekFromStart) == 0);
    REQUIRE(FeatherOS::Files::Write(&table, appender, "+", 1) == 1);
    REQUIRE(FeatherOS::Files::Write(&table, copy, "-", 1) == 1);
    FeatherOS::Files::CloseAll(&table);
    REQUIRE(ReadWhole("/BLOCK.TXT") == "contents+-");
}

TEST_CASE("unmounting the disk flushes it, and mounting it again shows the same files")
{
    using FeatherOS::VFS::MountResult;
    MakeFat16Disk("contents");
    REQUIRE(FeatherOS::VFS::MountBlockDevice());
    FeatherOS::VFS::FileHandle file{};
    REQUIRE(FeatherOS::VFS::Create("/kept.txt", &file));
    uint64_t written = 0;
    REQUIRE(FeatherOS::VFS::Write(&file, "kept", 4, &written));
    FeatherOS::VFS::Close(&file);

    REQUIRE(FeatherOS::VFS::Unmount("/") == MountResult::Busy);
    constexpr const char* InnerPoints[] = {"/system", "/etc", "/dev", "/proc", "/tmp"};
    for (const char* point : InnerPoints)
    {
        REQUIRE(FeatherOS::VFS::Unmount(point) == MountResult::Done);
    }
    REQUIRE(FeatherOS::VFS::Open("/kept.txt", &file));
    REQUIRE(FeatherOS::VFS::Unmount("/") == MountResult::Busy);
    FeatherOS::VFS::Close(&file);
    flush_count = 0;
    REQUIRE(FeatherOS::VFS::Unmount("/") == MountResult::Done);
    REQUIRE(flush_count == 1);
    REQUIRE_FALSE(FeatherOS::VFS::Open("/kept.txt", &file));
    REQUIRE(FeatherOS::VFS::Unmount("/") == MountResult::NotFound);

    REQUIRE(FeatherOS::VFS::MountBuiltIn());
    REQUIRE(FeatherOS::VFS::Mount("fat16", "sda", "/") == MountResult::NotFound);
    REQUIRE(FeatherOS::VFS::Mount("fat16", "vda", "/") == MountResult::NotFound);
    REQUIRE(FeatherOS::VFS::Mount("ext2", "vda1", "/") == MountResult::UnknownType);
    REQUIRE(FeatherOS::VFS::Mount("fat16", "vda1", "/") == MountResult::Done);
    REQUIRE(FeatherOS::VFS::Mount("fat16", "vda1", "/mnt") == MountResult::Busy);
    REQUIRE(ReadWhole("/kept.txt") == "kept");
}

TEST_CASE("the periodic sync leaves FAT16 alone")
{
    MakeFat16Disk("contents");
    REQUIRE(FeatherOS::VFS::MountBlockDevice());
    REQUIRE(MountSource("/") == "vda1 fat16 rw");
    REQUIRE(MountSource("/mnt").empty());
    WriteAndClose("/periodic.txt", "fat\n");
    const uint32_t flushes = flush_count;
    REQUIRE(FeatherOS::Files::SyncPeriodic() == 0);
    REQUIRE(flush_count == flushes);
}

namespace
{

uint64_t DiskReads()
{
    return read_sector_count;
}

FeatherDisk::PageCacheStatistics CacheStatistics()
{
    return FeatherOS::BlockDevice::Cache().Statistics();
}

void CheckSecondReadHits(const char* path)
{
    HostPageCache::InvalidateAll();
    uint64_t before = DiskReads();
    const std::string first = ReadWhole(path);
    REQUIRE(DiskReads() > before);
    FeatherOS::VFS::FileInfo info{};
    REQUIRE(FeatherOS::VFS::Stat(path, &info));
    REQUIRE(info.size == first.size());

    before = DiskReads();
    REQUIRE(ReadWhole(path) == first);
    REQUIRE(FeatherOS::VFS::Stat(path, &info));
    REQUIRE(DiskReads() == before);

    // Nothing below the page cache keeps metadata, as the block cache did.
    HostPageCache::InvalidateAll();
    REQUIRE(FeatherOS::VFS::Stat(path, &info));
    REQUIRE(DiskReads() > before);
}

void Overwrite(const char* path, const std::string& contents)
{
    FeatherOS::VFS::FileHandle file{};
    REQUIRE(FeatherOS::VFS::Open(path, &file));
    uint64_t written = 0;
    REQUIRE(FeatherOS::VFS::Write(&file, contents.data(), contents.size(), &written));
    REQUIRE(written == contents.size());
    FeatherOS::VFS::Close(&file);
}

bool DiskHoldsSector(const std::string& contents)
{
    return std::any_of(disk.begin(), disk.end(), [&contents](const auto& sector)
                       { return std::memcmp(sector.data(), contents.data(), sector.size()) == 0; });
}

// An overwrite reaches the disk before it returns and leaves the cached copy current.
void CheckWriteThenRead(const char* path)
{
    const std::string old_contents = Pattern(5000);
    std::string new_contents = Pattern(5000);
    for (char& letter : new_contents)
    {
        letter = static_cast<char>(letter == 'z' ? 'a' : letter + 1);
    }
    WriteAndClose(path, old_contents);
    REQUIRE(ReadWhole(path) == old_contents);
    REQUIRE_FALSE(DiskHoldsSector(new_contents.substr(0, 512)));

    const uint64_t writes = write_sector_count;
    Overwrite(path, new_contents);
    REQUIRE(write_sector_count > writes);
    REQUIRE(DiskHoldsSector(new_contents.substr(0, 512)));
    REQUIRE(DiskHoldsSector(new_contents.substr(4096, 512)));

    const uint64_t reads = DiskReads();
    REQUIRE(ReadWhole(path) == new_contents);
    REQUIRE(DiskReads() == reads);
}

#if defined(FEATHEROS_EXT2_TEST_IMAGE)
bool CleanWithE2fsck([[maybe_unused]] uint32_t start)
{
#if defined(FEATHEROS_E2FSCK)
    const std::string image = (std::filesystem::temp_directory_path() /
                               ("featheros-cache-" + std::to_string(getpid()) + ".img"))
                                  .string();
    {
        std::ofstream file(image, std::ios::binary);
        for (size_t sector = start; sector < disk.size(); ++sector)
        {
            file.write(reinterpret_cast<const char*>(disk[sector].data()),
                       static_cast<std::streamsize>(disk[sector].size()));
        }
    }
    const std::string command =
        std::string("\"") + FEATHEROS_E2FSCK + "\" -fn \"" + image + "\" > /dev/null 2>&1";
    const int status = std::system(command.c_str());
    std::remove(image.c_str());
    return status == 0;
#else
    return true;
#endif
}
#endif

} // namespace

TEST_CASE("T18 a second read of a file makes no disk read", "[page-cache]")
{
    SECTION("FAT16")
    {
        MakeFat16Disk("contents");
        REQUIRE(FeatherOS::VFS::MountBlockDevice());
        WriteAndClose("/big.bin", Pattern(20000));
        CheckSecondReadHits("/big.bin");
    }
#if defined(FEATHEROS_EXT2_TEST_IMAGE)
    SECTION("ext2")
    {
        if (!AttachExt2Image())
        {
            SKIP("no ext2 image from mke2fs");
        }
        REQUIRE(FeatherOS::VFS::MountBlockDevice());
        REQUIRE(FeatherOS::VFS::Mount("ext2", "vda2", "/mnt", ReadOnly) ==
                FeatherOS::VFS::MountResult::Done);
        CheckSecondReadHits("/mnt/big.txt");
        REQUIRE(FeatherOS::VFS::Unmount("/mnt") == FeatherOS::VFS::MountResult::Done);
    }
    SECTION("ext4")
    {
        uint32_t start = 0;
        if (!MountExt4AtMnt(&start))
        {
            SKIP("no ext images from mke2fs");
        }
        CheckSecondReadHits("/mnt/hello.txt");
        REQUIRE(FeatherOS::VFS::Unmount("/mnt") == FeatherOS::VFS::MountResult::Done);
    }
#endif
}

TEST_CASE("T19 a write reaches the disk at once and the next read hits", "[page-cache]")
{
    SECTION("FAT16")
    {
        MakeFat16Disk("contents");
        REQUIRE(FeatherOS::VFS::MountBlockDevice());
        CheckWriteThenRead("/w.bin");
    }
#if defined(FEATHEROS_EXT2_TEST_IMAGE)
    SECTION("ext4 and its checker")
    {
        uint32_t start = 0;
        if (!MountExt4AtMnt(&start))
        {
            SKIP("no ext images from mke2fs");
        }
        CheckWriteThenRead("/mnt/w.bin");
        REQUIRE(FeatherOS::VFS::Unmount("/mnt") == FeatherOS::VFS::MountResult::Done);
        REQUIRE(CleanWithE2fsck(start));
    }
#endif
}

TEST_CASE("T20 a rescan, a vanished partition and an unmount drop the right pages", "[page-cache]")
{
    SECTION("a moved partition reads its new bytes")
    {
        MakeFat16Disk("old contents");
        REQUIRE(FeatherOS::VFS::MountBlockDevice());
        REQUIRE(ReadWhole("/BLOCK.TXT") == "old contents");

        MakeFat16Disk("new contents");
        disk.insert(disk.begin() + 1, Sector{});
        WriteLittleEndian32(disk[0].data() + 446 + 8, 2);
        REQUIRE(FeatherOS::VFS::MountBlockDevice());
        REQUIRE(ReadWhole("/BLOCK.TXT") == "new contents");
    }
    SECTION("a vanished partition's pages are freed")
    {
        MakeFat16Disk("contents");
        REQUIRE(FeatherOS::VFS::MountBlockDevice());
        HostPageCache::InvalidateAll();
        REQUIRE(ReadWhole("/BLOCK.TXT") == "contents");
        REQUIRE(CacheStatistics().pages > 0);

        disk[0][446 + 4] = 0;
        REQUIRE_FALSE(FeatherOS::VFS::MountBlockDevice());
        REQUIRE(CacheStatistics().pages == 0);
    }
#if defined(FEATHEROS_EXT2_TEST_IMAGE)
    SECTION("an unmount frees the volume's pages and a kept mount keeps them")
    {
        if (!AttachExt2Image())
        {
            SKIP("no ext2 image from mke2fs");
        }
        REQUIRE(FeatherOS::VFS::MountBlockDevice());
        REQUIRE(FeatherOS::VFS::Mount("ext2", "vda2", "/mnt", ReadOnly) ==
                FeatherOS::VFS::MountResult::Done);
        HostPageCache::InvalidateAll();
        const std::string big = ReadWhole("/mnt/big.txt");
        const std::string fat = ReadWhole("/BLOCK.TXT");
        const uint64_t cached = CacheStatistics().pages;
        REQUIRE(cached >= 100);

        // The mount at /mnt is kept; the FAT16 root is reopened.
        REQUIRE(FeatherOS::VFS::MountBlockDevice());
        REQUIRE(CacheStatistics().pages >= 100);
        uint64_t reads = DiskReads();
        REQUIRE(ReadWhole("/mnt/big.txt") == big);
        REQUIRE(DiskReads() == reads);

        // Each volume's pages answer to its own volume.
        REQUIRE(ReadWhole("/BLOCK.TXT") == fat);
        reads = DiskReads();
        REQUIRE(ReadWhole("/BLOCK.TXT") == fat);
        REQUIRE(ReadWhole("/mnt/big.txt") == big);
        REQUIRE(DiskReads() == reads);

        REQUIRE(FeatherOS::VFS::Unmount("/mnt") == FeatherOS::VFS::MountResult::Done);
        REQUIRE(CacheStatistics().pages < 20);
    }
#endif
}

TEST_CASE("T21 a partition that overlaps an open volume is read without the cache", "[page-cache]")
{
    MakeFat16Disk("shared contents");
    uint8_t* mbr = disk[0].data();
    std::memcpy(mbr + 446 + 16, mbr + 446, 16);
    REQUIRE(FeatherOS::VFS::MountBlockDevice());
    REQUIRE(FeatherOS::VFS::Mount("fat16", "vda2", "/b") == FeatherOS::VFS::MountResult::Done);
    HostPageCache::InvalidateAll();

    REQUIRE(ReadWhole("/BLOCK.TXT") == "shared contents");
    uint64_t reads = DiskReads();
    REQUIRE(ReadWhole("/BLOCK.TXT") == "shared contents");
    REQUIRE(DiskReads() == reads);

    REQUIRE(ReadWhole("/b/BLOCK.TXT") == "shared contents");
    reads = DiskReads();
    REQUIRE(ReadWhole("/b/BLOCK.TXT") == "shared contents");
    REQUIRE(DiskReads() > reads);

    WriteAndClose("/NEW.TXT", "through the first");
    REQUIRE(ReadWhole("/b/NEW.TXT") == "through the first");
    WriteAndClose("/b/OTHER.TXT", "through the second");
    REQUIRE(ReadWhole("/b/OTHER.TXT") == "through the second");
    REQUIRE(FeatherOS::VFS::Unmount("/b") == FeatherOS::VFS::MountResult::Done);
}

namespace
{

void ReportCachedBytes(FeatherOS::Procfs::MemoryStatus* status)
{
    *status = {};
    status->cached_bytes = FeatherOS::BlockDevice::CachedBytes();
}

} // namespace

TEST_CASE("T22 /proc/meminfo reports the page cache's size", "[page-cache]")
{
    FeatherOS::Procfs::SetSource({nullptr, nullptr, ReportCachedBytes, nullptr, nullptr});
    MakeFat16Disk("contents");
    REQUIRE(FeatherOS::VFS::MountBlockDevice());
    HostPageCache::InvalidateAll();
    REQUIRE(ReadWhole("/proc/meminfo").find("Cached:\t0 kB\n") != std::string::npos);

    WriteAndClose("/big.bin", Pattern(20000));
    HostPageCache::InvalidateAll();
    REQUIRE(ReadWhole("/big.bin") == Pattern(20000));
    const uint64_t pages = CacheStatistics().pages;
    REQUIRE(pages >= 5);
    const std::string expected = "Cached:\t" + std::to_string(pages * 4) + " kB\n";
    const std::string meminfo = ReadWhole("/proc/meminfo");
    REQUIRE(meminfo.find(expected) != std::string::npos);
    REQUIRE(meminfo.find("MemTotal:\t0 kB\n") == 0);
}

namespace FilesystemSupport
{

bool AttachTwoExt4Volumes(TwoExt4Volumes* volumes)
{
    SameKindVolumes attached{};
    if (!AttachSameKindVolumes(FEATHEROS_EXT4_TEST_IMAGE, &attached))
    {
        return false;
    }
    *volumes = {attached.first_start, attached.first_end, attached.second_start,
                attached.second_end};
    return true;
}

void SetWriteHook(std::function<void(uint64_t sector)> hook)
{
    if (!hook)
    {
        on_write = nullptr;
        return;
    }
    on_write = [hook = std::move(hook)](uint64_t sector, const void*) { hook(sector); };
}

std::vector<Sector> CopyRange(uint32_t start, uint32_t end)
{
    return ::CopyRange(start, end);
}

bool NeedsRecovery(uint32_t start)
{
    return ::NeedsRecovery(start);
}

std::string ReadFromCopy(const std::vector<Sector>& volume, const char* name)
{
    return MountCopy(FeatherDisk::Ext::Ext4Type(), volume, name).contents;
}

} // namespace FilesystemSupport

TEST_CASE("an initramfs file's stat number is its archive offset, not an address", "[R6-03]")
{
    std::vector<uint8_t> archive = MakeTarArchive("system/hello.txt", "contents");
    REQUIRE(FeatherOS::Initramfs::Mount(archive.data(), archive.size()));
    FeatherOS::Initramfs::File file{};
    REQUIRE(FeatherOS::Initramfs::Open("system", "hello.txt", &file));
    REQUIRE(file.serial == 512 + 1);
    REQUIRE(file.serial != reinterpret_cast<uintptr_t>(file.data));
}

namespace
{

std::vector<std::string> NamesByIndex(const char* path)
{
    std::vector<std::string> names;
    FeatherOS::User::DirectoryEntry entry{};
    for (uint64_t index = 0; FeatherOS::Files::ReadDirectory(path, index, &entry, FeatherOS::Testing::Root()) == 0; ++index)
    {
        names.emplace_back(entry.name);
    }
    return names;
}

// error is how the walk ended: 0 at the end of the folder.
std::vector<std::string> NamesByCursor(const char* path, uint32_t batch, uint64_t* error)
{
    std::vector<std::string> names;
    std::vector<FeatherOS::User::DirectoryEntry> entries(batch);
    uint64_t cursor = 0;
    for (;;)
    {
        const uint64_t count =
            FeatherOS::Files::ReadDirectoryEntries(path, &cursor, entries.data(), batch, FeatherOS::Testing::Root());
        if (count == 0 || FeatherOS::User::IsSyscallError(count))
        {
            *error = count;
            return names;
        }
        REQUIRE(count <= batch);
        for (uint64_t index = 0; index < count; ++index)
        {
            names.emplace_back(entries[index].name);
        }
        REQUIRE(names.size() < 2000);
    }
}

void CheckVolumeWalks(const std::string& folder)
{
    INFO(folder);
    for (const uint32_t size : {0U, 1U, 64U, 65U, 200U})
    {
        const std::string path = folder + "/d" + std::to_string(size);
        REQUIRE(FeatherOS::Files::MakeDirectory(path.c_str(), FeatherOS::Testing::Root()) == 0);
        for (uint32_t number = 0; number < size; ++number)
        {
            REQUIRE(CreateFile((path + "/f" + std::to_string(number)).c_str()) == 0);
        }
        const std::vector<std::string> expected = NamesByIndex(path.c_str());
        REQUIRE(expected.size() >= size);
        for (const uint32_t batch : {1U, 3U, 64U})
        {
            INFO(size << " names, batch " << batch);
            uint64_t error = 1;
            REQUIRE(NamesByCursor(path.c_str(), batch, &error) == expected);
            REQUIRE(error == 0);
        }
    }
}

} // namespace

TEST_CASE("the cursor walks FAT16 folders as the index does and reports a failing disk",
          "[directory-cursor]")
{
    MakeFat16Disk("contents");
    REQUIRE(FeatherOS::VFS::MountBlockDevice());
    CheckVolumeWalks("");
    uint64_t error = 1;
    REQUIRE(NamesByCursor("/", 3, &error) == NamesByIndex("/"));
    REQUIRE(error == 0);

    const ReadFailureGuard guard;
    HostPageCache::InvalidateAll();
    reads_fail = true;
    NamesByCursor("/d65", 3, &error);
    REQUIRE(error == FeatherOS::User::SyscallErrorInputOutput);
}

TEST_CASE("the cursor walks ext2 and ext4 folders as the index does", "[directory-cursor]")
{
    uint32_t start = 0;
    if (!MountExt4AtMnt(&start))
    {
        SKIP("no ext images from mke2fs");
    }
    for (const char* folder : {"", "/mnt"})
    {
        CheckVolumeWalks(folder);
        uint64_t error = 1;
        const std::string top = *folder == '\0' ? "/" : folder;
        REQUIRE(NamesByCursor(top.c_str(), 3, &error) == NamesByIndex(top.c_str()));
        REQUIRE(error == 0);
    }
    // A later test's disk replaces this one, and SyncAll would fail for a mount left behind.
    REQUIRE(FeatherOS::VFS::Unmount("/mnt") == FeatherOS::VFS::MountResult::Done);
}

namespace
{

// On ext2 with 32-byte group descriptors: a link count of 0 is a freed inode.
void FreeExt2Inode(uint32_t volume_start, uint64_t inode)
{
    const size_t volume = size_t{volume_start} * FeatherOS::BlockDevice::SectorSize;
    const auto byte = [&](size_t offset) -> uint8_t&
    {
        const size_t at = volume + offset;
        return disk[at / FeatherOS::BlockDevice::SectorSize]
                   [at % FeatherOS::BlockDevice::SectorSize];
    };
    const auto read = [&](size_t offset, size_t length)
    {
        uint32_t value = 0;
        for (size_t index = 0; index < length; ++index)
        {
            value |= uint32_t{byte(offset + index)} << (8 * index);
        }
        return value;
    };
    constexpr size_t Superblock = 1024;
    const size_t block_size = size_t{1024} << read(Superblock + 24, 4);
    const uint32_t first_data_block = read(Superblock + 20, 4);
    const uint32_t per_group = read(Superblock + 40, 4);
    const uint32_t inode_size = read(Superblock + 88, 2);
    const auto number = static_cast<uint32_t>(inode - 1);
    const size_t descriptor = (first_data_block + 1) * block_size + number / per_group * 32;
    const size_t links = read(descriptor + 8, 4) * block_size +
                         size_t{number % per_group} * inode_size + 26;
    REQUIRE(read(links, 2) == 1);
    byte(links) = 0;
}

} // namespace

TEST_CASE("a name whose inode was freed is listed with size 0 and ends no walk",
          "[directory-cursor]")
{
    const uint32_t start = AttachExt2Root();
    if (start == 0)
    {
        SKIP("no ext2 image from mke2fs");
    }
    REQUIRE(FeatherOS::VFS::MountBlockDevice());
    REQUIRE(FeatherOS::Files::MakeDirectory("/dangle", FeatherOS::Testing::Root()) == 0);
    for (const char* path : {"/dangle/a", "/dangle/b", "/dangle/c"})
    {
        WriteAndClose(path, "four");
    }
    REQUIRE(FeatherOS::Files::SyncAll() == 0);
    FeatherOS::User::DirectoryEntry entry{};
    REQUIRE(FeatherOS::Files::ReadDirectory("/dangle", 1, &entry, FeatherOS::Testing::Root()) == 0);
    REQUIRE(std::string(entry.name) == "b");
    FreeExt2Inode(start, entry.node);
    HostPageCache::InvalidateAll();

    const std::vector<std::string> names{"a", "b", "c"};
    REQUIRE(NamesByIndex("/dangle") == names);
    for (const uint32_t batch : {1U, 3U})
    {
        uint64_t error = 1;
        REQUIRE(NamesByCursor("/dangle", batch, &error) == names);
        REQUIRE(error == 0);
    }
    REQUIRE(FeatherOS::Files::ReadDirectory("/dangle", 1, &entry, FeatherOS::Testing::Root()) == 0);
    REQUIRE(entry.size == 0);
}

#if defined(FEATHEROS_EXT2_TEST_IMAGE)
namespace
{

// S2a-3: owners, modes and the set-ID bits through Files, on the core's ext images.
namespace SetId
{

namespace Files = FeatherOS::Files;
namespace Security = FeatherOS::Security;
namespace User = FeatherOS::User;
namespace VFS = FeatherOS::VFS;

constexpr uint32_t Bits = 06000;

struct VolumeKind
{
    const char* name;
    const char* image;
    const char* type;
    FeatherDisk::FilesystemType& (*core)();
};

const VolumeKind Kinds[] = {
    {"ext2", FEATHEROS_EXT2_TEST_IMAGE, "ext2", FeatherDisk::Ext::Ext2Type},
    {"ext3", FEATHEROS_EXT3_TEST_IMAGE, "ext3", FeatherDisk::Ext::Ext3Type},
    {"ext4", FEATHEROS_EXT4_TEST_IMAGE, "ext4", FeatherDisk::Ext::Ext4Type},
};

class Person
{
public:
    Person(uint32_t user, uint32_t group, uint32_t mask = 022,
           std::initializer_list<uint32_t> groups = {})
        : mask(mask)
    {
        FeatherOS::Security::Fields fields{};
        fields.user = fields.real_user = fields.saved_user = user;
        fields.group = fields.real_group = fields.saved_group = group;
        for (const uint32_t extra : groups)
        {
            fields.groups[fields.group_count++] = extra;
        }
        snapshot = Security::Snapshot(Security::Create(fields));
        REQUIRE(snapshot);
    }

    Files::Caller Caller() const
    {
        return {snapshot.Get(), mask};
    }

private:
    Security::Snapshot snapshot;
    uint32_t mask;
};

// The image as the volume vda2, mounted at /mnt.
class Volume
{
public:
    explicit Volume(const VolumeKind& kind, FeatherOS::Filesystem::MountMode mode =
                                                FeatherOS::Filesystem::MountMode::ReadWrite)
        : kind(kind)
    {
        MakeFat16Disk("fat contents");
        start = static_cast<uint32_t>(disk.size());
        if (!AppendExtImage(kind.image, 1))
        {
            SKIP("no ext images from mke2fs");
        }
        REQUIRE(VFS::MountBlockDevice());
        REQUIRE(VFS::Mount(kind.type, "vda2", "/mnt", mode) == VFS::MountResult::Done);
        mounted = true;
    }
    ~Volume()
    {
        if (mounted && VFS::Unmount("/mnt") != VFS::MountResult::Done)
        {
            Files::Remount("/mnt", FeatherOS::Filesystem::MountMode::ReadOnly,
                           FeatherOS::Testing::Root());
            VFS::Unmount("/mnt");
        }
    }
    Volume(const Volume&) = delete;
    Volume& operator=(const Volume&) = delete;

    bool Unmount()
    {
        mounted = VFS::Unmount("/mnt") != VFS::MountResult::Done;
        return !mounted;
    }

    // Unmounts and mounts the volume again with flags.
    void MountAgain(const VFS::MountFlags& flags)
    {
        REQUIRE(Unmount());
        REQUIRE(VFS::Mount(kind.type, "vda2", "/mnt", FeatherOS::Filesystem::MountMode::ReadWrite,
                           flags) == VFS::MountResult::Done);
        mounted = true;
    }

    const VolumeKind& kind;
    uint32_t start = 0;

private:
    bool mounted = false;
};

struct Tables
{
    Tables()
    {
        REQUIRE(Files::OpenConsole(&table, nullptr));
    }
    ~Tables()
    {
        Files::CloseAll(&table);
    }
    Tables(const Tables&) = delete;
    Tables& operator=(const Tables&) = delete;
    Files::Table table{};
};

User::FileStatus StatusOf(const char* path)
{
    User::FileStatus status{};
    REQUIRE(Files::Stat(path, &status, FeatherOS::Testing::Root()) == 0);
    return status;
}

uint32_t ModeOf(const char* path)
{
    return StatusOf(path).mode & User::ModePermissionMask;
}

// What the medium holds, as a core mounted on a copy of it reads the root entry name.
struct MediumNode
{
    bool found = false;
    uint32_t mode = 0;
    uint32_t owner = 0;
    uint32_t group = 0;
    std::string contents;
};

MediumNode OnMedium(const Volume& volume, const char* name)
{
    CopiedPartition device(Copy(volume.start));
    const FeatherDisk::Result<FeatherDisk::Filesystem*> mounted =
        volume.kind.core().Mount(device, {.read_only = false});
    REQUIRE(mounted);
    FeatherDisk::Filesystem& filesystem = **mounted;
    MediumNode node;
    if (const auto found = filesystem.Lookup(filesystem.Root(), name))
    {
        const auto attributes = filesystem.GetAttributes(*found);
        REQUIRE(attributes);
        node.found = true;
        node.mode = attributes->mode;
        node.owner = attributes->owner;
        node.group = attributes->group;
        node.contents.assign(attributes->size, '\0');
        if (attributes->type == FeatherDisk::NodeType::File && attributes->size != 0)
        {
            const auto read = filesystem.Read(
                *found, 0,
                {reinterpret_cast<uint8_t*>(node.contents.data()), node.contents.size()});
            REQUIRE(read);
        }
    }
    REQUIRE(volume.kind.core().Unmount(filesystem));
    return node;
}

#if defined(FEATHEROS_DEBUGFS)
// "stat" of a root entry as debugfs prints it: the User, Group and Mode fields.
std::string DebugfsStat(const Volume& volume, const char* name)
{
    const std::filesystem::path image = std::filesystem::temp_directory_path() /
                                        ("featheros-setid-" + std::to_string(getpid()) + ".img");
    const std::filesystem::path output = image.string() + ".txt";
    {
        std::ofstream file(image, std::ios::binary);
        for (size_t sector = volume.start; sector < disk.size(); ++sector)
        {
            file.write(reinterpret_cast<const char*>(disk[sector].data()),
                       static_cast<std::streamsize>(disk[sector].size()));
        }
    }
    const std::string command = std::string("\"") + FEATHEROS_DEBUGFS + "\" -R \"stat /" + name +
                                "\" \"" + image.string() + "\" > \"" + output.string() +
                                "\" 2>/dev/null";
    std::string text;
    if (std::system(command.c_str()) == 0)
    {
        std::ifstream result(output);
        std::string line;
        while (std::getline(result, line))
        {
            if (line.find("Mode:") != std::string::npos || line.find("User:") != std::string::npos)
            {
                text += line + "\n";
            }
        }
    }
    std::remove(image.string().c_str());
    std::remove(output.string().c_str());
    return text;
}

// "Mode:  0644   Flags: ..." and "User:  1000   Group:   100   Project: ...", as one string.
std::string DebugfsOwnerAndMode(const Volume& volume, const char* name)
{
    const std::string text = DebugfsStat(volume, name);
    std::string result;
    for (const char* field : {"Mode:", "User:", "Group:"})
    {
        const size_t at = text.find(field);
        if (at == std::string::npos)
        {
            return "<missing " + std::string(field) + ">";
        }
        size_t from = at + std::strlen(field);
        while (from < text.size() && text[from] == ' ')
        {
            ++from;
        }
        size_t to = from;
        while (to < text.size() && text[to] != ' ' && text[to] != '\n')
        {
            ++to;
        }
        result += std::string(field) + text.substr(from, to - from) + " ";
    }
    return result;
}
#endif

const Person& Root()
{
    static const Person root(0, 0, 0);
    return root;
}

// A regular file of bytes created by Caller, and its mode set to `mode` by uid 0.
constexpr uint64_t PlantedOwner = 1000 | (uint64_t{100} << 32);

void Plant(Files::Table* table, const char* path, uint32_t mode,
           const std::string& bytes = "payload", uint64_t owner = PlantedOwner)
{
    const uint64_t descriptor =
        Files::Open(table, path, User::OpenWrite | User::OpenCreate | User::OpenExclusive,
                    Root().Caller(), nullptr, User::ModeGiven | 0755);
    REQUIRE_FALSE(User::IsSyscallError(descriptor));
    REQUIRE(Files::Write(table, descriptor, bytes.data(), bytes.size()) == bytes.size());
    REQUIRE(Files::Close(table, descriptor) == 0);
    // The file belongs to the user the tests open it as, so the mode lets that user in; the bits
    // go on after the chown, which clears them.
    REQUIRE(Files::ChangeOwner(path, owner, 0, Root().Caller()) == 0);
    REQUIRE(Files::ChangeMode(path, mode, 0, Root().Caller()) == 0);
    REQUIRE(ModeOf(path) == mode);
    REQUIRE(Files::SyncAll() == 0);
}

uint64_t OpenAs(Files::Table* table, const char* path, uint64_t flags, const Person& person,
                uint64_t mode = 0)
{
    return Files::Open(table, path, flags, person.Caller(), nullptr, mode);
}

constexpr FeatherOS::Filesystem::MountMode Ro = FeatherOS::Filesystem::MountMode::ReadOnly;

struct Usage
{
    uint64_t writes = write_sector_count;
    uint32_t flushes = flush_count;
    bool Unchanged() const
    {
        return write_sector_count == writes && flush_count == flushes;
    }
};

} // namespace SetId

} // namespace

TEST_CASE("T4 13: a write open, a truncating open and ChangeOwner take the set-ID bits, a read "
          "open keeps them",
          "[files][filesystem][security]")
{
    using namespace SetId;
    for (const VolumeKind& kind : Kinds)
    {
        DYNAMIC_SECTION(kind.name)
        {
            const Volume volume(kind);
            Tables tables;
            const Person user(1000, 100);

            Plant(&tables.table, "/mnt/s.bin", 06755);
            REQUIRE(OnMedium(volume, "s.bin").mode == 06755);

            const uint64_t reader = OpenAs(&tables.table, "/mnt/s.bin", OpenRead, user);
            REQUIRE_FALSE(User::IsSyscallError(reader));
            REQUIRE(Files::Close(&tables.table, reader) == 0);
            REQUIRE(ModeOf("/mnt/s.bin") == 06755);
            REQUIRE(OnMedium(volume, "s.bin").mode == 06755);

            for (const Person* subject : {&user, &Root()})
            {
                DYNAMIC_SECTION((subject == &Root() ? "uid 0" : "uid 1000"))
                {
                    for (const uint64_t flags :
                         {uint64_t{OpenWrite}, uint64_t{OpenRead | OpenWrite},
                          uint64_t{OpenWrite | OpenAppend}})
                    {
                        Plant(&tables.table, "/mnt/w.bin", 06755);
                        const uint64_t writer =
                            OpenAs(&tables.table, "/mnt/w.bin", flags, *subject);
                        REQUIRE_FALSE(User::IsSyscallError(writer));
                        // Gone before any byte could be written, and on the medium.
                        REQUIRE(ModeOf("/mnt/w.bin") == 0755);
                        const MediumNode node = OnMedium(volume, "w.bin");
                        REQUIRE(node.mode == 0755);
                        REQUIRE(node.contents == "payload");
                        REQUIRE(Files::Close(&tables.table, writer) == 0);
                        REQUIRE(Files::Remove("/mnt/w.bin", FeatherOS::Testing::Root()) == 0);
                    }

                    Plant(&tables.table, "/mnt/t.bin", 04755);
                    const uint64_t truncating =
                        OpenAs(&tables.table, "/mnt/t.bin", OpenWrite | OpenTruncate, *subject);
                    REQUIRE_FALSE(User::IsSyscallError(truncating));
                    REQUIRE(OnMedium(volume, "t.bin").mode == 0755);
                    REQUIRE(Files::Close(&tables.table, truncating) == 0);
                    REQUIRE(Files::Remove("/mnt/t.bin", FeatherOS::Testing::Root()) == 0);
                }
            }

            Plant(&tables.table, "/mnt/o.bin", 06755);
            REQUIRE(Files::ChangeOwner("/mnt/o.bin", 1000 | (uint64_t{100} << 32), 0,
                                       Root().Caller()) == 0);
            // A change joins the running transaction, which commits within seconds.
            REQUIRE(Files::SyncAll() == 0);
            const MediumNode owned = OnMedium(volume, "o.bin");
            REQUIRE(owned.owner == 1000);
            REQUIRE(owned.group == 100);
            REQUIRE(owned.mode == 0755);
            REQUIRE(owned.contents == "payload");
            const User::FileStatus status = StatusOf("/mnt/o.bin");
            REQUIRE(status.owner == 1000);
            REQUIRE((status.mode & User::ModePermissionMask) == 0755);

            // Only the set-ID bits go: a sticky bit stays.
            Plant(&tables.table, "/mnt/k.bin", 07755);
            REQUIRE(Files::ChangeOwner("/mnt/k.bin", 0, 0, Root().Caller()) == 0);
            REQUIRE(Files::SyncAll() == 0);
            REQUIRE(ModeOf("/mnt/k.bin") == 01755);
            REQUIRE(OnMedium(volume, "k.bin").mode == 01755);
        }
    }
}

TEST_CASE("T4 14: a refused open of an existing file writes nothing and leaves the bits",
          "[files][filesystem][security]")
{
    using namespace SetId;
    for (const VolumeKind& kind : {Kinds[0], Kinds[2]})
    {
        DYNAMIC_SECTION(kind.name)
        {
            const Volume volume(kind);
            Tables tables;
            Tables other;
            const Person user(1000, 100);
            Plant(&tables.table, "/mnt/s.bin", 06755);
            REQUIRE(Files::SyncAll() == 0);
            const auto untouched = [&](const Usage& usage)
            {
                CHECK(usage.Unchanged());
                CHECK(ModeOf("/mnt/s.bin") == 06755);
                CHECK(OnMedium(volume, "s.bin").mode == 06755);
            };

            SECTION("a reader")
            {
                const uint64_t reader = OpenAs(&other.table, "/mnt/s.bin", OpenRead, user);
                REQUIRE_FALSE(User::IsSyscallError(reader));
                const Usage usage;
                REQUIRE(OpenAs(&tables.table, "/mnt/s.bin", OpenWrite, user) ==
                        User::SyscallErrorBusy);
                REQUIRE(OpenAs(&tables.table, "/mnt/s.bin", OpenWrite | OpenTruncate, Root()) ==
                        User::SyscallErrorBusy);
                untouched(usage);
            }
            SECTION("a running program")
            {
                Files::ProgramFile program;
                REQUIRE(program.Open("/mnt/s.bin", FeatherOS::Testing::Root()) == 0);
                const Usage usage;
                REQUIRE(OpenAs(&tables.table, "/mnt/s.bin", OpenWrite, user) ==
                        User::SyscallErrorBusy);
                untouched(usage);
            }
            SECTION("a descriptor table at its limit")
            {
                const User::ResourceLimits limits = {3, 1024};
                REQUIRE(Files::DescriptorLimits(&other.table, &limits, nullptr) == 0);
                const Usage usage;
                REQUIRE(OpenAs(&other.table, "/mnt/s.bin", OpenWrite, user) ==
                        User::SyscallErrorTooManyOpenFiles);
                untouched(usage);
            }
            SECTION("an exclusive create")
            {
                const Usage usage;
                REQUIRE(OpenAs(&tables.table, "/mnt/s.bin", OpenWrite | OpenCreate | OpenExclusive,
                               user) == User::SyscallErrorExists);
                untouched(usage);
            }
            SECTION("a read-only mount")
            {
                REQUIRE(Files::Remount("/mnt", Ro, FeatherOS::Testing::Root()) == 0);
                const Usage usage;
                REQUIRE(OpenAs(&tables.table, "/mnt/s.bin", OpenWrite, user) ==
                        User::SyscallErrorReadOnly);
                untouched(usage);
            }
            SECTION("a writer")
            {
                REQUIRE(Files::ChangeMode("/mnt/s.bin", 0755, 0, Root().Caller()) == 0);
                REQUIRE(Files::SyncAll() == 0);
                const uint64_t writer = OpenAs(&other.table, "/mnt/s.bin", OpenWrite, user);
                REQUIRE_FALSE(User::IsSyscallError(writer));
                REQUIRE(Files::SyncAll() == 0);
                const Usage usage;
                REQUIRE(OpenAs(&tables.table, "/mnt/s.bin", OpenWrite, Root()) ==
                        User::SyscallErrorBusy);
                CHECK(usage.Unchanged());
            }
        }
    }
}

TEST_CASE("T4 15: a device that fails in the clear fails the open and leaves no use behind",
          "[files][filesystem][security]")
{
    using namespace SetId;
    const WriteFailureGuard guard;
    for (const VolumeKind& kind : {Kinds[0], Kinds[2]})
    {
        DYNAMIC_SECTION(kind.name)
        {
            const Volume volume(kind);
            Tables tables;
            const Person user(1000, 100);
            Plant(&tables.table, "/mnt/s.bin", 06755, "bytes that stay");
            REQUIRE(Files::SyncAll() == 0);

            SECTION("writes fail")
            {
                writes_fail = true;
            }
            SECTION("flushes fail")
            {
                flushes_fail = true;
            }
            const uint64_t refused = OpenAs(&tables.table, "/mnt/s.bin", OpenWrite, user);
            REQUIRE(refused == User::SyscallErrorInputOutput);
            writes_fail = false;
            flushes_fail = false;
            // The use was undone: a reader (or a writer) gets in, and no byte changed.
            const uint64_t reader = OpenAs(&tables.table, "/mnt/s.bin", OpenRead, user);
            REQUIRE_FALSE(User::IsSyscallError(reader));
            REQUIRE(Files::Close(&tables.table, reader) == 0);
            REQUIRE(ReadWhole("/mnt/s.bin") == "bytes that stay");

            if (kind.core == FeatherDisk::Ext::Ext2Type)
            {
                // Stays rw; the next open settles the bits.
                const uint64_t writer = OpenAs(&tables.table, "/mnt/s.bin", OpenWrite, user);
                REQUIRE_FALSE(User::IsSyscallError(writer));
                REQUIRE(OnMedium(volume, "s.bin").mode == 0755);
                REQUIRE(Files::Close(&tables.table, writer) == 0);
            }
            else
            {
                // The journal aborted: the mount is read-only from now on.
                REQUIRE(OpenAs(&tables.table, "/mnt/s.bin", OpenWrite, user) ==
                        User::SyscallErrorReadOnly);
                REQUIRE(MountSource("/mnt") == "vda2 ext4 ro");
                REQUIRE(Files::Remount("/mnt", Ro, FeatherOS::Testing::Root()) == 0);
            }
        }
    }
}

TEST_CASE("T4 17: ChangeMode and ChangeOwner follow the rules of section 7",
          "[files][filesystem][security]")
{
    using namespace SetId;
    const Volume volume(Kinds[0]);
    Tables tables;
    const Person owner(1000, 100, 022, {200});
    const Person stranger(1001, 101);
    const auto change =
        [](const char* path, uint64_t mode, const Person& person, uint64_t flags = 0)
    { return Files::ChangeMode(path, mode, flags, person.Caller()); };
    const auto chown = [](const char* path, uint32_t user, uint32_t group, const Person& person,
                          uint64_t flags = 0)
    {
        return Files::ChangeOwner(path, user | (static_cast<uint64_t>(group) << 32), flags,
                                  person.Caller());
    };
    constexpr uint32_t Keep = User::KeepId;

    Plant(&tables.table, "/mnt/f.bin", 0644);
    REQUIRE(chown("/mnt/f.bin", 1000, 100, Root()) == 0);

    SECTION("who may")
    {
        REQUIRE(change("/mnt/f.bin", 0600, stranger) == User::SyscallErrorNotPermitted);
        REQUIRE(chown("/mnt/f.bin", Keep, 101, stranger) == User::SyscallErrorNotPermitted);
        REQUIRE(ModeOf("/mnt/f.bin") == 0644);
        REQUIRE(change("/mnt/f.bin", 0600, owner) == 0);
        REQUIRE(ModeOf("/mnt/f.bin") == 0600);
        REQUIRE(change("/mnt/f.bin", 0640, Root()) == 0);
        // The user: uid 0 only, or the owner naming itself.
        REQUIRE(chown("/mnt/f.bin", 1001, Keep, owner) == User::SyscallErrorNotPermitted);
        REQUIRE(chown("/mnt/f.bin", 1000, Keep, owner) == 0);
        // The group: one the owner is in, or anything for uid 0.
        REQUIRE(chown("/mnt/f.bin", Keep, 101, owner) == User::SyscallErrorNotPermitted);
        REQUIRE(chown("/mnt/f.bin", Keep, 200, owner) == 0);
        REQUIRE(StatusOf("/mnt/f.bin").group == 200);
        REQUIRE(chown("/mnt/f.bin", 1001, 101, Root()) == 0);
        REQUIRE(StatusOf("/mnt/f.bin").owner == 1001);
        REQUIRE(StatusOf("/mnt/f.bin").group == 101);
        // The new owner now.
        REQUIRE(change("/mnt/f.bin", 0600, owner) == User::SyscallErrorNotPermitted);
        REQUIRE(change("/mnt/f.bin", 0600, stranger) == 0);
    }
    SECTION("02000 needs a group the caller is in")
    {
        REQUIRE(change("/mnt/f.bin", 02755, owner) == 0);
        REQUIRE(ModeOf("/mnt/f.bin") == 02755);
        REQUIRE(chown("/mnt/f.bin", Keep, 200, Root()) == 0);
        REQUIRE(change("/mnt/f.bin", 02755, owner) == 0);
        REQUIRE(chown("/mnt/f.bin", Keep, 101, Root()) == 0);
        REQUIRE(change("/mnt/f.bin", 0755, owner) == 0);
        REQUIRE(change("/mnt/f.bin", 02755, owner) == User::SyscallErrorNotPermitted);
        REQUIRE(change("/mnt/f.bin", 04755, owner) == 0);
        REQUIRE(change("/mnt/f.bin", 06755, Root()) == 0);
        REQUIRE(ModeOf("/mnt/f.bin") == 06755);
    }
    SECTION("the arguments")
    {
        REQUIRE(change("/mnt/f.bin", 010000, Root()) == User::SyscallErrorInvalidArgument);
        REQUIRE(change("/mnt/f.bin", 0600, Root(), 2) == User::SyscallErrorInvalidArgument);
        REQUIRE(Files::ChangeOwner("/mnt/f.bin", 0, 2, Root().Caller()) ==
                User::SyscallErrorInvalidArgument);
        REQUIRE(change("/mnt/missing", 0600, Root()) == User::SyscallErrorNotFound);
        REQUIRE(chown("/mnt/missing", 0, 0, Root()) == User::SyscallErrorNotFound);
    }
    SECTION("both ids kept, and naming the present ones")
    {
        REQUIRE(change("/mnt/f.bin", 06755, Root()) == 0);
        const Usage usage;
        REQUIRE(chown("/mnt/f.bin", Keep, Keep, owner) == 0);
        REQUIRE(ModeOf("/mnt/f.bin") == 06755);
        REQUIRE(usage.Unchanged());
        REQUIRE(chown("/mnt/f.bin", 1000, 100, owner) == 0);
        REQUIRE(ModeOf("/mnt/f.bin") == 0755);
    }
    SECTION("directories and links")
    {
        REQUIRE(Files::MakeDirectory("/mnt/d", Root().Caller(), User::ModeGiven | 0755) == 0);
        REQUIRE(change("/mnt/d", 07777, Root()) == 0);
        REQUIRE(ModeOf("/mnt/d") == 01777);
        REQUIRE(Files::SymbolicLink("f.bin", "/mnt/l", Root().Caller()) == 0);
        REQUIRE(change("/mnt/l", 0600, Root(), User::ChangeNoFollow) ==
                User::SyscallErrorOperationNotSupported);
        // Without the flag the link is followed.
        REQUIRE(change("/mnt/l", 0600, Root()) == 0);
        REQUIRE(ModeOf("/mnt/f.bin") == 0600);
        REQUIRE(chown("/mnt/l", 1002, 102, Root(), User::ChangeNoFollow) == 0);
        User::FileStatus link{};
        REQUIRE(Files::LinkStat("/mnt/l", &link, FeatherOS::Testing::Root()) == 0);
        REQUIRE(link.owner == 1002);
        REQUIRE(StatusOf("/mnt/f.bin").owner == 1000);
    }
    SECTION("a set-ID bit added under a writer")
    {
        REQUIRE(Files::Link("/mnt/f.bin", "/mnt/hard", Root().Caller()) == 0);
        const uint64_t writer = OpenAs(&tables.table, "/mnt/f.bin", OpenWrite, owner);
        REQUIRE_FALSE(User::IsSyscallError(writer));
        const Usage usage;
        REQUIRE(change("/mnt/f.bin", 04755, Root()) == User::SyscallErrorBusy);
        REQUIRE(change("/mnt/hard", 02755, Root()) == User::SyscallErrorBusy);
        REQUIRE(change("/mnt/hard", 06755, Root()) == User::SyscallErrorBusy);
        REQUIRE(usage.Unchanged());
        REQUIRE(ModeOf("/mnt/f.bin") == 0644);
        // Other bits are fine, and so is a chown.
        REQUIRE(change("/mnt/hard", 0600, Root()) == 0);
        REQUIRE(change("/mnt/f.bin", 01600, Root()) == 0);
        REQUIRE(chown("/mnt/f.bin", 1000, 100, Root()) == 0);
        REQUIRE(Files::Close(&tables.table, writer) == 0);
        // Readers do not matter.
        const uint64_t reader = OpenAs(&tables.table, "/mnt/f.bin", OpenRead, owner);
        REQUIRE_FALSE(User::IsSyscallError(reader));
        REQUIRE(change("/mnt/f.bin", 06755, Root()) == 0);
        REQUIRE(ModeOf("/mnt/f.bin") == 06755);
        REQUIRE(Files::Close(&tables.table, reader) == 0);
    }
    SECTION("where nothing is stored")
    {
        REQUIRE(change("/mnt", 0700, Root()) == 0);
        REQUIRE(ModeOf("/mnt") == 0700);
        // The stranger below must be able to reach the file, to be refused by the owner rule.
        REQUIRE(change("/mnt", 0755, Root()) == 0);
        REQUIRE(change("/", 0700, Root()) == User::SyscallErrorNotPermitted);
        REQUIRE(chown("/", 0, 0, Root()) == User::SyscallErrorNotPermitted);
        // tmpfs stores them since S2b-1.
        REQUIRE(change("/tmp", 0700, Root()) == 0);
        REQUIRE(ModeOf("/tmp") == 0700);
        REQUIRE(change("/tmp", 01777, Root()) == 0);
        REQUIRE(change("/dev/null", 0600, Root()) == User::SyscallErrorNotPermitted);
        REQUIRE(change("/system", 0700, Root()) == User::SyscallErrorReadOnly);
        REQUIRE(change("/proc", 0700, Root()) == User::SyscallErrorReadOnly);
        REQUIRE(chown("/proc", 0, 0, Root()) == User::SyscallErrorReadOnly);
        REQUIRE(Files::Remount("/mnt", Ro, FeatherOS::Testing::Root()) == 0);
        REQUIRE(change("/mnt/f.bin", 0600, Root()) == User::SyscallErrorReadOnly);
        REQUIRE(chown("/mnt/f.bin", 0, 0, Root()) == User::SyscallErrorReadOnly);
        REQUIRE(change("/mnt/f.bin", 0600, stranger) == User::SyscallErrorNotPermitted);
    }
}

TEST_CASE("T12 6: the mode and the owner reach the medium in one write",
          "[files][filesystem][security]")
{
    using namespace SetId;
    const Volume volume(Kinds[0]);
    Tables tables;
    const WriteFailureGuard guard;
    // A crash after any write leaves the old three or the new three, never the new owner under
    // the old bits.
    for (uint32_t allowed = 0; allowed < 8; ++allowed)
    {
        const std::string name = "o" + std::to_string(allowed);
        const std::string path = "/mnt/" + name;
        Plant(&tables.table, path.c_str(), 06755, "payload", 0);
        REQUIRE(Files::SyncAll() == 0);
        uint32_t writes = 0;
        write_fails_at = [&](uint64_t) { return writes++ >= allowed; };
        Files::ChangeOwner(path.c_str(), 1000 | (uint64_t{100} << 32), 0, Root().Caller());
        write_fails_at = nullptr;
        const MediumNode node = OnMedium(volume, name.c_str());
        REQUIRE(node.found);
        const bool old_three = node.owner == 0 && node.group == 0 && node.mode == 06755;
        const bool new_three = node.owner == 1000 && node.group == 100 && node.mode == 0755;
        INFO("writes allowed " << allowed << " owner " << node.owner << " mode " << node.mode);
        REQUIRE((old_three || new_three));
    }
}

TEST_CASE("T4 18: a created file, directory and link have their owner, group and mode",
          "[files][filesystem][security]")
{
    using namespace SetId;
    for (const VolumeKind& kind : Kinds)
    {
        DYNAMIC_SECTION(kind.name)
        {
            Volume volume(kind);
            Tables tables;
            const Person user(1000, 100, 027);
            REQUIRE(Files::ChangeMode("/mnt", 0777, 0, Root().Caller()) == 0);

            const uint64_t plain =
                OpenAs(&tables.table, "/mnt/plain", OpenWrite | OpenCreate, user);
            REQUIRE_FALSE(User::IsSyscallError(plain));
            REQUIRE(Files::Close(&tables.table, plain) == 0);
            const uint64_t given = OpenAs(&tables.table, "/mnt/given", OpenWrite | OpenCreate, user,
                                          User::ModeGiven | 04755);
            REQUIRE_FALSE(User::IsSyscallError(given));
            REQUIRE(Files::Close(&tables.table, given) == 0);
            const uint64_t zero =
                OpenAs(&tables.table, "/mnt/zero", OpenWrite | OpenCreate, user, User::ModeGiven);
            REQUIRE_FALSE(User::IsSyscallError(zero));
            REQUIRE(Files::Close(&tables.table, zero) == 0);
            REQUIRE(Files::MakeDirectory("/mnt/dir", user.Caller()) == 0);
            REQUIRE(Files::MakeDirectory("/mnt/dir2", user.Caller(), User::ModeGiven | 01777) == 0);
            REQUIRE(Files::SymbolicLink("plain", "/mnt/link", user.Caller()) == 0);
            // The same name again, exclusively.
            REQUIRE(OpenAs(&tables.table, "/mnt/plain", OpenWrite | OpenCreate | OpenExclusive,
                           user) == User::SyscallErrorExists);
            REQUIRE(OpenAs(&tables.table, "/mnt/link", OpenWrite | OpenCreate | OpenExclusive,
                           user) == User::SyscallErrorExists);
            REQUIRE(OpenAs(&tables.table, "/mnt/dir", OpenWrite | OpenCreate | OpenExclusive,
                           user) == User::SyscallErrorExists);

            struct Expect
            {
                const char* name;
                uint32_t mode;
                bool link;
            };
            const Expect expected[] = {
                {"plain", 0640, false}, {"given", 0750, false}, {"zero", 0, false},
                {"dir", 0750, false},   {"dir2", 0750, false},  {"link", 0777, true},
            };
            REQUIRE(Files::SyncAll() == 0);
            for (const Expect& expect : expected)
            {
                const std::string path = std::string("/mnt/") + expect.name;
                User::FileStatus status{};
                REQUIRE((expect.link
                             ? Files::LinkStat(path.c_str(), &status, FeatherOS::Testing::Root())
                             : Files::Stat(path.c_str(), &status, FeatherOS::Testing::Root())) ==
                        0);
                INFO(expect.name);
                REQUIRE(status.owner == 1000);
                REQUIRE(status.group == 100);
                REQUIRE((status.mode & User::ModePermissionMask) == expect.mode);
                const MediumNode node = OnMedium(volume, expect.name);
                REQUIRE(node.owner == 1000);
                REQUIRE(node.group == 100);
                REQUIRE(node.mode == expect.mode);
            }
            // Old programs: no mode means 0666 and 0777, under the mask.
            const Person old(0, 0, 022);
            const uint64_t legacy =
                OpenAs(&tables.table, "/mnt/legacy", OpenWrite | OpenCreate, old);
            REQUIRE_FALSE(User::IsSyscallError(legacy));
            REQUIRE(Files::Close(&tables.table, legacy) == 0);
            REQUIRE(Files::MakeDirectory("/mnt/legacy-dir", old.Caller()) == 0);
            REQUIRE(ModeOf("/mnt/legacy") == 0644);
            REQUIRE(ModeOf("/mnt/legacy-dir") == 0755);
            // The kernel's own callers: no mask.
            const uint64_t kernel = Files::Open(&tables.table, "/mnt/kernel",
                                                OpenWrite | OpenCreate, FeatherOS::Testing::Root());
            REQUIRE_FALSE(User::IsSyscallError(kernel));
            REQUIRE(Files::Close(&tables.table, kernel) == 0);
            REQUIRE(ModeOf("/mnt/kernel") == 0666);
            REQUIRE(StatusOf("/mnt/kernel").owner == 0);

            Files::CloseAll(&tables.table);
            REQUIRE(volume.Unmount());
#if defined(FEATHEROS_DEBUGFS)
            for (const Expect& expect : expected)
            {
                char text[96];
                std::snprintf(text, sizeof(text), "Mode:%04o User:1000 Group:100 ", expect.mode);
                INFO(expect.name);
                REQUIRE(DebugfsOwnerAndMode(volume, expect.name) == text);
            }
#endif
            REQUIRE(CleanWithE2fsck(volume.start));
        }
    }
}

TEST_CASE("T4 18: the mode argument and the new flags are checked", "[files][filesystem][security]")
{
    using namespace SetId;
    const Volume volume(Kinds[0]);
    Tables tables;
    const uint64_t create = OpenWrite | OpenCreate;
    REQUIRE(OpenAs(&tables.table, "/mnt/new-a", create, Root(), 0644) ==
            User::SyscallErrorInvalidArgument);
    REQUIRE(OpenAs(&tables.table, "/mnt/new-a", create, Root(), User::ModeGiven | 010000) ==
            User::SyscallErrorInvalidArgument);
    REQUIRE(OpenAs(&tables.table, "/mnt/new-a", create, Root(), User::ModeGiven << 1) ==
            User::SyscallErrorInvalidArgument);
    REQUIRE(OpenAs(&tables.table, "/mnt/new-a", OpenWrite | OpenExclusive, Root()) ==
            User::SyscallErrorInvalidArgument);
    REQUIRE(OpenAs(&tables.table, "/mnt/new-a", create | (1U << 11), Root()) ==
            User::SyscallErrorInvalidArgument);
    REQUIRE(Files::MakeDirectory("/mnt/new-d", Root().Caller(), 0755) ==
            User::SyscallErrorInvalidArgument);
    REQUIRE(Files::MakeDirectory("/mnt/new-d", Root().Caller(), User::ModeGiven | 010000) ==
            User::SyscallErrorInvalidArgument);
    User::FileStatus status{};
    REQUIRE(Files::Stat("/mnt/new-a", &status, FeatherOS::Testing::Root()) ==
            User::SyscallErrorNotFound);
    REQUIRE(Files::Stat("/mnt/new-d", &status, FeatherOS::Testing::Root()) ==
            User::SyscallErrorNotFound);
    // Exclusive on devices, directories and the like.
    REQUIRE(OpenAs(&tables.table, "/dev/null", create | OpenExclusive, Root()) ==
            User::SyscallErrorExists);
    REQUIRE(OpenAs(&tables.table, "/mnt", create | OpenExclusive, Root()) ==
            User::SyscallErrorExists);
    REQUIRE(Files::SymbolicLink("nowhere", "/mnt/dangling", Root().Caller()) == 0);
    REQUIRE(OpenAs(&tables.table, "/mnt/dangling", create | OpenExclusive, Root()) ==
            User::SyscallErrorExists);
    REQUIRE(OpenAs(&tables.table, "/mnt/dangling", create | OpenExclusive | User::OpenNoFollow,
                   Root()) == User::SyscallErrorExists);
    REQUIRE(Files::Stat("/mnt/nowhere", &status, FeatherOS::Testing::Root()) ==
            User::SyscallErrorNotFound);
    // Without the flag, create follows the link, as before.
    const uint64_t followed = OpenAs(&tables.table, "/mnt/dangling", create, Root());
    REQUIRE_FALSE(User::IsSyscallError(followed));
    REQUIRE(Files::Close(&tables.table, followed) == 0);
    REQUIRE(Files::Stat("/mnt/nowhere", &status, FeatherOS::Testing::Root()) == 0);
}

TEST_CASE("T4 19: a descriptor opened by a user stops at the reserve, one opened by uid 0 does not",
          "[files][filesystem][security]")
{
    using namespace SetId;
    for (const VolumeKind& kind : {Kinds[0], Kinds[2]})
    {
        DYNAMIC_SECTION(kind.name)
        {
            const Volume volume(kind);
            Tables tables;
            Tables borrowed;
            const Person user(1000, 100);
            REQUIRE(Files::ChangeMode("/mnt", 0777, 0, Root().Caller()) == 0);
            const uint64_t reserved = [&]
            {
                const uint8_t* superblock = disk[volume.start + 2].data();
                return uint64_t{superblock[8]} | (uint64_t{superblock[9]} << 8) |
                       (uint64_t{superblock[10]} << 16) | (uint64_t{superblock[11]} << 24);
            }();
            REQUIRE(reserved > 0);
            FeatherOS::Filesystem::CoreDriver* const driver =
                FeatherOS::Filesystem::Drivers::VolumeOf(VFS::MountedAt("/mnt"));
            REQUIRE(driver != nullptr);
            const auto free_blocks = [&]
            {
                FeatherDisk::VolumeStatistics statistics{};
                REQUIRE(driver->Statistics(&statistics));
                return statistics.free_blocks;
            };

            const uint64_t user_file =
                OpenAs(&tables.table, "/mnt/user.fill", OpenWrite | OpenCreate, user);
            REQUIRE_FALSE(User::IsSyscallError(user_file));
            const uint64_t root_file =
                OpenAs(&tables.table, "/mnt/root.fill", OpenWrite | OpenCreate, Root());
            REQUIRE_FALSE(User::IsSyscallError(root_file));
            // Opened by uid 0, passed to a user's table: still uid 0's right.
            Files::OpenFile* passed = nullptr;
            REQUIRE(Files::Pin(&tables.table, root_file, &passed) == 0);
            const uint64_t borrowed_file = Files::Install(&borrowed.table, passed, 0);
            REQUIRE_FALSE(User::IsSyscallError(borrowed_file));

            const std::string chunk(16 * 1024, 'f');
            uint64_t stopped = 0;
            for (int guard = 0; guard < 2000 && stopped == 0; ++guard)
            {
                const uint64_t written =
                    Files::Write(&tables.table, user_file, chunk.data(), chunk.size());
                if (User::IsSyscallError(written))
                {
                    stopped = written;
                }
                else if (written != chunk.size())
                {
                    stopped = 1;
                }
            }
            REQUIRE(stopped != 0);
            REQUIRE(free_blocks() >= reserved);
            REQUIRE(free_blocks() <= reserved + 2);
            // A further write of the user's finds nothing.
            REQUIRE(Files::Write(&tables.table, user_file, chunk.data(), chunk.size()) !=
                    chunk.size());
            REQUIRE(free_blocks() >= reserved);

            REQUIRE(Files::Write(&tables.table, root_file, chunk.data(), 4096) == 4096);
            REQUIRE(free_blocks() < reserved);
            const uint64_t before = free_blocks();
            REQUIRE(Files::Write(&borrowed.table, borrowed_file, chunk.data(), 4096) == 4096);
            REQUIRE(free_blocks() < before);
            // Overwriting what exists needs no block, for anyone.
            REQUIRE(Files::Seek(&tables.table, user_file, 0, User::SeekFromStart) == 0);
            REQUIRE(Files::Write(&tables.table, user_file, chunk.data(), 4096) == 4096);
        }
    }
}

#endif

TEST_CASE(
    "T12 7: a volume mounted with an owner reports it with fixed modes and stores nothing new",
    "[files][filesystem][security][mount]")
{
    using namespace SetId;
    for (const VolumeKind& kind : Kinds)
    {
        DYNAMIC_SECTION(kind.name)
        {
            Volume volume(kind);
            Tables tables;
            Plant(&tables.table, "/mnt/p.bin", 04755);
            REQUIRE(Files::MakeDirectory("/mnt/d", Root().Caller()) == 0);
            volume.MountAgain({.owned = true, .owner = 1234});

            const User::FileStatus file = StatusOf("/mnt/p.bin");
            REQUIRE(file.owner == 1234);
            REQUIRE(file.group == 1234);
            REQUIRE(file.mode == (User::ModeRegular | 0600));
            const User::FileStatus directory = StatusOf("/mnt/d");
            REQUIRE(directory.owner == 1234);
            REQUIRE(directory.mode == (User::ModeDirectory | 0700));
            REQUIRE(StatusOf("/mnt").mode == (User::ModeDirectory | 0700));

            // Nothing is stored: not even uid 0 changes an owner or a mode.
            REQUIRE(Files::ChangeMode("/mnt/p.bin", 0777, 0, Root().Caller()) ==
                    User::SyscallErrorNotPermitted);
            REQUIRE(Files::ChangeOwner("/mnt/p.bin", 0, 0, Root().Caller()) ==
                    User::SyscallErrorNotPermitted);

            const Person owner(1234, 1234);
            const Person stranger(1000, 100);
            const uint64_t reader = OpenAs(&tables.table, "/mnt/p.bin", OpenRead, owner);
            REQUIRE_FALSE(User::IsSyscallError(reader));
            REQUIRE(Files::Close(&tables.table, reader) == 0);
            REQUIRE(OpenAs(&tables.table, "/mnt/p.bin", OpenRead, stranger) ==
                    User::SyscallErrorAccessDenied);
            REQUIRE(Files::Access("/mnt/p.bin", User::AccessExecute, owner.Caller()) == 0);

            const uint64_t writer = OpenAs(&tables.table, "/mnt/p.bin", OpenWrite, owner);
            REQUIRE_FALSE(User::IsSyscallError(writer));
            REQUIRE(Files::Close(&tables.table, writer) == 0);
            const uint64_t created = OpenAs(&tables.table, "/mnt/new", OpenWrite | OpenCreate,
                                            owner, User::ModeGiven | 0777);
            REQUIRE_FALSE(User::IsSyscallError(created));
            REQUIRE(Files::Close(&tables.table, created) == 0);
            REQUIRE(Files::MakeDirectory("/mnt/newdir", owner.Caller(), User::ModeGiven | 0777) ==
                    0);
            REQUIRE(Files::SyncAll() == 0);

            const MediumNode planted = OnMedium(volume, "p.bin");
            REQUIRE(planted.owner == 1000);
            REQUIRE(planted.mode == 04755);
            const MediumNode made = OnMedium(volume, "new");
            REQUIRE(made.owner == 0);
            REQUIRE(made.group == 0);
            REQUIRE(made.mode == 0644);
            const MediumNode made_directory = OnMedium(volume, "newdir");
            REQUIRE(made_directory.owner == 0);
            REQUIRE(made_directory.mode == 0755);

            // A plain mount shows what is stored again.
            volume.MountAgain({});
            REQUIRE(StatusOf("/mnt/p.bin").owner == 1000);
            REQUIRE(StatusOf("/mnt/p.bin").mode == (User::ModeRegular | 04755));
        }
    }
}

TEST_CASE("T4 20: a squashed volume's links that leave it are not followed, uid 0 included",
          "[files][filesystem][security][mount]")
{
    using namespace SetId;
    Volume volume(Kinds[0]);
    Tables tables;
    Plant(&tables.table, "/mnt/target", 0644);
    REQUIRE(Files::MakeDirectory("/mnt/d", Root().Caller()) == 0);
    REQUIRE(Files::SymbolicLink("/system", "/mnt/absolute", Root().Caller()) == 0);
    REQUIRE(Files::SymbolicLink("../target", "/mnt/d/up", Root().Caller()) == 0);
    REQUIRE(Files::SymbolicLink("target", "/mnt/inside", Root().Caller()) == 0);
    REQUIRE(Files::SymbolicLink("d/./sub..", "/mnt/dots", Root().Caller()) == 0);
    REQUIRE(Files::CheckDirectory("/mnt/absolute", Root().Caller()) == 0);

    SECTION("plain mount follows them")
    {
        User::FileStatus status{};
        REQUIRE(Files::Stat("/mnt/d/up", &status, Root().Caller()) == 0);
    }

    SECTION("owned mount refuses absolute and ..")
    {
        volume.MountAgain({.owned = true, .owner = 1234});
        const Person owner(1234, 1234);
        User::FileStatus status{};
        REQUIRE(Files::CheckDirectory("/mnt/absolute", Root().Caller()) ==
                User::SyscallErrorAccessDenied);
        REQUIRE(Files::CheckDirectory("/mnt/absolute", owner.Caller()) ==
                User::SyscallErrorAccessDenied);
        REQUIRE(Files::Stat("/mnt/d/up", &status, Root().Caller()) ==
                User::SyscallErrorAccessDenied);
        REQUIRE(Files::Stat("/mnt/inside", &status, owner.Caller()) == 0);
        REQUIRE(status.size == 7);
        REQUIRE(Files::Stat("/mnt/dots", &status, owner.Caller()) !=
                User::SyscallErrorAccessDenied);
    }
}

TEST_CASE(
    "T4 21: a remount sets noexec and setuid as given, a mount takes them, and the squash stays",
    "[files][filesystem][security][mount]")
{
    using namespace SetId;
    using FeatherOS::Filesystem::MountMode;
    using FeatherOS::VFS::MountFlags;
    using FeatherOS::VFS::MountResult;
    Volume volume(Kinds[0]);
    Tables tables;
    Plant(&tables.table, "/mnt/p.bin", 04755);
    const auto remount = [](const MountFlags* flags)
    { return Files::Remount("/mnt", MountMode::ReadWrite, FeatherOS::Testing::Root(), flags); };
    const auto flags_of = [](const char* point)
    {
        FeatherOS::Procfs::MountStatus status{};
        for (uint32_t index = 0; VFS::DescribeMount(index, &status); ++index)
        {
            if (std::string(point) == status.point)
            {
                return status;
            }
        }
        FAIL("no such mount");
        return status;
    };
    REQUIRE_FALSE(VFS::IsNoExecute("/mnt/p.bin"));
    REQUIRE_FALSE(VFS::IsSetuid("/mnt/p.bin"));

    SECTION("a remount sets both as given")
    {
        const MountFlags both{.no_execute = true, .setuid = true};
        REQUIRE(remount(&both) == 0);
        REQUIRE(VFS::IsNoExecute("/mnt/p.bin"));
        REQUIRE(VFS::IsSetuid("/mnt/p.bin"));
        REQUIRE(flags_of("/mnt").no_execute);
        REQUIRE(flags_of("/mnt").setuid);
        REQUIRE(Files::Access("/mnt/p.bin", User::AccessExecute, Root().Caller()) ==
                User::SyscallErrorAccessDenied);

        REQUIRE(remount(nullptr) == 0);
        REQUIRE(VFS::IsNoExecute("/mnt/p.bin"));
        REQUIRE(VFS::IsSetuid("/mnt/p.bin"));

        const MountFlags noexec{.no_execute = true};
        REQUIRE(remount(&noexec) == 0);
        REQUIRE(VFS::IsNoExecute("/mnt/p.bin"));
        REQUIRE_FALSE(VFS::IsSetuid("/mnt/p.bin"));

        const MountFlags none{};
        REQUIRE(remount(&none) == 0);
        REQUIRE_FALSE(VFS::IsNoExecute("/mnt/p.bin"));
        REQUIRE_FALSE(VFS::IsSetuid("/mnt/p.bin"));
        REQUIRE(Files::Access("/mnt/p.bin", User::AccessExecute, Root().Caller()) == 0);
    }

    SECTION("a refused remount changes no flag")
    {
        const MountFlags owned{.no_execute = true, .owned = true, .owner = 7};
        REQUIRE(remount(&owned) == User::SyscallErrorInvalidArgument);
        REQUIRE_FALSE(VFS::IsNoExecute("/mnt/p.bin"));
        REQUIRE_FALSE(StatusOf("/mnt/p.bin").owner == 7);
    }

    SECTION("a mount takes them")
    {
        volume.MountAgain({.no_execute = true, .setuid = true});
        REQUIRE(VFS::IsNoExecute("/mnt/p.bin"));
        REQUIRE(VFS::IsSetuid("/mnt/p.bin"));
        REQUIRE(StatusOf("/mnt/p.bin").owner == 1000);
        REQUIRE(VFS::Unmount("/mnt") == MountResult::Done);
        REQUIRE(VFS::Mount(Kinds[0].type, "vda2", "/mnt") == MountResult::Done);
        REQUIRE_FALSE(VFS::IsNoExecute("/mnt/p.bin"));
        REQUIRE_FALSE(VFS::IsSetuid("/mnt/p.bin"));
    }

    SECTION("setuid needs an ext volume that is not squashed")
    {
        REQUIRE(VFS::Unmount("/mnt") == MountResult::Done);
        REQUIRE(VFS::Mount(Kinds[0].type, "vda2", "/mnt", MountMode::ReadWrite,
                           {.setuid = true, .owned = true, .owner = 5}) == MountResult::Invalid);
        REQUIRE(VFS::Mount(Kinds[0].type, "vda2", "/mnt") == MountResult::Done);
        REQUIRE(StatusOf("/mnt/p.bin").owner == 1000);

        volume.MountAgain({.no_execute = true, .owned = true, .owner = 1234});
        const MountFlags setuid{.setuid = true};
        REQUIRE(remount(&setuid) == User::SyscallErrorInvalidArgument);
        REQUIRE_FALSE(VFS::IsSetuid("/mnt/p.bin"));
        const MountFlags exec{};
        REQUIRE(remount(&exec) == 0);
        REQUIRE_FALSE(VFS::IsNoExecute("/mnt/p.bin"));
        REQUIRE(StatusOf("/mnt/p.bin").owner == 1234);
        REQUIRE(flags_of("/mnt").owned);
        REQUIRE(flags_of("/mnt").owner == 1234);
    }

    SECTION("tmpfs takes noexec, not setuid")
    {
        const MountFlags noexec{.no_execute = true};
        REQUIRE(Files::Remount("/tmp", MountMode::ReadWrite, FeatherOS::Testing::Root(), &noexec) ==
                0);
        REQUIRE(VFS::IsNoExecute("/tmp/x"));
        const MountFlags setuid{.setuid = true};
        REQUIRE(Files::Remount("/tmp", MountMode::ReadWrite, FeatherOS::Testing::Root(), &setuid) ==
                User::SyscallErrorInvalidArgument);
        REQUIRE(VFS::IsNoExecute("/tmp/x"));
        const MountFlags none{};
        REQUIRE(Files::Remount("/tmp", MountMode::ReadWrite, FeatherOS::Testing::Root(), &none) ==
                0);
        REQUIRE_FALSE(VFS::IsNoExecute("/tmp/x"));
    }
}

TEST_CASE(
    "T12 8: a FAT16 volume mounted with an owner reports it with fixed modes, setuid is refused",
    "[files][filesystem][security][mount]")
{
    namespace User = FeatherOS::User;
    using FeatherOS::Filesystem::MountMode;
    using FeatherOS::VFS::MountResult;
    MakeFat16Disk("shared contents");
    uint8_t* mbr = disk[0].data();
    std::memcpy(mbr + 446 + 16, mbr + 446, 16);
    REQUIRE(FeatherOS::VFS::MountBlockDevice());
    REQUIRE(FeatherOS::VFS::Mount("fat16", "vda2", "/b", MountMode::ReadWrite, {.setuid = true}) ==
            MountResult::Invalid);
    REQUIRE(FeatherOS::VFS::Mount("fat16", "vda2", "/b", MountMode::ReadWrite,
                                  {.owned = true, .owner = 0xFFFFFFFFU}) == MountResult::Invalid);
    REQUIRE(FeatherOS::VFS::Mount("fat16", "vda2", "/b", MountMode::ReadWrite,
                                  {.no_execute = true, .owned = true, .owner = 1234}) ==
            MountResult::Done);

    User::FileStatus plain{};
    REQUIRE(FeatherOS::Files::Stat("/BLOCK.TXT", &plain, FeatherOS::Testing::Root()) == 0);
    REQUIRE(plain.owner == 0);
    REQUIRE(plain.mode == (User::ModeRegular | 0644));
    User::FileStatus owned{};
    REQUIRE(FeatherOS::Files::Stat("/b/BLOCK.TXT", &owned, FeatherOS::Testing::Root()) == 0);
    REQUIRE(owned.owner == 1234);
    REQUIRE(owned.group == 1234);
    REQUIRE(owned.mode == (User::ModeRegular | 0600));
    REQUIRE(FeatherOS::VFS::IsSquashed("/b/BLOCK.TXT"));
    REQUIRE(FeatherOS::VFS::IsNoExecute("/b/BLOCK.TXT"));
    REQUIRE_FALSE(FeatherOS::VFS::IsNoExecute("/BLOCK.TXT"));
    REQUIRE(FeatherOS::VFS::Unmount("/b") == MountResult::Done);
}

namespace
{

namespace SetIdSpawn
{

std::function<void()> on_program_opened;

void PauseHook(const char* point)
{
    if (std::strcmp(point, "program.opened") == 0 && on_program_opened)
    {
        on_program_opened();
    }
}

struct HookGuard
{
    HookGuard()
    {
        FeatherOS::Files::Testing::SetPauseHook(PauseHook);
    }
    ~HookGuard()
    {
        FeatherOS::Files::Testing::SetPauseHook(nullptr);
        on_program_opened = nullptr;
    }
    HookGuard(const HookGuard&) = delete;
    HookGuard& operator=(const HookGuard&) = delete;
};

} // namespace SetIdSpawn

} // namespace

TEST_CASE("T5 7: a program's mode, owner and bytes are those of the node Open found, whatever "
          "happens to its name afterwards",
          "[files][filesystem][security][spawn][setid][concurrency]")
{
    using namespace SetId;
    Volume volume(Kinds[0]);
    volume.MountAgain({.setuid = true});
    Tables tables;
    Plant(&tables.table, "/mnt/p.bin", 04755, "original bytes", 0);
    Plant(&tables.table, "/mnt/other.bin", 0755, "replacement", 0);
    const Person caller(1000, 100);
    const SetIdSpawn::HookGuard guard;

    std::vector<uint64_t> results;
    SetIdSpawn::on_program_opened = [&]
    {
        std::thread other(
            [&]
            {
                results.push_back(Files::ChangeMode("/mnt/p.bin", 0755, 0, Root().Caller()));
                results.push_back(Files::ChangeOwner("/mnt/p.bin", 1000 | (uint64_t{100} << 32),
                                                     0, Root().Caller()));
                results.push_back(OpenAs(&tables.table, "/mnt/p.bin", User::OpenWrite, Root()));
                results.push_back(Files::Rename("/mnt/other.bin", "/mnt/p.bin", Root().Caller()));
            });
        other.join();
    };
    Files::ProgramFile program;
    REQUIRE(program.Open("/mnt/p.bin", caller.Caller()) == 0);
    REQUIRE(results.size() == 4);
    CHECK(results[0] == 0);
    CHECK(results[1] == 0);
    CHECK(results[2] == User::SyscallErrorBusy);
    CHECK(results[3] == User::SyscallErrorBusy);
    CHECK(ModeOf("/mnt/p.bin") == 0755);

    const Security::ProgramNode& node = program.Program();
    CHECK(node.mode == (User::ModeRegular | 04755));
    CHECK(node.owner == 0);
    CHECK(node.group == 0);
    CHECK(node.set_id_volume);
    std::string bytes(14, '\0');
    REQUIRE(program.ReadAt(0, bytes.data(), bytes.size()));
    CHECK(bytes == "original bytes");

    Security::Fields fields{};
    fields.user = fields.real_user = fields.saved_user = 1000;
    fields.group = fields.real_group = fields.saved_group = 100;
    fields.permitted = fields.base = User::RightsAll;
    const Security::Snapshot spawner(Security::Create(fields));
    REQUIRE(spawner);
    const Security::SetIdResult result = Security::WithBits(*spawner, node, false);
    const Security::Snapshot child(result.derived.credentials);
    REQUIRE(child);
    CHECK(result.reset);
    CHECK(child->user == 0);
    CHECK(child->saved_user == 0);
    CHECK(child->real_user == 1000);
}

TEST_CASE("S3c-2 1: the set-ID volume flag follows the mount's setuid flag, the squash and the "
          "initramfs",
          "[files][filesystem][security][spawn][setid]")
{
    using namespace SetId;
    SECTION("an ext mount")
    {
        Volume volume(Kinds[0]);
        Tables tables;
        Plant(&tables.table, "/mnt/p.bin", 04755, "payload", 0);
        const auto honours = [&]
        {
            Files::ProgramFile program;
            REQUIRE(program.Open("/mnt/p.bin", Root().Caller()) == 0);
            return program.Program().set_id_volume;
        };
        CHECK_FALSE(honours());
        const VFS::MountFlags setuid{.setuid = true};
        REQUIRE(Files::Remount("/mnt", FeatherOS::Filesystem::MountMode::ReadWrite,
                               FeatherOS::Testing::Root(), &setuid) == 0);
        CHECK(honours());
        const VFS::MountFlags noexec{.no_execute = true};
        REQUIRE(Files::Remount("/mnt", FeatherOS::Filesystem::MountMode::ReadWrite,
                               FeatherOS::Testing::Root(), &noexec) == 0);
        Files::ProgramFile refused;
        CHECK(User::IsSyscallError(refused.Open("/mnt/p.bin", Root().Caller())));
    }
    SECTION("a squashed ext mount")
    {
        Volume volume(Kinds[0]);
        Tables tables;
        Plant(&tables.table, "/mnt/p.bin", 04755, "payload", 1000);
        volume.MountAgain({.owned = true, .owner = 1000});
        Files::ProgramFile program;
        REQUIRE(program.Open("/mnt/p.bin", Person(1000, 1000).Caller()) == 0);
        CHECK_FALSE(program.Program().set_id_volume);
        CHECK(program.Program().owner == 1000);
    }
    SECTION("the initramfs")
    {
        const std::vector<uint8_t> archive = MakeTarArchiveWithModes({
            {"system/sudo", "s", 04755, 1000},
            {"system/group", "g", 02755},
            {"system/ls", "l", 0755},
        });
        REQUIRE(FeatherOS::Initramfs::Mount(archive.data(), archive.size()));
        const auto node_of = [](const char* path)
        {
            Files::ProgramFile program;
            REQUIRE(program.Open(path, Root().Caller()) == 0);
            return program.Program();
        };
        const Security::ProgramNode sudo = node_of("/system/sudo");
        CHECK(sudo.mode == (User::ModeRegular | 04555));
        CHECK(sudo.owner == 0);
        CHECK(sudo.group == 0);
        CHECK(sudo.set_id_volume);
        CHECK(node_of("/system/group").mode == (User::ModeRegular | 02555));
        CHECK(node_of("/system/ls").mode == (User::ModeRegular | 0555));
    }
    SECTION("a tmpfs file")
    {
        Tables tables;
        const uint64_t file = Files::Open(&tables.table, "/tmp/run", User::OpenWrite | User::OpenCreate,
                                          Root().Caller(), nullptr, User::ModeGiven | 0755);
        REQUIRE_FALSE(User::IsSyscallError(file));
        REQUIRE(Files::Write(&tables.table, file, "x", 1) == 1);
        REQUIRE(Files::Close(&tables.table, file) == 0);
        {
            Files::ProgramFile program;
            REQUIRE(program.Open("/tmp/run", Root().Caller()) == 0);
            CHECK_FALSE(program.Program().set_id_volume);
        }
        REQUIRE(Files::Remove("/tmp/run", Root().Caller()) == 0);
    }
}

namespace
{

struct FramebufferPresent
{
    FramebufferPresent()
    {
        FeatherOS::Devices::SetFramebuffer(true);
    }
    ~FramebufferPresent()
    {
        FeatherOS::Devices::SetFramebuffer(false);
    }
    FramebufferPresent(const FramebufferPresent&) = delete;
    FramebufferPresent& operator=(const FramebufferPresent&) = delete;
};

struct DevicesUnmounted
{
    DevicesUnmounted()
    {
        REQUIRE(FeatherOS::VFS::Unmount("/dev") == FeatherOS::VFS::MountResult::Done);
    }
    ~DevicesUnmounted()
    {
        CHECK(FeatherOS::VFS::Mount("devfs", "devfs", "/dev") ==
              FeatherOS::VFS::MountResult::Done);
    }
    DevicesUnmounted(const DevicesUnmounted&) = delete;
    DevicesUnmounted& operator=(const DevicesUnmounted&) = delete;
};

} // namespace

TEST_CASE("S3c-2 2: InheritSetId keeps 0 to 2 below the bound, fills the rest with /dev/null and "
          "resets the limits",
          "[files][filesystem][security][spawn][setid]")
{
    namespace Files = FeatherOS::Files;
    namespace User = FeatherOS::User;
    Files::Table parent{};
    REQUIRE(Files::OpenConsole(&parent, nullptr));
    const User::ResourceLimits tight = {4, 8};
    REQUIRE(Files::DescriptorLimits(&parent, &tight, nullptr) == 0);
    const uint64_t extra =
        Files::Open(&parent, "/tmp/inherit-probe", User::OpenWrite | User::OpenCreate,
                    FeatherOS::Testing::Root());
    REQUIRE_FALSE(User::IsSyscallError(extra));

    const auto file_at = [](const Files::Table& table, uint32_t descriptor)
    { return descriptor < table.capacity ? table.slots[descriptor].file : nullptr; };

    SECTION("all three present")
    {
        Files::Table child{};
        REQUIRE(Files::InheritSetId(&child, &parent, Files::InheritAll) == 0);
        for (uint32_t descriptor = 0; descriptor < 3; ++descriptor)
        {
            CHECK(file_at(child, descriptor) == file_at(parent, descriptor));
        }
        CHECK(file_at(child, static_cast<uint32_t>(extra)) == nullptr);
        CHECK(child.soft_limit == User::DefaultDescriptorLimit);
        CHECK(child.hard_limit == User::MaximumDescriptorLimit);
        Files::CloseAll(&child);
    }
    SECTION("closed ones and a bound of 1")
    {
        REQUIRE(Files::Close(&parent, 0) == 0);
        REQUIRE(Files::Close(&parent, 2) == 0);
        Files::Table child{};
        REQUIRE(Files::InheritSetId(&child, &parent, Files::InheritAll) == 0);
        CHECK(file_at(child, 0) != nullptr);
        CHECK(file_at(child, 0) != file_at(parent, 0));
        CHECK(file_at(child, 1) == file_at(parent, 1));
        CHECK(file_at(child, 2) != nullptr);
        Files::CloseAll(&child);

        Files::Table bounded{};
        REQUIRE(Files::InheritSetId(&bounded, &parent, 1) == 0);
        CHECK(file_at(bounded, 0) != nullptr);
        CHECK(file_at(bounded, 1) != nullptr);
        CHECK(file_at(bounded, 1) != file_at(parent, 1));
        CHECK(file_at(bounded, 2) != nullptr);
        Files::CloseAll(&bounded);
    }
    SECTION("a bound of 0 gives three /dev/null")
    {
        Files::Table child{};
        REQUIRE(Files::InheritSetId(&child, &parent, 0) == 0);
        for (uint32_t descriptor = 0; descriptor < 3; ++descriptor)
        {
            CHECK(file_at(child, descriptor) != nullptr);
            CHECK(file_at(child, descriptor) != file_at(parent, descriptor));
        }
        Files::CloseAll(&child);
    }
    SECTION("close-on-exec descriptors at 0 to 2 are not passed on and /dev/null stands in")
    {
        REQUIRE(Files::DescriptorFlags(&parent, 1, true, User::DescriptorCloseOnExec) ==
                User::DescriptorCloseOnExec);
        Files::Table child{};
        REQUIRE(Files::InheritSetId(&child, &parent, Files::InheritAll) == 0);
        CHECK(file_at(child, 0) == file_at(parent, 0));
        CHECK(file_at(child, 1) != nullptr);
        CHECK(file_at(child, 1) != file_at(parent, 1));
        CHECK(file_at(child, 2) == file_at(parent, 2));
        Files::CloseAll(&child);
    }
    SECTION("a framebuffer descriptor at 1 is not passed on and /dev/null stands in")
    {
        const FramebufferPresent framebuffer;
        REQUIRE(Files::Close(&parent, 1) == 0);
        const uint64_t opened = Files::Open(&parent, "/dev/fb0", User::OpenRead,
                                            FeatherOS::Testing::Root());
        REQUIRE(opened == 1);
        REQUIRE(Files::KindOf(&parent, 1) == Files::Kind::Framebuffer);
        Files::Table child{};
        REQUIRE(Files::InheritSetId(&child, &parent, Files::InheritAll) == 0);
        CHECK(file_at(child, 1) != nullptr);
        CHECK(file_at(child, 1) != file_at(parent, 1));
        CHECK(Files::KindOf(&child, 1) != Files::Kind::Framebuffer);
        Files::CloseAll(&child);
    }
    SECTION("a missing /dev/null is an error and the table is left for CloseAll")
    {
        Files::Table child{};
        const DevicesUnmounted unmounted;
        REQUIRE(Files::Close(&parent, 1) == 0);
        const uint64_t result = Files::InheritSetId(&child, &parent, Files::InheritAll);
        CHECK(User::IsSyscallError(result));
        Files::CloseAll(&child);
    }
    Files::CloseAll(&parent);
    REQUIRE(Files::Remove("/tmp/inherit-probe", FeatherOS::Testing::Root()) == 0);
}

TEST_CASE("a disk file is charged to its first opener and given back with its last use")
{
    using namespace FeatherOS;
    REQUIRE(Files::ResetDiskFileTable());
    MakeManyFilesDisk();
    REQUIRE(VFS::MountBlockDevice());
    // A pool of 16 makes a user's quarter 4 distinct files.
    Accounts::Reset();
    uint64_t pools[Accounts::ResourceCount] = {};
    pools[static_cast<size_t>(Accounts::Resource::DiskFiles)] = 16;
    Accounts::Configure(1000, 1ULL << 40, pools);
    const Accounts::Payer first_user{1000, false, false};
    const Accounts::Payer second_user{1001, false, false};
    const Files::Caller first_caller{&Security::Kernel, 0, first_user};
    const Files::Caller second_caller{&Security::Kernel, 0, second_user};
    const auto charged = [](const Accounts::Payer& payer)
    { return Accounts::Charged(payer.user, Accounts::Resource::DiskFiles); };

    Files::Table first{};
    Files::Table second{};
    REQUIRE(Files::OpenConsole(&first, nullptr));
    REQUIRE(Files::OpenConsole(&second, nullptr));
    std::vector<uint64_t> held;
    for (uint32_t number = 0; number < 4; ++number)
    {
        const uint64_t descriptor =
            Files::Open(&first, ManyFileName(number).c_str(), OpenRead, first_caller);
        REQUIRE_FALSE(User::IsSyscallError(descriptor));
        held.push_back(descriptor);
    }
    CHECK(charged(first_user) == 4);
    // The same file again is not a new use of the pool.
    const uint64_t again = Files::Open(&first, ManyFileName(0).c_str(), OpenRead, first_caller);
    REQUIRE_FALSE(User::IsSyscallError(again));
    CHECK(charged(first_user) == 4);
    // A fifth distinct file passes the quarter, with the pool's own error, and charges nothing.
    CHECK(Files::Open(&first, ManyFileName(4).c_str(), OpenRead, first_caller) ==
          User::SyscallErrorTooManyFilesInSystem);
    CHECK(charged(first_user) == 4);

    // Another user opening a file the first one holds is not charged for it.
    const uint64_t shared = Files::Open(&second, ManyFileName(1).c_str(), OpenRead, second_caller);
    REQUIRE_FALSE(User::IsSyscallError(shared));
    CHECK(charged(second_user) == 0);
    REQUIRE(Files::Close(&first, held[1]) == 0);
    CHECK(charged(first_user) == 4);
    REQUIRE(Files::Close(&second, shared) == 0);
    CHECK(charged(first_user) == 3);

    REQUIRE(Files::Close(&first, again) == 0);
    CHECK(charged(first_user) == 3);
    Files::CloseAll(&first);
    Files::CloseAll(&second);
    CHECK(charged(first_user) == 0);
    CHECK(charged(second_user) == 0);
    Accounts::Reset();
    REQUIRE(Files::Remount("/", Filesystem::MountMode::ReadOnly, FeatherOS::Testing::Root()) == 0);
}
