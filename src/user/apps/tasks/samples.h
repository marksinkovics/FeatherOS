#ifndef FEATHEROS_USER_APPS_TASKS_SAMPLES_H
#define FEATHEROS_USER_APPS_TASKS_SAMPLES_H

#include "user/process_table.h"

#include <stddef.h>
#include <stdint.h>

#include <string>
#include <vector>

namespace FeatherOS::TasksApp
{

constexpr size_t MaximumDisks = 16;
constexpr size_t MaximumInterfaces = 16;

struct MemoryUsage
{
    uint64_t total_kilobytes;
    uint64_t free_kilobytes;
};

struct DiskUsage
{
    std::string name;
    uint64_t sector_bytes;
    uint64_t read_sectors;
    uint64_t written_sectors;
};

struct InterfaceUsage
{
    std::string name;
    bool up;
    uint64_t rx_bytes;
    uint64_t rx_packets;
    uint64_t tx_bytes;
    uint64_t tx_packets;
    uint64_t rx_dropped;
};

// Everything one read of /proc gives, and when it was read (milliseconds on the kernel's clock).
struct Sample
{
    uint64_t time_milliseconds = 0;
    User::SystemInfo system = {};
    std::vector<User::ProcessInfo> processes;
    MemoryUsage memory = {};
    std::vector<DiskUsage> disks;
    std::vector<InterfaceUsage> interfaces;
};

// "MemTotal:\t<n> kB" and "MemFree:\t<n> kB"; false when either is missing.
bool ParseMemory(const char* text, MemoryUsage* memory);

// One line per disk, "name sector_bytes read_sectors written_sectors". A line that does not read
// is left out, and so is everything past MaximumDisks.
void ParseDiskStats(const char* text, std::vector<DiskUsage>* disks);

// One line per interface, "name up rx_bytes rx_packets tx_bytes tx_packets rx_dropped".
void ParseNetStat(const char* text, std::vector<InterfaceUsage>* interfaces);

// False when /proc/stat does not read; a missing diskstats or netstat is an empty list.
bool ReadSample(Sample* sample);

} // namespace FeatherOS::TasksApp

#endif
