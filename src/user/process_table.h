#ifndef FEATHEROS_USER_PROCESS_TABLE_H
#define FEATHEROS_USER_PROCESS_TABLE_H

#include <stddef.h>

#include <vector>

// What ps, top and Task Manager read from /proc: each process's status and the system's CPU
// counters.
namespace FeatherOS::User
{

constexpr size_t MaximumListedProcesses = 64;
constexpr size_t MaximumListedCpus = 16;
// What ReadProcessTable into a vector keeps at most; /proc lists far fewer.
constexpr size_t MaximumReadProcesses = 4096;

struct ProcessInfo
{
    unsigned long long pid;
    unsigned long long parent;
    unsigned long long group;
    unsigned long long pages;
    unsigned long long cpu_milliseconds;
    unsigned long long start_milliseconds;
    unsigned long long last_cpu;
    unsigned long long threads;
    // The effective user, the one whose rights the process acts with, and the real one.
    unsigned long long user;
    unsigned long long real_user;
    char state;
    char name[40];
};

struct SystemInfo
{
    unsigned long long uptime_milliseconds;
    unsigned long long cpus;
    unsigned long long busy_milliseconds[MaximumListedCpus];
};

namespace ProcessTableDetail
{

// The value after "Key:\t" on the line that starts with key, or nullptr.
const char* FindValue(const char* text, const char* key);

bool ReadNumber(const char* text, const char* key, unsigned long long* value);

} // namespace ProcessTableDetail

// False if a field is missing, as when the status came from a different kernel.
bool ParseProcessStatus(const char* text, ProcessInfo* info);

bool ParseSystemStat(const char* text, SystemInfo* info);

// "M:SS.hh", as ps shows CPU time: minutes, seconds and hundredths.
void FormatCpuTime(unsigned long long milliseconds, char* text, size_t size);

// Tenths of a percent of one CPU: busy for all of wall gives 1000.
unsigned long long CpuPermille(unsigned long long busy, unsigned long long wall);

// What a process used between two samples: `previous` is null for a process the first sample did
// not have, or one that is not the same process (a reused ID has another start time). A counter
// that went backwards counts as no use, and a process that started inside the interval is measured
// over the time since it started. Tenths of a percent of one CPU.
unsigned long long ProcessPermille(const ProcessInfo* previous, const ProcessInfo& current,
                                   const SystemInfo& before, const SystemInfo& after);

// CPU time all CPUs used between two samples, and the share of all their time (tenths of a
// percent).
unsigned long long SystemBusyMilliseconds(const SystemInfo& before, const SystemInfo& after);
unsigned long long SystemPermille(const SystemInfo& before, const SystemInfo& after);

bool ReadSmallFile(const char* path, char* text, size_t size);

// Every process /proc lists, in ascending ID; processes that exit while it is read are left out.
size_t ReadProcessTable(ProcessInfo* table, size_t capacity);

// The same, with no limit but MaximumReadProcesses; the vector is replaced.
size_t ReadProcessTable(std::vector<ProcessInfo>* table);

bool ReadSystemInfo(SystemInfo* info);

} // namespace FeatherOS::User

#endif
