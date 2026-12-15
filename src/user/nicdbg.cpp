#include "command_line.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

namespace
{

constexpr char Help[] =
    "usage: nicdbg stats | mac <offset> [value] | phy <page> <reg> [value] |\n"
    "              phyat <addr> <page> <reg> [value] | cfg <offset> | reinit\n"
    "Asks the e1000e driver through /proc/nicdbg (uid 0 only): its interrupt and receive\n"
    "counters, a MAC register, a PHY register (page select and MDIO ownership as the driver\n"
    "does them; phyat picks PHY address 1 or 2) or a PCI configuration dword. Numbers are\n"
    "decimal or 0x hex; a value writes the register. reinit resets the device and reruns the PHY\n"
    "bring-up, then starts it again even when a step failed.";

constexpr size_t RequestLimit = 128;

} // namespace

using FeatherOS::User::HelpRequested;

int main(int argc, char** argv)
{
    if (HelpRequested(argc, argv) || argc < 2)
    {
        puts(Help);
        return argc < 2 ? 2 : 0;
    }
    char request[RequestLimit + 1] = {};
    size_t length = 0;
    for (int index = 1; index < argc; ++index)
    {
        const size_t word = strlen(argv[index]);
        if (length + word + 1 > RequestLimit)
        {
            puts("nicdbg: request too long");
            return 2;
        }
        if (index > 1)
        {
            request[length++] = ' ';
        }
        memcpy(request + length, argv[index], word);
        length += word;
    }
    const int file = open("/proc/nicdbg", O_RDWR);
    if (file < 0)
    {
        printf("nicdbg: /proc/nicdbg: %s\n", strerror(errno));
        return 1;
    }
    if (write(file, request, length) != static_cast<ssize_t>(length) ||
        lseek(file, 0, SEEK_SET) != 0)
    {
        printf("nicdbg: %s\n", strerror(errno));
        close(file);
        return 1;
    }
    char reply[4096];
    size_t total = 0;
    for (;;)
    {
        const ssize_t count = read(file, reply + total, sizeof(reply) - 1 - total);
        if (count <= 0)
        {
            break;
        }
        total += static_cast<size_t>(count);
    }
    close(file);
    reply[total] = '\0';
    fputs(reply, stdout);
    return total == 0 || strncmp(reply, "error:", 6) == 0 || strncmp(reply, "failed", 6) == 0 ? 1
                                                                                              : 0;
}
