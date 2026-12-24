#include "tool_io.h"

#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

using namespace FeatherOS::User::Tools;

int main(int argc, char** argv)
{
    int flags = O_WRONLY | O_CREAT | O_TRUNC;
    std::vector<int> outputs;
    for (int i = 1; i < argc; ++i)
    {
        if (strcmp(argv[i], "-a") == 0)
        {
            flags = O_WRONLY | O_CREAT | O_APPEND;
        }
        else if (strcmp(argv[i], "-i") != 0)
        {
            const int fd = open(argv[i], flags, 0644);
            if (fd < 0)
            {
                ReportError("tee", argv[i], errno);
                continue;
            }
            outputs.push_back(fd);
        }
    }
    char buffer[4096];
    ssize_t count;
    while ((count = read(0, buffer, sizeof(buffer))) > 0)
    {
        const std::string chunk(buffer, static_cast<size_t>(count));
        WriteAll(1, chunk);
        for (const int fd : outputs)
        {
            WriteAll(fd, chunk);
        }
    }
    for (const int fd : outputs)
    {
        close(fd);
    }
    return 0;
}
