#include "command_line.h"

#include <fcntl.h>
#include <stdio.h>
#include <unistd.h>

constexpr char Help[] = "usage: dmesg\n"
                        "Prints the kernel log, as far back as its 64 KiB ring reaches: the lines\n"
                        "the kernel wrote with a KERN/ prefix, oldest first. Page it with\n"
                        "dmesg | head -n 60 and dmesg | tail -n 60.";

int main(int argc, char** argv)
{
    if (FeatherOS::User::HelpRequested(argc, argv))
    {
        puts(Help);
        return 0;
    }
    if (argc != 1)
    {
        puts("usage: dmesg");
        return 1;
    }
    const int descriptor = open("/proc/kmsg", O_RDONLY);
    if (descriptor < 0)
    {
        puts("dmesg: cannot open /proc/kmsg");
        return 1;
    }
    // Whole blocks: stdout is line buffered, and a write per line into a pipe costs a task switch
    // each.
    char block[4096];
    ssize_t count;
    while ((count = read(descriptor, block, sizeof(block))) > 0)
    {
        ssize_t done = 0;
        while (done < count)
        {
            const ssize_t written = write(1, block + done, static_cast<size_t>(count - done));
            if (written <= 0)
            {
                close(descriptor);
                return 1;
            }
            done += written;
        }
    }
    close(descriptor);
    if (count < 0)
    {
        puts("dmesg: read failed");
        return 1;
    }
    return 0;
}
