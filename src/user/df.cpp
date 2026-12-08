#include "command_line.h"
#include "libc/fsstat_table.h"

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/statvfs.h>

namespace
{

namespace Fsstat = FeatherOS::LibC::Fsstat;

constexpr char Help[] =
    "usage: df [path...]\n"
    "Prints the space of each mounted volume, or of the volume that holds each\n"
    "path, in 1 KiB units. A volume with no space counts (/system, /dev,\n"
    "/proc) shows 0 and a dash.";

bool ReadTable(char* text, size_t* length)
{
    FILE* file = fopen("/proc/fsstat", "r");
    if (file == nullptr)
    {
        return false;
    }
    *length = fread(text, 1, Fsstat::MaximumTextSize, file);
    const bool failed = ferror(file) != 0;
    fclose(file);
    return !failed;
}

unsigned long long Kilobytes(uint64_t blocks, uint64_t block_bytes)
{
    return static_cast<unsigned long long>(blocks * block_bytes / 1024);
}

void PrintHeader()
{
    printf("%-16s %10s %10s %10s %5s %s\n", "Mounted on", "1K-blocks", "Used", "Available", "Use%",
           "Mode");
}

void PrintLine(const Fsstat::Entry& entry)
{
    const uint64_t used_blocks = entry.total_blocks - entry.free_blocks;
    char percent[8] = "-";
    if (entry.total_blocks != 0)
    {
        snprintf(percent, sizeof(percent), "%llu%%",
                 static_cast<unsigned long long>((used_blocks * 100 + entry.total_blocks - 1) /
                                                 entry.total_blocks));
    }
    char point[PATH_MAX];
    Fsstat::CopyPoint(entry, point, sizeof(point));
    printf("%-16s %10llu %10llu %10llu %5s %s\n", point,
           Kilobytes(entry.total_blocks, entry.block_bytes),
           Kilobytes(used_blocks, entry.block_bytes),
           Kilobytes(entry.free_blocks, entry.block_bytes), percent, entry.read_only ? "ro" : "rw");
}

} // namespace

int main(int argc, char** argv)
{
    if (FeatherOS::User::HelpRequested(argc, argv))
    {
        puts(Help);
        return 0;
    }
    char* text = static_cast<char*>(malloc(Fsstat::MaximumTextSize));
    size_t length = 0;
    if (text == nullptr || !ReadTable(text, &length))
    {
        printf("df: /proc/fsstat: %s\n", strerror(errno));
        free(text);
        return 1;
    }
    int status = 0;
    bool header_printed = false;
    if (argc == 1)
    {
        PrintHeader();
        const char* cursor = text;
        Fsstat::Entry entry = {};
        while (Fsstat::NextEntry(&cursor, text + length, &entry))
        {
            PrintLine(entry);
        }
    }
    for (int index = 1; index < argc; ++index)
    {
        char resolved[PATH_MAX];
        Fsstat::Entry entry = {};
        if (realpath(argv[index], resolved) == nullptr)
        {
            printf("df: %s: %s\n", argv[index], strerror(errno));
            status = 1;
        }
        else if (!Fsstat::Find(text, length, resolved, &entry))
        {
            printf("df: %s: no mount found\n", argv[index]);
            status = 1;
        }
        else
        {
            if (!header_printed)
            {
                PrintHeader();
                header_printed = true;
            }
            PrintLine(entry);
        }
    }
    free(text);
    return status;
}
