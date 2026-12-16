#ifndef FEATHEROS_USER_HARDWARE_REPORT_H
#define FEATHEROS_USER_HARDWARE_REPORT_H

#include <stddef.h>

namespace FeatherOS::User::HardwareReport
{

constexpr size_t MaximumDiskName = 16;
constexpr size_t MaximumCandidates = 8;
constexpr size_t MaximumTableFileName = 16;
constexpr size_t MaximumTableFiles = 64;

struct Candidate
{
    char disk[MaximumDiskName];
    char partition[MaximumDiskName];
    bool removable;
};

// The FAT16 partitions of the writable, not ejected USB disks in the text of /proc/partitions:
// the only places --save may mount. Many USB sticks do not report themselves removable.
size_t FindLogCandidates(const char* partitions, Candidate* out, size_t capacity);

// --save's last line. The kernel ejects only removable disks.
void FormatSaved(char* out, size_t capacity, const char* report, const Candidate& chosen);

struct TableFile
{
    size_t offset;
    size_t length;
    char name[MaximumTableFileName];
};

// The ACPI tables in /proc/acpi, back to back, as files named after their lowercased signature,
// a repeat numbered from 2 ("ssdt2.dat"). Stops at a header that is short or runs past the end.
size_t SplitTables(const unsigned char* data, size_t size, TableFile* out, size_t capacity);

// Whether a kernel log line belongs to the report's short hardware section.
bool IsHardwareLine(const char* line, size_t length);

// Whether `wanted` is one of the process names.
bool NameListed(const char* const* names, size_t count, const char* wanted);

// What the kernel log says about the local APIC and the framebuffer's mapping. The kernel logs
// nothing for the defaults, so those are "unknown" once the ring has lost the log's first line.
const char* ApicSummary(const char* log);
const char* FramebufferSummary(const char* log);

} // namespace FeatherOS::User::HardwareReport

#endif
