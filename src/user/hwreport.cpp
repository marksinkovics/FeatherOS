#include "command_line.h"
#include "hardware_report.h"
#include "process_table.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <featheros.h>
#include <featheros/disk.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

namespace
{

namespace Report = FeatherOS::User::HardwareReport;

constexpr char Usage[] = "usage: hwreport [--save | --crash]";
constexpr char Help[] =
    "usage: hwreport [--save | --crash]\n"
    "Prints what this machine is to the kernel: the screen, the local APIC, the timer's\n"
    "calibration, the USB devices, the disks, the network ('net' and /proc/netstat; with an\n"
    "Intel e1000e NIC also 'dhcp' for at most 10 s and /proc/netstat again), 'fbbench --quick'\n"
    "(which paints the screen for a moment) and the kernel log. --save, for uid 0, writes it\n"
    "to logs/report-N.txt on the log partition of a FeatherOS USB stick, then ejects the\n"
    "stick, or only unmounts the partition when the stick does not report itself removable.\n"
    "On x86-64 --save also copies the firmware's ACPI tables to logs/acpi-N/, one file each.\n"
    "The report has '== crashes' (/proc/crashes: the programs a fault or a fatal signal ended)\n"
    "and '== faults' (the kernel log's fault lines with context). --crash, for uid 0 (init runs\n"
    "it after a crash), writes those and the last 200 log lines to logs/crash-N.txt, unmounts the\n"
    "partition and does not eject; the name goes to /tmp/crash-saved.";

// tools/make_usb_stick.sh puts this file on the log partition; no other volume is written.
constexpr char Marker[] = "featheros-log";
constexpr unsigned MaximumReports = 999;
constexpr size_t LogCapacity = 64 * 1024;
constexpr size_t PartitionsCapacity = 8 * 1024;
constexpr size_t TablesCapacity = 1024 * 1024;
constexpr size_t PathSize = 96;
constexpr size_t NetStatCapacity = 2 * 1024;
constexpr size_t CrashesCapacity = 8 * 1024;
constexpr size_t FaultsCapacity = 16 * 1024;
constexpr size_t CrashLogLines = 200;
constexpr char SavedNamePath[] = "/tmp/crash-saved";
// Long enough for a few DHCP discovers, an offer and the request.
constexpr unsigned DhcpSeconds = 10;

char kernel_log[LogCapacity + 1];
char partitions[PartitionsCapacity + 1];
char netstat[NetStatCapacity + 1];
char crashes[CrashesCapacity + 1];
char faults[FaultsCapacity + 1];

struct Output
{
    int descriptor;
    int error;

    void Bytes(const char* text, size_t length)
    {
        while (length != 0 && error == 0)
        {
            const ssize_t written = write(descriptor, text, length);
            if (written <= 0)
            {
                error = written < 0 ? errno : EIO;
                return;
            }
            text += written;
            length -= static_cast<size_t>(written);
        }
    }

    void Text(const char* text)
    {
        Bytes(text, strlen(text));
    }

    void Line(const char* first, const char* second = "", const char* third = "")
    {
        Text(first);
        Text(second);
        Text(third);
        Text("\n");
    }
};

// The whole file, or its first capacity bytes, as a string. Returns 0 or an errno value.
int ReadText(const char* path, char* buffer, size_t capacity)
{
    buffer[0] = '\0';
    const int descriptor = open(path, O_RDONLY);
    if (descriptor < 0)
    {
        return errno;
    }
    size_t length = 0;
    int error = 0;
    while (length < capacity)
    {
        const ssize_t got = read(descriptor, buffer + length, capacity - length);
        if (got <= 0)
        {
            error = got < 0 ? errno : 0;
            break;
        }
        length += static_cast<size_t>(got);
    }
    buffer[length] = '\0';
    close(descriptor);
    return error;
}

// Runs the program for at most limit_seconds (0: until it exits), then stops it with SIGTERM.
void Run(Output& output, const char* title, char* const* arguments, unsigned limit_seconds = 0)
{
    output.Line("== ", title);
    posix_spawn_file_actions_t actions;
    int error = posix_spawn_file_actions_init(&actions);
    pid_t child = 0;
    if (error == 0)
    {
        error = posix_spawn_file_actions_adddup2(&actions, output.descriptor, STDOUT_FILENO);
        if (error == 0)
        {
            error = posix_spawn_file_actions_adddup2(&actions, output.descriptor, STDERR_FILENO);
        }
        if (error == 0)
        {
            error = posix_spawn(&child, arguments[0], &actions, nullptr, arguments, environ);
        }
        posix_spawn_file_actions_destroy(&actions);
    }
    if (error != 0)
    {
        output.Line("not run: ", strerror(error));
        return;
    }
    int status = 0;
    if (limit_seconds > 0)
    {
        for (unsigned waited = 0; waited < limit_seconds; ++waited)
        {
            if (waitpid(child, &status, WNOHANG) == child)
            {
                output.Line(WIFEXITED(status) && WEXITSTATUS(status) == 0 ? "exited" : "failed");
                return;
            }
            sleep(1);
        }
        kill(child, SIGTERM);
        waitpid(child, &status, 0);
        output.Line("stopped after the time limit");
        return;
    }
    if (waitpid(child, &status, 0) != child || !WIFEXITED(status) || WEXITSTATUS(status) != 0)
    {
        output.Line("failed");
    }
}

void HardwareLines(Output& output)
{
    const char* line = kernel_log;
    while (*line != '\0')
    {
        const char* end = strchr(line, '\n');
        const size_t length = end != nullptr ? static_cast<size_t>(end - line) : strlen(line);
        if (Report::IsHardwareLine(line, length))
        {
            output.Bytes(line, length);
            output.Text("\n");
        }
        line += end != nullptr ? length + 1 : length;
    }
}

void CrashSections(Output& output)
{
    output.Line("== crashes");
    const int error = ReadText("/proc/crashes", crashes, CrashesCapacity);
    if (error != 0)
    {
        output.Line(strerror(error));
    }
    else if (Report::NoCrashes(crashes))
    {
        output.Line("none");
    }
    else
    {
        output.Text(crashes);
    }
    output.Line("== faults");
    if (Report::FaultExcerpt(kernel_log, faults, sizeof(faults)) == 0)
    {
        output.Line("none");
    }
    else
    {
        output.Text(faults);
    }
}

void ShowNetStat(Output& output, const char* title)
{
    output.Line(title);
    const int error = ReadText("/proc/netstat", netstat, NetStatCapacity);
    if (error != 0)
    {
        output.Line(strerror(error));
    }
    output.Text(netstat);
}

bool DhcpClientRunning()
{
    static FeatherOS::User::ProcessInfo table[FeatherOS::User::MaximumListedProcesses];
    const char* names[FeatherOS::User::MaximumListedProcesses];
    const size_t count =
        FeatherOS::User::ReadProcessTable(table, FeatherOS::User::MaximumListedProcesses);
    for (size_t index = 0; index < count; ++index)
    {
        names[index] = table[index].name;
    }
    return Report::NameListed(names, count, "dhcp");
}

void SkipDhcp(Output& output)
{
    output.Line("== dhcp (skipped)");
    featheros_network settings = {};
    char address[INET_ADDRSTRLEN] = "none";
    if (featheros_network_settings(nullptr, &settings, 0) == 0 && settings.ipv4_address.s_addr != 0)
    {
        inet_ntop(AF_INET, &settings.ipv4_address, address, sizeof(address));
    }
    output.Line("the boot dhcp client already configured the network; address ", address);
}

void WriteReport(Output& output)
{
    const int log_error = ReadText("/proc/kmsg", kernel_log, LogCapacity);
    output.Line("FeatherOS hardware report");
    output.Line("== summary");
    if (log_error != 0)
    {
        output.Line("/proc/kmsg: ", strerror(log_error), " (run as uid 0: sudo hwreport)");
    }
    else
    {
#if defined(__x86_64__)
        output.Line("local APIC: ", Report::ApicSummary(kernel_log));
        output.Line("framebuffer: ", Report::FramebufferSummary(kernel_log));
#endif
        HardwareLines(output);
    }
    CrashSections(output);

    char lsusb[] = "/system/lsusb";
    char* lsusb_arguments[] = {lsusb, nullptr};
    Run(output, "lsusb", lsusb_arguments);

    output.Line("== /proc/partitions");
    const int partitions_error = ReadText("/proc/partitions", partitions, PartitionsCapacity);
    if (partitions_error != 0)
    {
        output.Line(strerror(partitions_error));
    }
    output.Text(partitions);

    char net[] = "/system/net";
    char* net_arguments[] = {net, nullptr};
    Run(output, "net", net_arguments);
    ShowNetStat(output, "== /proc/netstat");
    // The e1000e lines tell whether frames left and arrived; a DHCP attempt makes traffic.
    if (strstr(netstat, "e1000e:") != nullptr)
    {
        if (DhcpClientRunning())
        {
            SkipDhcp(output);
        }
        else
        {
            char dhcp[] = "/system/dhcp";
            char* dhcp_arguments[] = {dhcp, nullptr};
            Run(output, "dhcp (stopped after 10 s)", dhcp_arguments, DhcpSeconds);
            ShowNetStat(output, "== /proc/netstat after dhcp");
        }
        ReadText("/proc/kmsg", kernel_log, LogCapacity);
    }

    char fbbench[] = "/system/fbbench";
    char quick[] = "--quick";
    char* fbbench_arguments[] = {fbbench, quick, nullptr};
    Run(output, "fbbench --quick", fbbench_arguments);

    output.Line("== dmesg");
    output.Text(kernel_log);
    output.Line("== end");
}

// -1 with the reason printed. The new file's name is left in name, its number in number_out.
int CreateReport(const char* directory, char* name, size_t capacity, unsigned* number_out)
{
    char path[PathSize];
    snprintf(path, sizeof(path), "%s/logs", directory);
    if (mkdir(path, 0755) != 0 && errno != EEXIST)
    {
        fprintf(stderr, "hwreport: logs: %s\n", strerror(errno));
        return -1;
    }
    for (unsigned number = 1; number <= MaximumReports; ++number)
    {
        snprintf(name, capacity, "logs/report-%u.txt", number);
        snprintf(path, sizeof(path), "%s/%s", directory, name);
        const int descriptor = open(path, O_WRONLY | O_CREAT | O_EXCL, 0644);
        if (descriptor >= 0)
        {
            *number_out = number;
            return descriptor;
        }
        if (errno != EEXIST)
        {
            fprintf(stderr, "hwreport: %s: %s\n", name, strerror(errno));
            return -1;
        }
    }
    fputs("hwreport: logs: no free report number\n", stderr);
    return -1;
}

bool HasMarker(const char* directory)
{
    char path[PathSize];
    snprintf(path, sizeof(path), "%s/%s", directory, Marker);
    struct stat status{};
    return stat(path, &status) == 0;
}

// 0 with the stick's log partition mounted on directory.
int MountLogPartition(const char* directory, Report::Candidate* chosen)
{
    const int error = ReadText("/proc/partitions", partitions, PartitionsCapacity);
    if (error != 0)
    {
        fprintf(stderr, "hwreport: /proc/partitions: %s\n", strerror(error));
        return 1;
    }
    Report::Candidate candidates[Report::MaximumCandidates];
    const size_t count =
        Report::FindLogCandidates(partitions, candidates, Report::MaximumCandidates);
    for (size_t index = 0; index < count; ++index)
    {
        const char* partition = candidates[index].partition;
        // Read-only until the marker is seen: the volume may hold someone's files.
        if (mount(partition, directory, "fat16", MS_RDONLY | MS_NOEXEC, nullptr) != 0)
        {
            fprintf(stderr, "hwreport: %s: %s\n", partition, strerror(errno));
            continue;
        }
        const bool marked = HasMarker(directory);
        if (umount(directory) != 0)
        {
            fprintf(stderr, "hwreport: umount %s: %s\n", partition, strerror(errno));
            return 1;
        }
        if (!marked)
        {
            continue;
        }
        if (mount(partition, directory, "fat16", MS_NOEXEC, nullptr) != 0)
        {
            fprintf(stderr, "hwreport: %s: %s\n", partition, strerror(errno));
            continue;
        }
        if (HasMarker(directory))
        {
            *chosen = candidates[index];
            return 0;
        }
        umount(directory);
    }
    fputs("hwreport: no log partition of a FeatherOS stick found (see /proc/partitions)\n", stderr);
    return 1;
}

bool WriteAll(int descriptor, const unsigned char* data, size_t length)
{
    while (length > 0)
    {
        const ssize_t written = write(descriptor, data, length);
        if (written <= 0)
        {
            return false;
        }
        data += written;
        length -= static_cast<size_t>(written);
    }
    return true;
}

// False with the reason printed. Firmware without ACPI tables (AArch64) saves nothing.
bool SaveTables(const char* directory, unsigned number)
{
    static unsigned char tables[TablesCapacity];
    const int source = open("/proc/acpi", O_RDONLY);
    if (source < 0)
    {
        return true;
    }
    size_t size = 0;
    for (;;)
    {
        const ssize_t count = read(source, tables + size, sizeof(tables) - size);
        if (count <= 0)
        {
            break;
        }
        size += static_cast<size_t>(count);
    }
    close(source);
    Report::TableFile files[Report::MaximumTableFiles];
    const size_t count = Report::SplitTables(tables, size, files, Report::MaximumTableFiles);
    if (count == 0)
    {
        return true;
    }
    char path[PathSize];
    snprintf(path, sizeof(path), "%s/logs/acpi-%u", directory, number);
    if (mkdir(path, 0755) != 0 && errno != EEXIST)
    {
        fprintf(stderr, "hwreport: logs/acpi-%u: %s\n", number, strerror(errno));
        return false;
    }
    for (size_t index = 0; index < count; ++index)
    {
        snprintf(path, sizeof(path), "%s/logs/acpi-%u/%s", directory, number, files[index].name);
        const int descriptor = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        const bool written = descriptor >= 0 && WriteAll(descriptor, tables + files[index].offset,
                                                         files[index].length);
        if (descriptor < 0 || close(descriptor) != 0 || !written)
        {
            fprintf(stderr, "hwreport: logs/acpi-%u/%s: %s\n", number, files[index].name,
                    strerror(errno));
            return false;
        }
    }
    return true;
}

int Save()
{
    if (geteuid() != 0)
    {
        fputs("hwreport: --save needs uid 0 (sudo hwreport --save)\n", stderr);
        return 1;
    }
    char directory[PathSize];
    snprintf(directory, sizeof(directory), "/tmp/.hwreport.%d", static_cast<int>(getpid()));
    if (mkdir(directory, 0700) != 0)
    {
        fprintf(stderr, "hwreport: %s: %s\n", directory, strerror(errno));
        return 1;
    }
    Report::Candidate chosen{};
    if (MountLogPartition(directory, &chosen) != 0)
    {
        rmdir(directory);
        return 1;
    }
    char name[32];
    unsigned number = 0;
    const int descriptor = CreateReport(directory, name, sizeof(name), &number);
    Output output{descriptor, 0};
    if (descriptor >= 0)
    {
        WriteReport(output);
        if (close(descriptor) != 0 && output.error == 0)
        {
            output.error = errno;
        }
        if (output.error != 0)
        {
            fprintf(stderr, "hwreport: %s: %s\n", name, strerror(output.error));
        }
    }
    int result = descriptor >= 0 && output.error == 0 ? 0 : 1;
    if (result == 0 && !SaveTables(directory, number))
    {
        result = 1;
    }
    // Unmounting a FAT16 volume flushes the drive, so a disk that cannot be ejected needs no more.
    if (!chosen.removable)
    {
        if (umount(directory) != 0)
        {
            fprintf(stderr, "hwreport: umount %s: %s\n", chosen.partition, strerror(errno));
            result = 1;
        }
    }
    else if (eject(chosen.disk) != 0)
    {
        fprintf(stderr, "hwreport: eject %s: %s\n", chosen.disk, strerror(errno));
        umount(directory);
        result = 1;
    }
    if (result == 0)
    {
        char saved[160];
        Report::FormatSaved(saved, sizeof(saved), name, chosen);
        puts(saved);
    }
    rmdir(directory);
    return result;
}

// Writes logs/crash-N.txt on the log partition and leaves the stick in place.
int SaveCrash()
{
    if (geteuid() != 0)
    {
        return 1;
    }
    // A machine without a stick is the normal case: the helper stays quiet about it.
    if (freopen("/dev/null", "w", stderr) == nullptr)
    {
        return 1;
    }
    char directory[PathSize];
    snprintf(directory, sizeof(directory), "/tmp/.hwreport.%d", static_cast<int>(getpid()));
    if (mkdir(directory, 0700) != 0)
    {
        return 1;
    }
    Report::Candidate chosen{};
    if (MountLogPartition(directory, &chosen) != 0)
    {
        rmdir(directory);
        return 1;
    }
    char path[PathSize];
    snprintf(path, sizeof(path), "%s/logs", directory);
    int descriptor = -1;
    char name[32] = "";
    if (mkdir(path, 0755) == 0 || errno == EEXIST)
    {
        for (unsigned number = 1; number <= MaximumReports && descriptor < 0; ++number)
        {
            snprintf(name, sizeof(name), "crash-%u.txt", number);
            snprintf(path, sizeof(path), "%s/logs/%s", directory, name);
            descriptor = open(path, O_WRONLY | O_CREAT | O_EXCL, 0644);
            if (descriptor < 0 && errno != EEXIST)
            {
                break;
            }
        }
    }
    int result = 1;
    if (descriptor >= 0)
    {
        ReadText("/proc/kmsg", kernel_log, LogCapacity);
        Output output{descriptor, 0};
        output.Line("FeatherOS crash report");
        CrashSections(output);
        output.Line("== dmesg (last 200 lines)");
        output.Text(Report::TailLines(kernel_log, CrashLogLines));
        output.Line("== end");
        result = close(descriptor) == 0 && output.error == 0 ? 0 : 1;
    }
    // Unmounting a FAT16 volume flushes it; the stick stays plugged in and usable.
    if (umount(directory) != 0)
    {
        result = 1;
    }
    rmdir(directory);
    if (result == 0)
    {
        const int saved = open(SavedNamePath, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (saved >= 0)
        {
            Output note{saved, 0};
            note.Line(name);
            close(saved);
        }
        printf("hwreport: crash report %s on %s\n", name, chosen.partition);
    }
    return result;
}

} // namespace

int main(int argc, char** argv)
{
    if (FeatherOS::User::HelpRequested(argc, argv))
    {
        puts(Help);
        return 0;
    }
    if (argc == 2 && strcmp(argv[1], "--save") == 0)
    {
        return Save();
    }
    if (argc == 2 && strcmp(argv[1], "--crash") == 0)
    {
        return SaveCrash();
    }
    if (argc != 1)
    {
        fprintf(stderr, "%s\n", Usage);
        return 1;
    }
    Output output{STDOUT_FILENO, 0};
    WriteReport(output);
    return output.error == 0 ? 0 : 1;
}
