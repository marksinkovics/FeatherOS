#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(int argc, char** argv)
{
    int status = 0;
    for (int i = 1; i < argc; ++i)
    {
        if (argv[i][0] == '-' && argv[i][1] != '\0')
        {
            continue;
        }
        char buffer[PATH_MAX];
        if (realpath(argv[i], buffer) == nullptr)
        {
            perror(argv[i]);
            status = 1;
        }
        else
        {
            printf("%s\n", buffer);
        }
    }
    return status;
}
