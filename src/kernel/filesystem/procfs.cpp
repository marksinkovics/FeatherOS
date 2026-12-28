#include "procfs.h"

#include "kernel/memory/heap.h"
#include "kernel/string/format.h"

namespace FeatherOS::Procfs
{
namespace
{

enum class Kind : uint8_t
{
    None,
    Root,
    MemoryInfo,
    SystemStat,
    Mounts,
    UsbDevices,
    KernelLog,
    Partitions,
    Fsstat,
    DiskStats,
    NetStat,
    Accounts,
    PowerEvents,
    FirmwareTables,
    Battery,
    Perf,
    Entropy,
    Clock,
    Crashes,
    NicDebug,
    ProcessDirectory,
    ProcessStatusFile,
    ProcessMapsFile,
    ProcessViewFile,
};

constexpr char MemoryInfoName[] = "meminfo";
constexpr char SystemStatName[] = "stat";
constexpr char MountsName[] = "mounts";
constexpr char UsbName[] = "usb";
constexpr char KernelLogName[] = "kmsg";
constexpr char PartitionsName[] = "partitions";
constexpr char FsstatName[] = "fsstat";
constexpr char DiskStatsName[] = "diskstats";
constexpr char NetStatName[] = "netstat";
constexpr char AccountsName[] = "accounts";
constexpr char PowerName[] = "power";
constexpr char FirmwareTablesName[] = "acpi";
constexpr char BatteryName[] = "battery";
constexpr char PerfName[] = "perf";
constexpr char EntropyName[] = "entropy";
constexpr char ClockName[] = "clock";
constexpr char CrashesName[] = "crashes";
constexpr const char* FixedNames[] = {
    MemoryInfoName, SystemStatName, MountsName,  UsbName,      KernelLogName, PartitionsName,
    FsstatName,     DiskStatsName,  NetStatName, AccountsName, PowerName,     FirmwareTablesName,
    BatteryName,    PerfName,       EntropyName, ClockName,    CrashesName};
constexpr Kind FixedKinds[] = {
    Kind::MemoryInfo,  Kind::SystemStat,     Kind::Mounts,    Kind::UsbDevices, Kind::KernelLog,
    Kind::Partitions,  Kind::Fsstat,         Kind::DiskStats, Kind::NetStat,    Kind::Accounts,
    Kind::PowerEvents, Kind::FirmwareTables, Kind::Battery,   Kind::Perf,       Kind::Entropy,
    Kind::Clock,       Kind::Crashes};
#ifdef FEATHEROS_PROBE
constexpr char NicDebugName[] = "nicdbg";
#endif
constexpr uint32_t FixedCount = sizeof(FixedNames) / sizeof(FixedNames[0]);
constexpr char StatusName[] = "status";
constexpr char MapsName[] = "maps";
constexpr char ViewName[] = "view";

Source source = {};
#ifdef FEATHEROS_PROBE
RequestHandler request_handler = nullptr;
#endif

bool Equals(const char* left, const char* right)
{
    while (*left != '\0' && *left == *right)
    {
        ++left;
        ++right;
    }
    return *left == *right;
}

// Reads a process ID from the leading digits of path and leaves *rest after them.
bool ParseProcessId(const char* path, uint64_t* process_id, const char** rest)
{
    uint64_t value = 0;
    const char* cursor = path;
    for (; *cursor >= '0' && *cursor <= '9'; ++cursor)
    {
        if (value > (UINT64_MAX - 9) / 10)
        {
            return false;
        }
        value = value * 10 + static_cast<uint64_t>(*cursor - '0');
    }
    // Leading zeros would give one process many names.
    if (cursor == path || (path[0] == '0' && cursor - path > 1))
    {
        return false;
    }
    *process_id = value;
    *rest = cursor;
    return true;
}

bool ProcessExists(uint64_t process_id)
{
    ProcessStatus status = {};
    return source.process_status != nullptr && source.process_status(process_id, &status);
}

Kind Classify(const char* path, uint64_t* process_id)
{
    if (*path == '\0')
    {
        return Kind::Root;
    }
    if (Equals(path, MemoryInfoName))
    {
        return Kind::MemoryInfo;
    }
    if (Equals(path, SystemStatName))
    {
        return Kind::SystemStat;
    }
    if (Equals(path, MountsName))
    {
        return Kind::Mounts;
    }
    if (Equals(path, UsbName))
    {
        return Kind::UsbDevices;
    }
    if (Equals(path, KernelLogName))
    {
        return Kind::KernelLog;
    }
    if (Equals(path, PartitionsName))
    {
        return Kind::Partitions;
    }
    if (Equals(path, FsstatName))
    {
        return Kind::Fsstat;
    }
    if (Equals(path, DiskStatsName))
    {
        return Kind::DiskStats;
    }
    if (Equals(path, NetStatName))
    {
        return Kind::NetStat;
    }
    if (Equals(path, AccountsName))
    {
        return Kind::Accounts;
    }
    if (Equals(path, PowerName))
    {
        return Kind::PowerEvents;
    }
    if (Equals(path, FirmwareTablesName))
    {
        return Kind::FirmwareTables;
    }
    if (Equals(path, BatteryName))
    {
        return Kind::Battery;
    }
    if (Equals(path, PerfName))
    {
        return Kind::Perf;
    }
    if (Equals(path, EntropyName))
    {
        return Kind::Entropy;
    }
    if (Equals(path, ClockName))
    {
        return Kind::Clock;
    }
    if (Equals(path, CrashesName))
    {
        return Kind::Crashes;
    }
#ifdef FEATHEROS_PROBE
    if (Equals(path, NicDebugName))
    {
        return Kind::NicDebug;
    }
#endif
    const char* rest;
    if (!ParseProcessId(path, process_id, &rest) || !ProcessExists(*process_id))
    {
        return Kind::None;
    }
    if (*rest == '\0')
    {
        return Kind::ProcessDirectory;
    }
    if (*rest != '/')
    {
        return Kind::None;
    }
    if (Equals(rest + 1, StatusName))
    {
        return Kind::ProcessStatusFile;
    }
    if (Equals(rest + 1, MapsName))
    {
        return Kind::ProcessMapsFile;
    }
    return Equals(rest + 1, ViewName) ? Kind::ProcessViewFile : Kind::None;
}

const char* StateName(char state)
{
    switch (state)
    {
    case 'R':
        return "running";
    case 'S':
        return "sleeping";
    case 'T':
        return "stopped";
    default:
        return "zombie";
    }
}

size_t Length(const char* text)
{
    size_t length = 0;
    while (text[length] != '\0')
    {
        ++length;
    }
    return length;
}

// The root is 1 and the fixed files follow it; each process has four numbers past them.
constexpr uint64_t RootSerialNumber = 1;
constexpr uint64_t FirstProcessSerialNumber = 16;

uint64_t SerialNumber(Kind kind, uint64_t process_id)
{
    switch (kind)
    {
    case Kind::Root:
        return RootSerialNumber;
    case Kind::MemoryInfo:
        return RootSerialNumber + 1;
    case Kind::SystemStat:
        return RootSerialNumber + 2;
    case Kind::Mounts:
        return RootSerialNumber + 3;
    case Kind::UsbDevices:
        return RootSerialNumber + 4;
    case Kind::KernelLog:
        return RootSerialNumber + 5;
    case Kind::Partitions:
        return RootSerialNumber + 6;
    case Kind::Fsstat:
        return RootSerialNumber + 7;
    case Kind::DiskStats:
        return RootSerialNumber + 8;
    case Kind::NetStat:
        return RootSerialNumber + 9;
    case Kind::Accounts:
        return RootSerialNumber + 10;
    case Kind::PowerEvents:
        return RootSerialNumber + 12;
    case Kind::FirmwareTables:
        return RootSerialNumber + 13;
    case Kind::Battery:
        return RootSerialNumber + 14;
    case Kind::Perf:
        return RootSerialNumber + 15;
    case Kind::Entropy:
        return RootSerialNumber + 16;
    case Kind::Clock:
        return RootSerialNumber + 17;
    case Kind::Crashes:
        return RootSerialNumber + 18;
    case Kind::NicDebug:
        return RootSerialNumber + 11;
    case Kind::ProcessDirectory:
        return FirstProcessSerialNumber + 4 * process_id;
    case Kind::ProcessStatusFile:
        return FirstProcessSerialNumber + 4 * process_id + 1;
    case Kind::ProcessMapsFile:
        return FirstProcessSerialNumber + 4 * process_id + 2;
    case Kind::ProcessViewFile:
        return FirstProcessSerialNumber + 4 * process_id + 3;
    case Kind::None:
        break;
    }
    return 0;
}

// The group "admin" of docs/design/security.md 4.7, which owns /proc/kmsg with uid 0.
constexpr uint32_t AdministratorGroup = 100;

Attributes DescribeNode(Kind kind, uint64_t process_id)
{
    switch (kind)
    {
    case Kind::KernelLog:
        return {0440, 0, AdministratorGroup};
    case Kind::FirmwareTables:
        return {0400, 0, 0};
    case Kind::Root:
        return {0555, 0, 0};
    case Kind::NicDebug:
        return {0600, 0, 0};
    case Kind::ProcessDirectory:
    case Kind::ProcessStatusFile:
    case Kind::ProcessMapsFile:
    case Kind::ProcessViewFile:
    {
        ProcessStatus status = {};
        if (source.process_status == nullptr || !source.process_status(process_id, &status))
        {
            status = {};
        }
        const uint32_t mode = kind == Kind::ProcessDirectory    ? 0555
                              : kind == Kind::ProcessStatusFile ? 0444
                                                                : 0400;
        return {mode, status.owner, status.owner_group};
    }
    default:
        return {0444, 0, 0};
    }
}

void SetEntry(Filesystem::DirectoryEntry* entry, const char* name, Kind kind,
              uint64_t process_id = 0)
{
    uint32_t index = 0;
    for (; name[index] != '\0' && index < sizeof(entry->name) - 1; ++index)
    {
        entry->name[index] = name[index];
    }
    entry->name[index] = '\0';
    const bool directory = kind == Kind::Root || kind == Kind::ProcessDirectory;
    entry->type = directory ? User::ModeDirectory : User::ModeRegular;
    entry->node = SerialNumber(kind, process_id);
    entry->size = 0;
}

// One line per mount, as Linux's /proc/mounts: "<source> <point> <type> <options> 0 0", the
// options being ro or rw, then noexec, suid and owner=<uid> when set.
bool FormatMounts(char* buffer, size_t capacity)
{
    buffer[0] = '\0';
    size_t used = 0;
    const Memory::HeapObject<MountStatus> mount;
    if (!mount)
    {
        return false;
    }
    for (uint32_t index = 0; source.mount_at != nullptr && source.mount_at(index, &*mount); ++index)
    {
        if (!String::FormatTo(buffer + used, capacity - used, "{} {} {} {}", mount->source,
                              mount->point, mount->type, mount->read_only ? "ro" : "rw"))
        {
            return false;
        }
        used += Length(buffer + used);
        if (mount->no_execute && !String::FormatTo(buffer + used, capacity - used, ",noexec"))
        {
            return false;
        }
        used += Length(buffer + used);
        if (mount->setuid && !String::FormatTo(buffer + used, capacity - used, ",suid"))
        {
            return false;
        }
        used += Length(buffer + used);
        if (mount->owned &&
            !String::FormatTo(buffer + used, capacity - used, ",owner={}", mount->owner))
        {
            return false;
        }
        used += Length(buffer + used);
        if (!String::FormatTo(buffer + used, capacity - used, " 0 0\n"))
        {
            return false;
        }
        used += Length(buffer + used);
    }
    return true;
}

// What would split a line is written as a backslash and three octal digits.
bool FormatEscaped(char* buffer, size_t capacity, const char* text)
{
    size_t used = 0;
    for (; *text != '\0'; ++text)
    {
        const char byte = *text;
        const bool escaped = byte == ' ' || byte == '\t' || byte == '\n' || byte == '\\';
        if (capacity - used <= (escaped ? 4U : 1U))
        {
            return false;
        }
        if (escaped)
        {
            buffer[used++] = '\\';
            buffer[used++] = static_cast<char>('0' + (byte >> 6));
            buffer[used++] = static_cast<char>('0' + ((byte >> 3) & 7));
            buffer[used++] = static_cast<char>('0' + (byte & 7));
        }
        else
        {
            buffer[used++] = byte;
        }
    }
    buffer[used] = '\0';
    return true;
}

// One line per mount: "<point> <block_bytes> <total_blocks> <free_blocks> <total_nodes>
// <free_nodes> <ro|rw>".
bool FormatFsstat(char* buffer, size_t capacity)
{
    buffer[0] = '\0';
    size_t used = 0;
    const Memory::HeapObject<VolumeStatus> volume;
    if (!volume)
    {
        return false;
    }
    for (uint32_t index = 0; source.volume_at != nullptr && source.volume_at(index, &*volume);
         ++index)
    {
        size_t end = used;
        bool fits = FormatEscaped(buffer + end, capacity - end, volume->point);
        if (fits)
        {
            end += Length(buffer + end);
            fits = String::FormatTo(buffer + end, capacity - end, " {} {} {} {} {} {}\n",
                                    volume->block_bytes, volume->total_blocks, volume->free_blocks,
                                    volume->total_nodes, volume->free_nodes,
                                    volume->read_only ? "ro" : "rw");
        }
        if (!fits)
        {
            buffer[used] = '\0';
            continue;
        }
        used = end + Length(buffer + end);
    }
    return true;
}

const char* MapKindName(MapKind kind)
{
    switch (kind)
    {
    case MapKind::Image:
        return "image";
    case MapKind::Heap:
        return "heap";
    case MapKind::Stack:
        return "stack";
    case MapKind::Anonymous:
        return "anonymous";
    case MapKind::Object:
        break;
    }
    return "object";
}

void FormatHex(uint64_t value, char (&text)[17])
{
    for (int digit = 15; digit >= 0; --digit)
    {
        text[digit] = "0123456789abcdef"[value & 0xF];
        value >>= 4;
    }
    text[16] = '\0';
}

// The rights mask in lower-case hexadecimal without leading zeros.
void HexText(uint64_t value, char (&text)[17])
{
    char digits[16];
    size_t count = 0;
    do
    {
        digits[count++] = "0123456789abcdef"[value & 0xF];
        value >>= 4;
    } while (value != 0);
    for (size_t index = 0; index < count; ++index)
    {
        text[index] = digits[count - 1 - index];
    }
    text[count] = '\0';
}

// The credential lines of "status" (docs/design/security.md 4.5), after the others.
bool FormatCredentials(const ProcessStatus& status, char* buffer, size_t capacity)
{
    char groups[User::MaximumGroups * 11 + 1];
    size_t used = 0;
    groups[0] = '\0';
    const uint32_t count =
        status.group_count < User::MaximumGroups ? status.group_count : User::MaximumGroups;
    for (uint32_t index = 0; index < count; ++index)
    {
        if (!String::FormatTo(groups + used, sizeof(groups) - used, index == 0 ? "{}" : " {}",
                              status.groups[index]))
        {
            return false;
        }
        used += Length(groups + used);
    }
    char rights[17];
    HexText(status.rights, rights);
    return String::FormatTo(buffer, capacity,
                            "Uid:\t{}\t{}\t{}\nGid:\t{}\t{}\t{}\nGroups:\t{}\nRights:\t0x{}\n"
                            "Confined:\t{}\nSetId:\t{}\nViewOrigin:\t{}\n",
                            status.real_user, status.user, status.saved_user, status.real_group,
                            status.effective_group, status.saved_group, groups, rights,
                            status.confined ? 1 : 0, status.set_id ? 1 : 0, status.view_origin);
}

bool FormatViewFile(uint64_t process_id, char* buffer, size_t capacity)
{
    buffer[0] = '\0';
    return source.process_view == nullptr || source.process_view(process_id, buffer, capacity);
}

// One line per range: "<start>-<end> <rw-> <kind>", with the object's length in pages after an
// object.
bool FormatMaps(uint64_t process_id, char* buffer, size_t capacity)
{
    buffer[0] = '\0';
    if (source.process_maps == nullptr)
    {
        return true;
    }
    struct Snapshot
    {
        uint32_t count;
        MapEntry entries[MaximumMapEntries];
    };
    const Memory::HeapObject<Snapshot> snapshot;
    if (!snapshot ||
        !source.process_maps(process_id, snapshot->entries, MaximumMapEntries, &snapshot->count) ||
        snapshot->count > MaximumMapEntries)
    {
        return false;
    }
    size_t used = 0;
    for (uint32_t index = 0; index < snapshot->count; ++index)
    {
        const MapEntry& entry = snapshot->entries[index];
        char start[17];
        char end[17];
        FormatHex(entry.start, start);
        FormatHex(entry.end, end);
        const char permissions[] = {'r', entry.writable ? 'w' : '-', entry.executable ? 'x' : '-',
                                    '\0'};
        const bool formatted =
            entry.kind == MapKind::Object
                ? String::FormatTo(buffer + used, capacity - used, "{}-{} {} object {}\n", start,
                                   end, permissions, entry.object_pages)
                : String::FormatTo(buffer + used, capacity - used, "{}-{} {} {}\n", start, end,
                                   permissions, MapKindName(entry.kind));
        if (!formatted)
        {
            return false;
        }
        used += Length(buffer + used);
    }
    return true;
}

} // namespace

void SetCredentials(ProcessStatus* status, const Security::Credentials& credentials)
{
    status->real_user = credentials.real_user;
    status->user = credentials.user;
    status->saved_user = credentials.saved_user;
    status->real_group = credentials.real_group;
    status->effective_group = credentials.group;
    status->saved_group = credentials.saved_group;
    status->group_count = credentials.group_count;
    for (uint32_t index = 0; index < User::MaximumGroups; ++index)
    {
        status->groups[index] = credentials.groups[index];
    }
    status->rights = credentials.rights;
    status->confined = credentials.view != nullptr;
    status->set_id = (credentials.flags & User::CredentialSetId) != 0;
    const bool root = credentials.user == 0 || credentials.real_user == 0 ||
                      credentials.saved_user == 0 ||
                      (credentials.flags & User::CredentialSetId) != 0;
    status->owner = root ? 0 : credentials.user;
    status->owner_group = root ? 0 : credentials.group;
}

void SetSource(const Source& new_source)
{
    source = new_source;
}

bool Generate(const char* path, char* buffer, size_t* length)
{
    uint64_t process_id = 0;
    if (path == nullptr || buffer == nullptr || length == nullptr)
    {
        return false;
    }
    bool formatted = false;
    switch (Classify(path, &process_id))
    {
    case Kind::MemoryInfo:
    {
        if (source.memory_status == nullptr)
        {
            return false;
        }
        MemoryStatus memory = {};
        source.memory_status(&memory);
        formatted = String::FormatTo(buffer, MaximumFileSize,
                                     "MemTotal:\t{} kB\nMemFree:\t{} kB\nKernelHeap:\t{} kB\n"
                                     "Tmp:\t{} kB\nCached:\t{} kB\nShared:\t{} kB\n",
                                     memory.total_bytes / 1024, memory.free_bytes / 1024,
                                     memory.kernel_heap_bytes / 1024, memory.tmp_bytes / 1024,
                                     memory.cached_bytes / 1024, memory.shared_bytes / 1024);
        break;
    }
    case Kind::SystemStat:
    {
        if (source.system_status == nullptr)
        {
            return false;
        }
        SystemStatus system = {};
        source.system_status(&system);
        formatted = String::FormatTo(
            buffer, MaximumFileSize, "UptimeMs:\t{}\nCpus:\t{}\nCredentials:\t{}\n",
            system.uptime_milliseconds, system.cpu_count, system.credential_objects);
        size_t used = Length(buffer);
        const uint32_t cpus = system.cpu_count < MaximumCpus ? system.cpu_count : MaximumCpus;
        for (uint32_t cpu = 0; formatted && cpu < cpus; ++cpu)
        {
            formatted = String::FormatTo(buffer + used, MaximumFileSize - used,
                                         "Cpu{}BusyMs:\t{}\n", cpu, system.busy_milliseconds[cpu]);
            used += Length(buffer + used);
        }
        break;
    }
    case Kind::Mounts:
        formatted = FormatMounts(buffer, MaximumMountsFileSize);
        break;
    case Kind::Fsstat:
        formatted = FormatFsstat(buffer, MaximumFsstatFileSize);
        break;
    case Kind::UsbDevices:
        buffer[0] = '\0';
        if (source.usb_devices != nullptr)
        {
            source.usb_devices(buffer, MaximumFileSize);
        }
        formatted = true;
        break;
    case Kind::KernelLog:
        buffer[0] = '\0';
        if (source.kernel_log != nullptr)
        {
            source.kernel_log(buffer, MaximumKernelLogFileSize);
        }
        formatted = true;
        break;
    case Kind::Partitions:
        buffer[0] = '\0';
        if (source.partitions != nullptr)
        {
            source.partitions(buffer, MaximumPartitionsFileSize);
        }
        formatted = true;
        break;
    case Kind::DiskStats:
        buffer[0] = '\0';
        if (source.disk_stats != nullptr)
        {
            source.disk_stats(buffer, MaximumDiskstatsFileSize);
        }
        formatted = true;
        break;
    case Kind::NetStat:
        buffer[0] = '\0';
        if (source.network_stats != nullptr)
        {
            source.network_stats(buffer, MaximumFileSize);
        }
        formatted = true;
        break;
    case Kind::Accounts:
        buffer[0] = '\0';
        if (source.accounts != nullptr)
        {
            buffer[source.accounts(buffer, MaximumAccountsFileSize - 1)] = '\0';
        }
        formatted = true;
        break;
    case Kind::PowerEvents:
        buffer[0] = '\0';
        if (source.power_events != nullptr)
        {
            source.power_events(buffer, MaximumFileSize);
        }
        formatted = true;
        break;
    case Kind::Entropy:
        buffer[0] = '\0';
        if (source.entropy != nullptr)
        {
            source.entropy(buffer, MaximumFileSize);
        }
        formatted = true;
        break;
    case Kind::Clock:
        buffer[0] = '\0';
        if (source.clock != nullptr)
        {
            source.clock(buffer, MaximumFileSize);
        }
        formatted = true;
        break;
    case Kind::Crashes:
        buffer[0] = '\0';
        if (source.crashes != nullptr)
        {
            source.crashes(buffer, MaximumCrashesFileSize);
        }
        formatted = true;
        break;
    case Kind::Battery:
        buffer[0] = '\0';
        if (source.battery != nullptr)
        {
            source.battery(buffer, MaximumFileSize);
        }
        formatted = true;
        break;
    case Kind::Perf:
        buffer[0] = '\0';
        if (source.perf != nullptr)
        {
            source.perf(buffer, MaximumPerfFileSize);
        }
        formatted = true;
        break;
    case Kind::FirmwareTables:
        // Binary: the length is the copy's, not up to a NUL.
        *length =
            source.firmware_tables == nullptr
                ? 0
                : source.firmware_tables(reinterpret_cast<uint8_t*>(buffer), FileCapacity(path));
        return true;
    case Kind::ProcessStatusFile:
    {
        ProcessStatus status = {};
        if (!source.process_status(process_id, &status))
        {
            return false;
        }
        formatted = String::FormatTo(
            buffer, MaximumFileSize,
            "Name:\t{}\nState:\t{} "
            "({})\nPid:\t{}\nPPid:\t{}\nPgid:\t{}\nPages:\t{}\nPeakPages:\t{}\n"
            "ObjectPages:\t{}\nPageLimit:\t{}\nOpenFiles:\t{}\nCpuTimeMs:\t{}\nLastCpu:\t{}"
            "\nStartTimeMs:\t{}\n"
            "Threads:\t{}\n",
            status.name, status.state, StateName(status.state), status.process_id, status.parent_id,
            status.group, status.pages, status.peak_pages, status.object_pages, status.page_limit,
            status.open_files, status.cpu_milliseconds, status.last_cpu, status.start_milliseconds,
            status.threads);
        if (formatted)
        {
            formatted = FormatCredentials(status, buffer + Length(buffer),
                                          MaximumFileSize - Length(buffer));
        }
        break;
    }
    case Kind::NicDebug:
        buffer[0] = '\0';
        formatted = true;
        break;
    case Kind::ProcessMapsFile:
        formatted = FormatMaps(process_id, buffer, MaximumMapsFileSize);
        break;
    case Kind::ProcessViewFile:
        formatted = FormatViewFile(process_id, buffer, MaximumViewFileSize);
        break;
    default:
        return false;
    }
    if (!formatted)
    {
        return false;
    }
    *length = Length(buffer);
    return true;
}

size_t FileCapacity(const char* path)
{
    uint64_t process_id = 0;
    if (path == nullptr)
    {
        return MaximumFileSize;
    }
    switch (Classify(path, &process_id))
    {
    case Kind::KernelLog:
        return MaximumKernelLogFileSize;
    case Kind::Partitions:
        return MaximumPartitionsFileSize;
    case Kind::Mounts:
        return MaximumMountsFileSize;
    case Kind::Fsstat:
        return MaximumFsstatFileSize;
    case Kind::DiskStats:
        return MaximumDiskstatsFileSize;
    case Kind::Perf:
        return MaximumPerfFileSize;
    case Kind::Crashes:
        return MaximumCrashesFileSize;
    case Kind::Accounts:
        return MaximumAccountsFileSize;
    case Kind::FirmwareTables:
    {
        const uint64_t needed =
            source.firmware_tables == nullptr ? 0 : source.firmware_tables(nullptr, 0);
        return needed == 0                              ? 1
               : needed < MaximumFirmwareTablesFileSize ? static_cast<size_t>(needed)
                                                        : MaximumFirmwareTablesFileSize;
    }
    case Kind::NicDebug:
        return MaximumRequestFileSize;
    case Kind::ProcessMapsFile:
        return MaximumMapsFileSize;
    case Kind::ProcessViewFile:
        return MaximumViewFileSize;
    default:
        return MaximumFileSize;
    }
}

bool IsRequestFile(const char* path)
{
#ifdef FEATHEROS_PROBE
    uint64_t process_id = 0;
    return path != nullptr && Classify(path, &process_id) == Kind::NicDebug;
#else
    (void)path;
    return false;
#endif
}

bool IsRequestNumber(uint64_t serial_number)
{
#ifdef FEATHEROS_PROBE
    return serial_number == SerialNumber(Kind::NicDebug, 0);
#else
    (void)serial_number;
    return false;
#endif
}

void SetRequestHandler(RequestHandler handler)
{
#ifdef FEATHEROS_PROBE
    request_handler = handler;
#else
    (void)handler;
#endif
}

size_t RunRequest(const char* request, size_t request_length, char* reply, size_t capacity)
{
    if (capacity == 0)
    {
        return 0;
    }
    reply[0] = '\0';
#ifdef FEATHEROS_PROBE
    if (request_handler == nullptr)
    {
        return 0;
    }
    const size_t length = request_handler(request, request_length, reply, capacity);
    return length < capacity ? length : 0;
#else
    (void)request;
    (void)request_length;
    return 0;
#endif
}

bool ReadsVolumes(const char* path)
{
    uint64_t process_id = 0;
    return path != nullptr && Classify(path, &process_id) == Kind::Fsstat;
}

bool IsDirectory(const char* path)
{
    uint64_t process_id = 0;
    if (path == nullptr)
    {
        return false;
    }
    const Kind kind = Classify(path, &process_id);
    return kind == Kind::Root || kind == Kind::ProcessDirectory;
}

bool Find(const char* path, uint64_t* serial_number, bool* directory)
{
    uint64_t process_id = 0;
    if (path == nullptr || serial_number == nullptr || directory == nullptr)
    {
        return false;
    }
    const Kind kind = Classify(path, &process_id);
    *serial_number = SerialNumber(kind, process_id);
    *directory = kind == Kind::Root || kind == Kind::ProcessDirectory;
    return kind != Kind::None;
}

namespace
{

bool SetProcessEntry(Filesystem::DirectoryEntry* entry, uint64_t process_id)
{
    char name[24];
    if (!String::FormatTo(name, sizeof(name), "{}", process_id))
    {
        return false;
    }
    SetEntry(entry, name, Kind::ProcessDirectory, process_id);
    return true;
}

} // namespace

bool AttributesOf(const char* path, Attributes* attributes)
{
    uint64_t process_id = 0;
    if (path == nullptr || attributes == nullptr)
    {
        return false;
    }
    const Kind kind = Classify(path, &process_id);
    if (kind == Kind::None)
    {
        return false;
    }
    *attributes = DescribeNode(kind, process_id);
    return true;
}

bool AttributesOfNumber(uint64_t serial_number, Attributes* attributes)
{
    if (attributes == nullptr)
    {
        return false;
    }
    Kind kind = Kind::None;
    uint64_t process_id = 0;
    if (serial_number >= FirstProcessSerialNumber)
    {
        const uint64_t index = serial_number - FirstProcessSerialNumber;
        process_id = index / 4;
        kind = index % 4 == 0   ? Kind::ProcessDirectory
               : index % 4 == 1 ? Kind::ProcessStatusFile
               : index % 4 == 2 ? Kind::ProcessMapsFile
                                : Kind::ProcessViewFile;
    }
    else
    {
        for (size_t fixed = 0; fixed < FixedCount; ++fixed)
        {
            if (SerialNumber(FixedKinds[fixed], 0) == serial_number)
            {
                kind = FixedKinds[fixed];
            }
        }
        if (serial_number == RootSerialNumber)
        {
            kind = Kind::Root;
        }
        if (IsRequestNumber(serial_number))
        {
            kind = Kind::NicDebug;
        }
    }
    if (kind == Kind::None)
    {
        return false;
    }
    *attributes = DescribeNode(kind, process_id);
    return true;
}

bool ReadDirectory(const char* path, uint32_t index, Filesystem::DirectoryEntry* entry)
{
    uint64_t process_id = 0;
    if (path == nullptr || entry == nullptr)
    {
        return false;
    }
    const Kind kind = Classify(path, &process_id);
    if (kind == Kind::ProcessDirectory)
    {
        constexpr const char* ProcessNames[] = {StatusName, MapsName, ViewName};
        constexpr Kind ProcessKinds[] = {Kind::ProcessStatusFile, Kind::ProcessMapsFile,
                                         Kind::ProcessViewFile};
        if (index >= 3)
        {
            return false;
        }
        SetEntry(entry, ProcessNames[index], ProcessKinds[index], process_id);
        return true;
    }
    if (kind != Kind::Root)
    {
        return false;
    }
    if (index < FixedCount)
    {
        SetEntry(entry, FixedNames[index], FixedKinds[index]);
        return true;
    }
    if (source.process_at == nullptr || !source.process_at(index - FixedCount, &process_id))
    {
        return false;
    }
    return SetProcessEntry(entry, process_id);
}

bool ListsById(const char* path)
{
    return *path == '\0' && source.process_from != nullptr;
}

void ReadRootFrom(uint64_t* cursor, Filesystem::DirectoryEntry* entries, uint32_t capacity,
                  uint32_t* count)
{
    *count = 0;
    for (; *cursor < FixedCount && *count < capacity; ++*cursor)
    {
        entries[*count] = {};
        SetEntry(&entries[(*count)++], FixedNames[*cursor], FixedKinds[*cursor]);
    }
    // Past the fixed names the cursor is FixedCount more than the lowest id still to list.
    uint64_t process_id = 0;
    while (*count < capacity && source.process_from != nullptr &&
           source.process_from(*cursor - FixedCount, &process_id))
    {
        entries[*count] = {};
        if (!SetProcessEntry(&entries[*count], process_id))
        {
            break;
        }
        ++*count;
        *cursor = FixedCount + process_id + 1;
    }
}

} // namespace FeatherOS::Procfs
