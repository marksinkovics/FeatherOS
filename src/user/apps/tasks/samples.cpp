#include "user/apps/tasks/samples.h"

#include <stdlib.h>
#include <string.h>

namespace FeatherOS::TasksApp
{

namespace
{

constexpr size_t MaximumNameLength = 31;

bool ReadKilobytes(const char* text, const char* key, uint64_t* value)
{
    const char* found = User::ProcessTableDetail::FindValue(text, key);
    if (found == nullptr || *found < '0' || *found > '9')
    {
        return false;
    }
    char* end = nullptr;
    *value = strtoull(found, &end, 10);
    return strncmp(end, " kB", 3) == 0;
}

// Splits a line into its name and then `count` numbers; false unless it has exactly those.
bool ReadFields(const char* line, size_t length, std::string* name, uint64_t* numbers, size_t count)
{
    const std::string text(line, length);
    const char* cursor = text.c_str();
    const size_t name_length = strcspn(cursor, " ");
    if (name_length == 0 || name_length > MaximumNameLength || cursor[name_length] != ' ')
    {
        return false;
    }
    name->assign(cursor, name_length);
    cursor += name_length;
    for (size_t index = 0; index < count; ++index)
    {
        if (*cursor != ' ' || cursor[1] < '0' || cursor[1] > '9')
        {
            return false;
        }
        char* end = nullptr;
        numbers[index] = strtoull(cursor + 1, &end, 10);
        cursor = end;
    }
    return *cursor == '\0';
}

template <typename Handler> void ForEachLine(const char* text, Handler handler)
{
    for (const char* line = text; *line != '\0';)
    {
        const char* end = strchr(line, '\n');
        const size_t length = end != nullptr ? static_cast<size_t>(end - line) : strlen(line);
        handler(line, length);
        if (end == nullptr)
        {
            break;
        }
        line = end + 1;
    }
}

} // namespace

bool ParseMemory(const char* text, MemoryUsage* memory)
{
    return ReadKilobytes(text, "MemTotal", &memory->total_kilobytes) &&
           ReadKilobytes(text, "MemFree", &memory->free_kilobytes);
}

void ParseDiskStats(const char* text, std::vector<DiskUsage>* disks)
{
    disks->clear();
    ForEachLine(text,
                [disks](const char* line, size_t length)
                {
                    DiskUsage disk = {};
                    uint64_t numbers[3];
                    if (disks->size() < MaximumDisks &&
                        ReadFields(line, length, &disk.name, numbers, 3))
                    {
                        disk.sector_bytes = numbers[0];
                        disk.read_sectors = numbers[1];
                        disk.written_sectors = numbers[2];
                        disks->push_back(disk);
                    }
                });
}

void ParseNetStat(const char* text, std::vector<InterfaceUsage>* interfaces)
{
    interfaces->clear();
    ForEachLine(text,
                [interfaces](const char* line, size_t length)
                {
                    InterfaceUsage interface = {};
                    uint64_t numbers[6];
                    if (interfaces->size() < MaximumInterfaces &&
                        ReadFields(line, length, &interface.name, numbers, 6))
                    {
                        interface.up = numbers[0] != 0;
                        interface.rx_bytes = numbers[1];
                        interface.rx_packets = numbers[2];
                        interface.tx_bytes = numbers[3];
                        interface.tx_packets = numbers[4];
                        interface.rx_dropped = numbers[5];
                        interfaces->push_back(interface);
                    }
                });
}

bool ReadSample(Sample* sample)
{
    *sample = {};
    if (!User::ReadSystemInfo(&sample->system))
    {
        return false;
    }
    sample->time_milliseconds = sample->system.uptime_milliseconds;
    User::ReadProcessTable(&sample->processes);
    char text[4096];
    if (User::ReadSmallFile("/proc/meminfo", text, sizeof(text)))
    {
        ParseMemory(text, &sample->memory);
    }
    if (User::ReadSmallFile("/proc/diskstats", text, sizeof(text)))
    {
        ParseDiskStats(text, &sample->disks);
    }
    if (User::ReadSmallFile("/proc/netstat", text, sizeof(text)))
    {
        ParseNetStat(text, &sample->interfaces);
    }
    return true;
}

} // namespace FeatherOS::TasksApp
