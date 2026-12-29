#include "drivers.h"

#include "devices.h"
#include "initramfs.h"
#include "procfs.h"
#include "tmpfs.h"

#include "vfs.h"

#include "fs/ext2.h"
#include "fs/fat.h"
#include "kernel/klogger.h"
#include "kernel/memory/heap.h"
#include "kernel/storage/disk.h"
#include "kernel/storage/page_cache.h"
#include "kernel/storage/worker.h"
#include "kernel/string/format.h"
#include "kernel/sync/mutex.h"
#include "kernel/sync/spinlock.h"
#include "user/thread_safety.h"

#include <algorithm>
#include <array>
#include <stdint.h>
#include <string_view>

namespace FeatherOS::Filesystem
{
namespace
{

constexpr Properties Writable = {.read_only = false, .tracked = true, .devices = false};
constexpr Properties ReadOnly = {.read_only = true, .tracked = false, .devices = false};
constexpr Properties DeviceFiles = {.read_only = false, .tracked = false, .devices = true};
constexpr uint32_t ReadOnlyDirectoryMode = User::ModeDirectory | 0555;
// The number every in-memory filesystem gives its root.
constexpr uint64_t RootSerialNumber = 1;

// /tmp and /etc share Tmpfs's node table.
constinit Sync::VolumeMutex tmpfs_lock;

// The virtual filesystems have no times or hard links.
FileInfo MakeInfo(uint64_t node, uint32_t mode, uint64_t size, uint32_t owner = 0,
                  uint32_t group = 0)
{
    FileInfo info = {};
    info.node = node;
    info.mode = mode;
    info.size = size;
    info.link_count = 1;
    info.owner = owner;
    info.group = group;
    return info;
}

struct GeneratedText
{
    char text[Procfs::MaximumFileSize];
};

// Archive and generated files are bytes in memory; their node ID is the address, which is never
// shown to user space: stat and directory listings take the node's payload or the archive offset.
uint64_t MemoryId(const void* data)
{
    return reinterpret_cast<uintptr_t>(data);
}

const uint8_t* MemoryData(const Node& node)
{
    return reinterpret_cast<const uint8_t*>(static_cast<uintptr_t>(node.id));
}

bool CopyFromMemory(const Node& node, uint64_t size, uint64_t offset, void* buffer, uint64_t length,
                    uint64_t* bytes_read)
{
    const uint8_t* data = MemoryData(node);
    const uint64_t available = size - offset;
    const uint64_t count = length < available ? length : available;
    auto* destination = static_cast<uint8_t*>(buffer);
    for (uint64_t index = 0; index < count; ++index)
    {
        destination[index] = data[offset + index];
    }
    *bytes_read = count;
    return true;
}

// One top-level directory of the initramfs, with everything below it.
class ArchiveDriver final : public Driver
{
public:
    constexpr explicit ArchiveDriver(const char* directory) : Driver(ReadOnly), directory(directory)
    {
    }

    bool Open(const char* path, Node* node, uint64_t* size) override
    {
        Initramfs::File file;
        if (!Initramfs::Open(directory, path, &file))
        {
            return false;
        }
        *node = {MemoryId(file.data), file.serial};
        *size = file.size;
        return true;
    }

    bool Stat(const char* path, FileInfo* info) override
    {
        if (*path == '\0')
        {
            *info = MakeInfo(RootSerialNumber, ReadOnlyDirectoryMode, 0);
            return true;
        }
        Initramfs::File file;
        if (!Initramfs::Open(directory, path, &file))
        {
            uint64_t serial = 0;
            if (!Initramfs::FindDirectory(directory, path, &serial))
            {
                return false;
            }
            *info = MakeInfo(serial, ReadOnlyDirectoryMode, 0);
            return true;
        }
        *info = MakeInfo(file.serial, User::ModeRegular | file.mode, file.size);
        return true;
    }

    bool CarriesSetId() const override
    {
        return true;
    }

    bool StatNode(const Node& node, FileInfo* info) override
    {
        Initramfs::File file;
        const uint32_t mode = Initramfs::OpenSerial(node.payload, &file) ? file.mode : 0444;
        *info = MakeInfo(node.payload, User::ModeRegular | mode, 0);
        return true;
    }

    bool Read(const Node& node, uint64_t size, uint64_t offset, void* buffer, uint64_t length,
              uint64_t* bytes_read) override
    {
        return CopyFromMemory(node, size, offset, buffer, length, bytes_read);
    }

    bool IsDirectory(const char* path) override
    {
        uint64_t serial = 0;
        return *path == '\0' || Initramfs::FindDirectory(directory, path, &serial);
    }

    bool ReadDirectory(const char* path, uint32_t index, DirectoryEntry* entry) override
    {
        Initramfs::File file;
        if (!Initramfs::ReadDirectory(directory, path, index, entry->name, &file))
        {
            return false;
        }
        entry->type = file.directory ? User::ModeDirectory : User::ModeRegular;
        entry->node = file.serial;
        entry->size = file.size;
        return true;
    }

private:
    const char* directory;
};

// A device's node ID is the node Devices::Find gives.
class DeviceDriver final : public Driver
{
public:
    constexpr DeviceDriver() : Driver(DeviceFiles) {}

    bool Open(const char* path, Node* node, uint64_t* size) override
    {
        uint32_t device;
        if (!FeatherOS::Devices::Find(path, &device))
        {
            return false;
        }
        *node = {device, 0};
        *size = 0;
        return true;
    }

    bool Stat(const char* path, FileInfo* info) override
    {
        if (FeatherOS::Devices::IsDirectory(path))
        {
            const FeatherOS::Devices::Attributes directory =
                FeatherOS::Devices::DirectoryAttributes();
            *info =
                MakeInfo(FeatherOS::Devices::DirectorySerialNumber(path),
                         User::ModeDirectory | directory.mode, 0, directory.owner, directory.group);
            return true;
        }
        uint32_t device;
        if (!FeatherOS::Devices::Find(path, &device))
        {
            return false;
        }
        const FeatherOS::Devices::Attributes attributes = FeatherOS::Devices::AttributesOf(device);
        *info = MakeInfo(FeatherOS::Devices::SerialNumber(device),
                         User::ModeCharacterDevice | attributes.mode, 0, attributes.owner,
                         attributes.group);
        return true;
    }

    bool StatNode(const Node& node, FileInfo* info) override
    {
        const auto device = static_cast<uint32_t>(node.id);
        const FeatherOS::Devices::Attributes attributes = FeatherOS::Devices::AttributesOf(device);
        *info = MakeInfo(FeatherOS::Devices::SerialNumber(device),
                         User::ModeCharacterDevice | attributes.mode, 0, attributes.owner,
                         attributes.group);
        return true;
    }

    bool Read(const Node& node, uint64_t /*size*/, uint64_t /*offset*/, void* buffer,
              uint64_t length, uint64_t* bytes_read) override
    {
        FeatherOS::Devices::Read(FeatherOS::Devices::DeviceOf(static_cast<uint32_t>(node.id)),
                                 buffer, length, bytes_read);
        return true;
    }

    bool Write(Node* node, uint64_t* /*size*/, uint64_t /*offset*/, const void* buffer,
               uint64_t length, uint64_t* bytes_written, bool /*reserve*/) override
    {
        FeatherOS::Devices::Write(FeatherOS::Devices::DeviceOf(static_cast<uint32_t>(node->id)),
                                  buffer, length);
        *bytes_written = length;
        return true;
    }

    bool Truncate(Node* /*node*/, uint64_t* /*size*/, uint64_t /*new_size*/) override
    {
        return true;
    }

    bool IsDirectory(const char* path) override
    {
        return FeatherOS::Devices::IsDirectory(path);
    }

    bool ReadDirectory(const char* path, uint32_t index, DirectoryEntry* entry) override
    {
        return FeatherOS::Devices::ReadDirectory(path, index, entry);
    }

    uint64_t ReadDirectoryFrom(const char* path, uint64_t* cursor, DirectoryEntry* entries,
                               uint32_t capacity, uint32_t* count) override
    {
        if (!FeatherOS::Devices::IsSlaveDirectory(path))
        {
            return Driver::ReadDirectoryFrom(path, cursor, entries, capacity, count);
        }
        FeatherOS::Devices::ReadSlavesFrom(cursor, entries, capacity, count);
        return 0;
    }

    bool IsReadOnly(const char* path) override
    {
        uint32_t device;
        return !FeatherOS::Devices::Find(path, &device);
    }
};

// A generated file's text is made at open and owned by the handle.
class ProcDriver final : public Driver
{
public:
    constexpr ProcDriver() : Driver(ReadOnly) {}

private:
    // /proc/fsstat takes each mounted volume's lock in turn, and a task holds one volume lock at
    // a time, so this driver's goes meanwhile.
    bool GenerateOutsideLock(const char* path, char* text, size_t* length) NO_THREAD_SAFETY_ANALYSIS
    {
        const bool release = Procfs::ReadsVolumes(path) && VolumeLock().HeldByCurrentTask();
        if (release)
        {
            VolumeLock().Unlock();
        }
        const bool generated = Procfs::Generate(path, text, length);
        if (release)
        {
            VolumeLock().Lock();
        }
        return generated;
    }

public:
    // The payload is the file's number for stat.
    bool Open(const char* path, Node* node, uint64_t* size) override
    {
        uint64_t serial_number = 0;
        bool directory = false;
        if (!Procfs::Find(path, &serial_number, &directory) || directory)
        {
            return false;
        }
        auto* text = static_cast<char*>(Memory::Allocate(Procfs::FileCapacity(path)));
        size_t length = 0;
        if (text == nullptr)
        {
            return false;
        }
        if (!GenerateOutsideLock(path, text, &length))
        {
            Memory::Deallocate(text);
            return false;
        }
        *node = {MemoryId(text), serial_number};
        *size = length;
        return true;
    }

    bool Stat(const char* path, FileInfo* info) override
    {
        uint64_t serial_number = 0;
        bool directory = false;
        if (!Procfs::Find(path, &serial_number, &directory))
        {
            return false;
        }
        Procfs::Attributes attributes = {};
        Procfs::AttributesOf(path, &attributes);
        const auto make = [&](uint32_t type, uint64_t size)
        {
            return MakeInfo(serial_number, type | attributes.mode, size, attributes.owner,
                            attributes.group);
        };
        if (directory)
        {
            *info = make(User::ModeDirectory, 0);
            return true;
        }
        if (Procfs::FileCapacity(path) > Procfs::MaximumFileSize)
        {
            *info = make(User::ModeRegular, 0);
            return true;
        }
        const Memory::HeapObject<GeneratedText> generated;
        size_t length = 0;
        if (!generated || !Procfs::Generate(path, generated->text, &length))
        {
            return false;
        }
        *info = make(User::ModeRegular, length);
        return true;
    }

    bool StatNode(const Node& node, FileInfo* info) override
    {
        Procfs::Attributes attributes = {0444, 0, 0};
        Procfs::AttributesOfNumber(node.payload, &attributes);
        *info = MakeInfo(node.payload, User::ModeRegular | attributes.mode, 0, attributes.owner,
                         attributes.group);
        return true;
    }

    bool Read(const Node& node, uint64_t size, uint64_t offset, void* buffer, uint64_t length,
              uint64_t* bytes_read) override
    {
        return CopyFromMemory(node, size, offset, buffer, length, bytes_read);
    }

#ifdef FEATHEROS_PROBE
    bool IsRequestFile(const char* path) override
    {
        return Procfs::IsRequestFile(path);
    }

    bool IsRequestNode(const Node& node) override
    {
        return Procfs::IsRequestNumber(node.payload);
    }

    // The whole write is the request, whatever the offset; the reply replaces the text.
    bool Write(Node* node, uint64_t* size, uint64_t /*offset*/, const void* buffer, uint64_t length,
               uint64_t* bytes_written, bool /*reserve*/) override
    {
        if (!Procfs::IsRequestNumber(node->payload) || node->id == 0)
        {
            return false;
        }
        auto* text = reinterpret_cast<char*>(static_cast<uintptr_t>(node->id));
        *size = Procfs::RunRequest(static_cast<const char*>(buffer), length, text,
                                   Procfs::MaximumRequestFileSize);
        *bytes_written = length;
        return true;
    }
#endif

    void Close(const Node& node) override
    {
        if (node.id != 0)
        {
            Memory::Deallocate(const_cast<uint8_t*>(MemoryData(node)));
        }
    }

    bool IsDirectory(const char* path) override
    {
        return Procfs::IsDirectory(path);
    }

    bool ReadDirectory(const char* path, uint32_t index, DirectoryEntry* entry) override
    {
        return Procfs::ReadDirectory(path, index, entry);
    }

    uint64_t ReadDirectoryFrom(const char* path, uint64_t* cursor, DirectoryEntry* entries,
                               uint32_t capacity, uint32_t* count) override
    {
        if (!Procfs::ListsById(path))
        {
            return Driver::ReadDirectoryFrom(path, cursor, entries, capacity, count);
        }
        Procfs::ReadRootFrom(cursor, entries, capacity, count);
        return 0;
    }
};

// A tmpfs node's ID is its node index.
class MemoryDriver final : public Driver
{
public:
    constexpr explicit MemoryDriver(Tmpfs::Root root) : Driver(Writable), root(root) {}

    Sync::VolumeMutex& VolumeLock() override
    {
        return tmpfs_lock;
    }

    bool Counts(VolumeCounts* counts) override
    {
        constexpr uint32_t BlockBytes = 4096;
        *counts = {BlockBytes, Tmpfs::MaximumBytes / BlockBytes,
                   (Tmpfs::MaximumBytes - Tmpfs::UsedBytes()) / BlockBytes, Tmpfs::MaximumEntries,
                   Tmpfs::MaximumEntries - Tmpfs::UsedEntries()};
        return true;
    }

    bool Open(const char* path, Node* node, uint64_t* size) override
    {
        uint32_t index;
        if (!Tmpfs::Open(root, path, &index))
        {
            return false;
        }
        *node = {index, 0};
        *size = Tmpfs::Size(index);
        return true;
    }

    bool Stat(const char* path, FileInfo* info) override
    {
        uint32_t index;
        if (!Tmpfs::Find(root, path, &index))
        {
            return false;
        }
        *info = Describe(index, Tmpfs::Size(index));
        return true;
    }

    bool StatNode(const Node& node, FileInfo* info) override
    {
        *info = Describe(Index(node), 0);
        return true;
    }

    bool Read(const Node& node, uint64_t /*size*/, uint64_t offset, void* buffer, uint64_t length,
              uint64_t* bytes_read) override
    {
        return Tmpfs::Read(Index(node), offset, buffer, length, bytes_read);
    }

    bool Create(const char* path, const Creation& creation, Node* node, uint64_t* size) override
    {
        uint32_t index;
        if (!Tmpfs::Create(root, path, &index, AttributesOf(creation), creation.payer))
        {
            return false;
        }
        *node = {index, 0};
        *size = 0;
        return true;
    }

    bool Write(Node* node, uint64_t* size, uint64_t offset, const void* buffer, uint64_t length,
               uint64_t* bytes_written, bool /*reserve*/) override
    {
        const bool written = Tmpfs::Write(Index(*node), offset, buffer, length, bytes_written);
        *size = Tmpfs::Size(Index(*node));
        return written;
    }

    bool Truncate(Node* node, uint64_t* size, uint64_t new_size) override
    {
        const bool truncated = Tmpfs::Truncate(Index(*node), new_size);
        *size = Tmpfs::Size(Index(*node));
        return truncated;
    }

    bool Remove(const char* path) override
    {
        return Tmpfs::Remove(root, path);
    }

    bool MakeDirectory(const char* path, const Creation& creation) override
    {
        return Tmpfs::MakeDirectory(root, path, AttributesOf(creation), creation.payer);
    }

    bool RemoveDirectory(const char* path) override
    {
        return Tmpfs::RemoveDirectory(root, path);
    }

    bool Rename(const char* from, const char* to, bool /*reserve*/) override
    {
        return Tmpfs::Rename(root, from, to);
    }

    bool IsDirectory(const char* path) override
    {
        return Tmpfs::IsDirectory(root, path);
    }

    bool ReadDirectory(const char* path, uint32_t index, DirectoryEntry* entry) override
    {
        return Tmpfs::ReadDirectory(root, path, index, entry);
    }

    uint64_t ReadDirectoryFrom(const char* path, uint64_t* cursor, DirectoryEntry* entries,
                               uint32_t capacity, uint32_t* count) override
    {
        return Tmpfs::ReadDirectoryFrom(root, path, cursor, entries, capacity, count);
    }

    bool SupportsLinks(LinkKind kind) override
    {
        return kind == LinkKind::Symbolic;
    }

    bool FindLink(const char* path, uint32_t* link_end) override
    {
        return Tmpfs::FindLink(root, path, link_end);
    }

    bool ReadLink(const char* path, char* buffer, uint32_t capacity, uint32_t* length) override
    {
        uint32_t index;
        return Tmpfs::Find(root, path, &index) && Tmpfs::ReadLink(index, buffer, capacity, length);
    }

    bool SymbolicLink(const char* path, const char* target, const Creation& creation) override
    {
        uint32_t index;
        Tmpfs::Attributes attributes = AttributesOf(creation);
        attributes.mode = Tmpfs::DefaultLink.mode;
        return Tmpfs::SymbolicLink(root, path, target, &index, attributes, creation.payer);
    }

    bool StoresAttributes() const override
    {
        return true;
    }

    bool SetAttributes(const char* path, const AttributeChange& change) override
    {
        uint32_t index;
        if (!Tmpfs::Find(root, path, &index))
        {
            return false;
        }
        Tmpfs::SetAttributes(index, change);
        return true;
    }

    bool SetNodeAttributes(const Node& node, const AttributeChange& change) override
    {
        Tmpfs::SetAttributes(Index(node), change);
        return true;
    }

private:
    static Tmpfs::Attributes AttributesOf(const Creation& creation)
    {
        return {creation.mode, creation.owner, creation.group};
    }

    static FileInfo Describe(uint32_t index, uint64_t size)
    {
        const Tmpfs::Attributes attributes = Tmpfs::AttributesOf(index);
        const uint32_t type = Tmpfs::IsDirectoryNode(index) ? User::ModeDirectory
                              : Tmpfs::IsLinkNode(index)    ? User::ModeSymbolicLink
                                                            : User::ModeRegular;
        FileInfo info = MakeInfo(Tmpfs::SerialNumber(index), type | attributes.mode, size,
                                 attributes.owner, attributes.group);
        const Tmpfs::Times times = Tmpfs::TimesOf(index);
        info.access_time = times.access;
        info.modify_time = times.modify;
        info.change_time = times.change;
        return info;
    }

    static uint32_t Index(const Node& node)
    {
        return static_cast<uint32_t>(node.id);
    }

    Tmpfs::Root root;
};

constexpr CoreKind Kinds[] = {
    {FeatherDisk::Fat::Fat16Type, "fat16", {}},
    {FeatherDisk::Fat::Fat32Type, "fat32", {}},
    {FeatherDisk::Fat::ExFatType, "exfat", {}},
    {FeatherDisk::Ext::Ext2Type, "ext2", {.periodic_sync = true}},
    {FeatherDisk::Ext::Ext3Type, "ext3", {.periodic_sync = true, .close_on_detach = true}},
    {FeatherDisk::Ext::Ext4Type, "ext4", {.periodic_sync = true, .close_on_detach = true}},
};

constexpr size_t SlotCount = Drivers::MaximumVolumes + Drivers::MaximumOtherVolumes;
constexpr size_t NoSlot = SIZE_MAX;

// Slots 0 to 15 are the boot disk's partitions 1 to 16; the rest serve other disks.
constinit CoreDriver volume_drivers[SlotCount];
constinit KLogger logger;
// The boot disk's name, then its partitions' names, filled by SetBootDisk before any volume opens
// and never changed while volumes exist, so reads need no lock.
constinit char boot_sources[Drivers::MaximumVolumes + 1][Drivers::MaximumSourceLength] = {};

struct OtherSlot
{
    bool in_use = false;
    Storage::Disk* disk = nullptr;
    // Written before the slot's volume is registered and after it is unregistered, and read
    // through the registry, so it needs no lock of its own.
    char source[Drivers::MaximumSourceLength] = {};
};

// Taken alone: never while calling the disk, the VFS or a volume's driver.
constinit Sync::SpinLock volumes_lock;
constinit OtherSlot other_slots[Drivers::MaximumOtherVolumes] GUARDED_BY(volumes_lock);

// For the worker, which holds one volume lock at a time like any task.
class Held
{
public:
    explicit Held(Driver& driver) : hold(driver.VolumeLock()) {}

private:
    Sync::VolumeHoldBase hold;
};

size_t SlotOf(const Driver* driver)
{
    for (size_t index = 0; index < SlotCount; ++index)
    {
        if (&volume_drivers[index] == driver)
        {
            return index;
        }
    }
    return NoSlot;
}

bool OverlapsOpenVolume(const FeatherDisk::BlockDevice& disk,
                        const FeatherDisk::Partition::Range& range, const CoreDriver* except)
{
    return std::any_of(std::begin(volume_drivers), std::end(volume_drivers),
                       [&](const CoreDriver& volume)
                       { return &volume != except && volume.Overlaps(disk, range); });
}

// The whole disk's volume (a filesystem with no partition table) is named like the disk.
bool NameVolume(const char* disk, uint32_t number, char* out, size_t capacity)
{
    if (number != 0)
    {
        return Storage::PartitionName(disk, number, out, capacity) != 0;
    }
    const size_t length = std::char_traits<char>::length(disk);
    if (length + 1 > capacity)
    {
        return false;
    }
    std::copy(disk, disk + length + 1, out);
    return true;
}

size_t AllocateOtherSlot(Storage::Disk& disk, uint32_t number)
{
    Sync::SpinLockGuard guard(volumes_lock);
    if (disk.Gone() || disk.Ejected())
    {
        return NoSlot;
    }
    for (size_t index = 0; index < Drivers::MaximumOtherVolumes; ++index)
    {
        OtherSlot& slot = other_slots[index];
        if (slot.in_use)
        {
            continue;
        }
        if (!NameVolume(disk.Name(), number, slot.source, sizeof(slot.source)))
        {
            return NoSlot;
        }
        disk.Retain();
        slot.in_use = true;
        slot.disk = &disk;
        return Drivers::MaximumVolumes + index;
    }
    return NoSlot;
}

// With the slot's volume lock held; the slot's driver must not be mounted.
void ReleaseOtherSlot(size_t index)
{
    CoreDriver& driver = volume_drivers[index];
    driver.Discard();
    Storage::Disk* disk = nullptr;
    {
        Sync::SpinLockGuard guard(volumes_lock);
        OtherSlot& slot = other_slots[index - Drivers::MaximumVolumes];
        disk = slot.disk;
        slot = {};
        driver.ClearDead();
        driver.SetEjecting(false);
    }
    if (disk != nullptr)
    {
        disk->Release();
    }
}

void LogVolume(const char* source, const char* type, uint64_t kibibytes)
{
    char line[96];
    if (type != nullptr
            ? String::FormatTo(line, sizeof(line), "Storage: {}: {}, {} KiB", source, type,
                               kibibytes)
            : String::FormatTo(line, sizeof(line), "Storage: {}: no supported filesystem", source))
    {
        logger.Info(line);
    }
}

// The first of the driver's kinds that accepts range; the slot is released when none does.
bool OpenOtherVolume(Storage::Disk& disk, const FeatherDisk::Partition::Range& range,
                     bool report_failure)
{
    const size_t index = AllocateOtherSlot(disk, range.number);
    if (index == NoSlot)
    {
        logger.Warning("Storage: no volume slot left, the volume is not opened");
        return false;
    }
    CoreDriver& driver = volume_drivers[index];
    char source[Drivers::MaximumSourceLength];
    {
        Sync::SpinLockGuard guard(volumes_lock);
        const char* const name = other_slots[index - Drivers::MaximumVolumes].source;
        std::copy(name, name + sizeof(source), source);
    }
    FeatherDisk::PageCache* cache = BlockDevice::CacheReady() ? &BlockDevice::Cache() : nullptr;
    if (cache != nullptr && OverlapsOpenVolume(disk, range, &driver))
    {
        logger.Warning("VFS: a partition overlaps an open volume, read without the page cache");
        cache = nullptr;
    }
    bool opened;
    {
        const Held held(driver);
        opened = driver.OpenPartition(Kinds, disk, range, cache);
        if (!opened)
        {
            ReleaseOtherSlot(index);
        }
    }
    if (opened || (report_failure && !disk.Gone()))
    {
        LogVolume(source, opened ? driver.TypeName() : nullptr,
                  range.sector_count * disk.SectorSize() / 1024);
    }
    if (opened)
    {
        VFS::RegisterVolume(driver);
    }
    return opened;
}

void RemovedJob(void* context)
{
    auto* disk = static_cast<Storage::Disk*>(context);
    Drivers::ForgetDiskVolumes(*disk);
    disk->Release();
}

void OnDiskRemoved(Storage::Disk& disk)
{
    if (&disk == Storage::BootDisk())
    {
        // The boot slots are never freed: the disk stays registered as an object, so their names
        // stay taken.
        Sync::SpinLockGuard guard(volumes_lock);
        for (size_t index = 0; index < Drivers::MaximumVolumes; ++index)
        {
            volume_drivers[index].MarkDead();
        }
        return;
    }
    {
        Sync::SpinLockGuard guard(volumes_lock);
        for (size_t index = 0; index < Drivers::MaximumOtherVolumes; ++index)
        {
            if (other_slots[index].in_use && other_slots[index].disk == &disk)
            {
                volume_drivers[Drivers::MaximumVolumes + index].MarkDead();
            }
        }
    }
    disk.Retain();
    if (!Storage::Worker::Post(RemovedJob, &disk))
    {
        disk.Release();
        logger.Warning("Storage: the worker queue is full, a removed disk's volumes stay open");
    }
}

// A space, control byte or backslash is written as a backslash and three octal digits, so the
// label stays one word.
void EscapeLabel(std::string_view label, char* out, size_t capacity)
{
    size_t used = 0;
    for (const char character : label)
    {
        const auto byte = static_cast<uint8_t>(character);
        const bool escaped = byte <= ' ' || byte == 0x7F || byte == '\\';
        if (used + (escaped ? 4U : 1U) >= capacity)
        {
            break;
        }
        if (escaped)
        {
            out[used++] = '\\';
            out[used++] = static_cast<char>('0' + (byte >> 6));
            out[used++] = static_cast<char>('0' + ((byte >> 3) & 7));
            out[used++] = static_cast<char>('0' + (byte & 7));
        }
        else
        {
            out[used++] = character;
        }
    }
    out[used] = '\0';
}

size_t FormatVolumes(Storage::Disk& disk, char* out, size_t capacity)
{
    size_t length = 0;
    for (const CoreDriver& volume : volume_drivers)
    {
        CoreDriver::Summary summary;
        if (!volume.Summarize(disk, &summary))
        {
            continue;
        }
        char name[Drivers::MaximumSourceLength];
        char label[(FeatherDisk::MaximumLabelLength * 4) + 2] = "";
        if (summary.label.length != 0)
        {
            label[0] = ' ';
            EscapeLabel(summary.label.View(), label + 1, sizeof(label) - 1);
        }
        char line[96 + sizeof(label)];
        if (!NameVolume(disk.Name(), static_cast<uint32_t>(summary.number), name, sizeof(name)) ||
            !String::FormatTo(line, sizeof(line), "{} {} {} {}{}\n", name,
                              summary.sector_count * disk.SectorSize() / 1024, disk.SectorSize(),
                              summary.type != nullptr ? summary.type : "-", label))
        {
            continue;
        }
        const size_t size = std::char_traits<char>::length(line);
        if (length + size > capacity)
        {
            break;
        }
        std::copy(line, line + size, out + length);
        length += size;
    }
    return length;
}
constinit ArchiveDriver system_driver("system");
constinit DeviceDriver device_driver;
constinit ProcDriver proc_driver;
constinit MemoryDriver tmp_driver(Tmpfs::Root::Tmp);
constinit MemoryDriver etc_driver(Tmpfs::Root::Etc);
constinit MemoryDriver ram_root_driver(Tmpfs::Root::Ram);

} // namespace

namespace Drivers
{

const char* PartitionSource(size_t number)
{
    return number <= MaximumVolumes && boot_sources[number][0] != '\0' ? boot_sources[number]
                                                                       : nullptr;
}

void SetBootDisk(Storage::Disk& disk)
{
    Storage::SetBootDisk(disk);
    for (size_t number = 0; number <= MaximumVolumes; ++number)
    {
        boot_sources[number][0] = '\0';
        NameVolume(disk.Name(), static_cast<uint32_t>(number), boot_sources[number],
                   MaximumSourceLength);
    }
}

CoreDriver* Volume(size_t number)
{
    return number >= 1 && number <= MaximumVolumes ? &volume_drivers[number - 1] : nullptr;
}

CoreDriver* VolumeOf(const Driver* driver)
{
    const size_t slot = SlotOf(driver);
    return slot == NoSlot ? nullptr : &volume_drivers[slot];
}

const char* SourceOf(const Driver* driver)
{
    const size_t slot = SlotOf(driver);
    if (slot == NoSlot)
    {
        return nullptr;
    }
    if (slot < MaximumVolumes)
    {
        return PartitionSource(volume_drivers[slot].PartitionNumber());
    }
    const char* const source = other_slots[slot - MaximumVolumes].source;
    return source[0] != '\0' ? source : nullptr;
}

const char* SourceWithLabel(std::string_view label)
{
    for (CoreDriver& volume : volume_drivers)
    {
        // A dead or ejecting volume cannot be mounted, and one without a name must not hide a
        // later volume with the same label.
        if (volume.HasLabel(label) && !volume.Dead() && !volume.Ejecting())
        {
            const char* const source = SourceOf(&volume);
            if (source != nullptr)
            {
                return source;
            }
        }
    }
    return nullptr;
}

size_t DescribeLabels(char* out, size_t capacity)
{
    if (capacity == 0)
    {
        return 0;
    }
    size_t used = 0;
    out[0] = '\0';
    for (CoreDriver& volume : volume_drivers)
    {
        const char* const source = SourceOf(&volume);
        CoreDriver::Summary summary;
        if (source == nullptr || !volume.SummarizeAny(&summary) || summary.label.length == 0)
        {
            continue;
        }
        char label[(FeatherDisk::MaximumLabelLength * 4) + 2];
        EscapeLabel(summary.label.View(), label, sizeof(label));
        char entry[Drivers::MaximumSourceLength + sizeof(label) + 8];
        if (!String::FormatTo(entry, sizeof(entry), "{}={}{} ", source, label,
                              volume.Dead() ? "(dead)" : ""))
        {
            continue;
        }
        const size_t length = std::char_traits<char>::length(entry);
        if (used + length + 1 > capacity)
        {
            break;
        }
        std::copy(entry, entry + length + 1, out + used);
        used += length;
    }
    return used;
}

void AttachStorage()
{
    Storage::SetRemovalHandler(OnDiskRemoved);
    Storage::SetScanHandler([](Storage::Disk& disk) { OpenDiskVolumes(disk); });
    Storage::SetVolumeLister(FormatVolumes);
}

size_t OpenDiskVolumes(Storage::Disk& disk)
{
    if (&disk == Storage::BootDisk() || disk.Gone())
    {
        return 0;
    }
    const FeatherDisk::Partition::Range whole = {0, disk.SectorCount(), 0};
    size_t opened = 0;
    if (OpenOtherVolume(disk, whole, false))
    {
        return 1;
    }
    std::array<FeatherDisk::Partition::Range, MaximumVolumes> ranges{};
    const size_t found = FeatherDisk::Partition::Find(disk, ranges);
    if (found == 0 && !disk.Gone())
    {
        LogVolume(disk.Name(), nullptr, 0);
    }
    for (size_t index = 0; index < found; ++index)
    {
        if (OpenOtherVolume(disk, ranges[index], true))
        {
            ++opened;
        }
    }
    return opened;
}

void ForgetDiskVolumes(Storage::Disk& disk)
{
    std::array<size_t, MaximumOtherVolumes> slots{};
    size_t count = 0;
    {
        Sync::SpinLockGuard guard(volumes_lock);
        for (size_t index = 0; index < MaximumOtherVolumes; ++index)
        {
            if (other_slots[index].in_use && other_slots[index].disk == &disk)
            {
                slots[count++] = MaximumVolumes + index;
            }
        }
    }
    for (size_t index = 0; index < count; ++index)
    {
        CoreDriver& driver = volume_drivers[slots[index]];
        const Held held(driver);
        if (VFS::UnregisterVolumeIfUnmounted(&driver))
        {
            ReleaseOtherSlot(slots[index]);
        }
    }
}

void SetDiskEjecting(Storage::Disk& disk, bool ejecting)
{
    for (CoreDriver& volume : volume_drivers)
    {
        CoreDriver::Summary summary;
        if (volume.Summarize(disk, &summary))
        {
            volume.SetEjecting(ejecting);
        }
    }
}

bool SourceOnEjectedDisk(const char* source)
{
    char name[Storage::MaxDiskName];
    size_t length = std::char_traits<char>::length(source);
    if (length == 0 || length >= sizeof(name))
    {
        return false;
    }
    std::copy(source, source + length + 1, name);
    const auto ejected = [&name](size_t size)
    {
        char candidate[Storage::MaxDiskName];
        std::copy(name, name + size, candidate);
        candidate[size] = '\0';
        Storage::Disk* const disk = Storage::Acquire(candidate);
        if (disk == nullptr)
        {
            return false;
        }
        const bool result = disk->Ejected();
        disk->Release();
        return result;
    };
    if (ejected(length))
    {
        return true;
    }
    while (length > 0 && name[length - 1] >= '0' && name[length - 1] <= '9')
    {
        --length;
    }
    return length > 0 && (ejected(length) || (name[length - 1] == 'p' && ejected(length - 1)));
}

void Unmounted(Driver* driver)
{
    const size_t slot = SlotOf(driver);
    if (slot == NoSlot || slot < MaximumVolumes || !volume_drivers[slot].Dead())
    {
        return;
    }
    const Held held(*driver);
    if (VFS::UnregisterVolumeIfUnmounted(driver))
    {
        ReleaseOtherSlot(slot);
    }
}

size_t FindPartitions(std::span<FeatherDisk::Partition::Range> ranges)
{
    return FeatherDisk::Partition::Find(*Storage::BootDisk(), ranges);
}

bool OpenVolume(const FeatherDisk::Partition::Range& range)
{
    CoreDriver* const volume = Volume(range.number);
    if (volume == nullptr)
    {
        return false;
    }
    Storage::Disk& disk = *Storage::BootDisk();
    FeatherDisk::PageCache* cache = BlockDevice::CacheReady() ? &BlockDevice::Cache() : nullptr;
    if (cache != nullptr && OverlapsOpenVolume(disk, range, volume))
    {
        logger.Warning("VFS: a partition overlaps an open volume, read without the page cache");
        cache = nullptr;
    }
    return volume->OpenPartition(Kinds, disk, range, cache);
}

bool ForgetVolume(size_t number)
{
    CoreDriver* const volume = Volume(number);
    return volume != nullptr && volume->Forget();
}

Driver& System()
{
    return system_driver;
}

Driver& Devices()
{
    return device_driver;
}

Driver& Proc()
{
    return proc_driver;
}

Driver& Tmp()
{
    return tmp_driver;
}

Driver& Etc()
{
    return etc_driver;
}

Driver& RamRoot()
{
    return ram_root_driver;
}

} // namespace Drivers

} // namespace FeatherOS::Filesystem
