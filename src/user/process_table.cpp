#include "process_table.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace FeatherOS::User
{

namespace ProcessTableDetail
{

const char* FindValue(const char* text, const char* key)
{
    const size_t key_length = strlen(key);
    for (const char* line = text; *line != '\0';)
    {
        if (strncmp(line, key, key_length) == 0 && line[key_length] == ':' &&
            line[key_length + 1] == '\t')
        {
            return line + key_length + 2;
        }
        const char* end = strchr(line, '\n');
        if (end == nullptr)
        {
            break;
        }
        line = end + 1;
    }
    return nullptr;
}

bool ReadNumber(const char* text, const char* key, unsigned long long* value)
{
    const char* found = FindValue(text, key);
    if (found == nullptr || *found < '0' || *found > '9')
    {
        return false;
    }
    char* end = nullptr;
    *value = strtoull(found, &end, 10);
    return *end == '\n' || *end == '\0';
}

} // namespace ProcessTableDetail

namespace
{

// "Uid:\treal\teffective\tsaved".
bool ReadUsers(const char* text, ProcessInfo* info)
{
    const char* found = ProcessTableDetail::FindValue(text, "Uid");
    if (found == nullptr)
    {
        return false;
    }
    char* end = nullptr;
    info->real_user = strtoull(found, &end, 10);
    if (end == found || *end != '\t')
    {
        return false;
    }
    const char* second = end + 1;
    info->user = strtoull(second, &end, 10);
    return end != second && (*end == '\t' || *end == '\n' || *end == '\0');
}

bool ReadProcess(const char* directory_name, ProcessInfo* info)
{
    char path[48];
    char text[1024];
    snprintf(path, sizeof(path), "/proc/%s/status", directory_name);
    return ReadSmallFile(path, text, sizeof(text)) && ParseProcessStatus(text, info);
}

} // namespace

bool ParseProcessStatus(const char* text, ProcessInfo* info)
{
    using namespace ProcessTableDetail;
    const char* name = FindValue(text, "Name");
    const char* state = FindValue(text, "State");
    if (name == nullptr || state == nullptr || !ReadNumber(text, "Pid", &info->pid) ||
        !ReadNumber(text, "PPid", &info->parent) || !ReadNumber(text, "Pgid", &info->group) ||
        !ReadNumber(text, "Pages", &info->pages) ||
        !ReadNumber(text, "CpuTimeMs", &info->cpu_milliseconds) ||
        !ReadNumber(text, "LastCpu", &info->last_cpu) ||
        !ReadNumber(text, "StartTimeMs", &info->start_milliseconds) ||
        !ReadNumber(text, "Threads", &info->threads) || !ReadUsers(text, info))
    {
        return false;
    }
    size_t length = strcspn(name, "\n");
    length = length < sizeof(info->name) - 1 ? length : sizeof(info->name) - 1;
    memcpy(info->name, name, length);
    info->name[length] = '\0';
    info->state = *state;
    return true;
}

bool ParseSystemStat(const char* text, SystemInfo* info)
{
    using namespace ProcessTableDetail;
    if (!ReadNumber(text, "UptimeMs", &info->uptime_milliseconds) ||
        !ReadNumber(text, "Cpus", &info->cpus) || info->cpus == 0)
    {
        return false;
    }
    info->cpus = info->cpus < MaximumListedCpus ? info->cpus : MaximumListedCpus;
    for (unsigned long long cpu = 0; cpu < info->cpus; ++cpu)
    {
        char key[24];
        snprintf(key, sizeof(key), "Cpu%lluBusyMs", cpu);
        if (!ReadNumber(text, key, &info->busy_milliseconds[cpu]))
        {
            return false;
        }
    }
    return true;
}

void FormatCpuTime(unsigned long long milliseconds, char* text, size_t size)
{
    snprintf(text, size, "%llu:%02llu.%02llu", milliseconds / 60000, milliseconds / 1000 % 60,
             milliseconds % 1000 / 10);
}

unsigned long long CpuPermille(unsigned long long busy, unsigned long long wall)
{
    return wall == 0 ? 0 : (busy * 1000 + wall / 2) / wall;
}

unsigned long long ProcessPermille(const ProcessInfo* previous, const ProcessInfo& current,
                                   const SystemInfo& before, const SystemInfo& after)
{
    if (previous != nullptr && previous->start_milliseconds != current.start_milliseconds)
    {
        previous = nullptr;
    }
    const unsigned long long wall = after.uptime_milliseconds > before.uptime_milliseconds
                                        ? after.uptime_milliseconds - before.uptime_milliseconds
                                        : 0;
    const unsigned long long base = previous != nullptr ? previous->cpu_milliseconds : 0;
    const unsigned long long used =
        current.cpu_milliseconds > base ? current.cpu_milliseconds - base : 0;
    const unsigned long long since_start =
        after.uptime_milliseconds > current.start_milliseconds
            ? after.uptime_milliseconds - current.start_milliseconds
            : 0;
    return CpuPermille(used, previous != nullptr || since_start > wall ? wall : since_start);
}

unsigned long long SystemBusyMilliseconds(const SystemInfo& before, const SystemInfo& after)
{
    unsigned long long busy = 0;
    for (unsigned long long cpu = 0; cpu < after.cpus && cpu < before.cpus; ++cpu)
    {
        busy += after.busy_milliseconds[cpu] > before.busy_milliseconds[cpu]
                    ? after.busy_milliseconds[cpu] - before.busy_milliseconds[cpu]
                    : 0;
    }
    return busy;
}

unsigned long long SystemPermille(const SystemInfo& before, const SystemInfo& after)
{
    const unsigned long long wall = after.uptime_milliseconds > before.uptime_milliseconds
                                        ? after.uptime_milliseconds - before.uptime_milliseconds
                                        : 0;
    return CpuPermille(SystemBusyMilliseconds(before, after), wall * after.cpus);
}

bool ReadSmallFile(const char* path, char* text, size_t size)
{
    FILE* file = fopen(path, "r");
    if (file == nullptr)
    {
        return false;
    }
    const size_t length = fread(text, 1, size - 1, file);
    fclose(file);
    text[length] = '\0';
    return length > 0;
}

size_t ReadProcessTable(ProcessInfo* table, size_t capacity)
{
    DIR* directory = opendir("/proc");
    if (directory == nullptr)
    {
        return 0;
    }
    size_t count = 0;
    for (const dirent* entry = readdir(directory); entry != nullptr && count < capacity;
         entry = readdir(directory))
    {
        if (entry->d_type == DT_DIR && ReadProcess(entry->d_name, &table[count]))
        {
            ++count;
        }
    }
    closedir(directory);
    return count;
}

size_t ReadProcessTable(std::vector<ProcessInfo>* table)
{
    table->clear();
    DIR* directory = opendir("/proc");
    if (directory == nullptr)
    {
        return 0;
    }
    for (const dirent* entry = readdir(directory);
         entry != nullptr && table->size() < MaximumReadProcesses; entry = readdir(directory))
    {
        ProcessInfo info = {};
        if (entry->d_type == DT_DIR && ReadProcess(entry->d_name, &info))
        {
            table->push_back(info);
        }
    }
    closedir(directory);
    return table->size();
}

bool ReadSystemInfo(SystemInfo* info)
{
    char text[1024];
    return ReadSmallFile("/proc/stat", text, sizeof(text)) && ParseSystemStat(text, info);
}

} // namespace FeatherOS::User
