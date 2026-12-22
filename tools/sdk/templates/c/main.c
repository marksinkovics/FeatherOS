#include <stdio.h>

int main(int argc, char** argv)
{
    printf("hello from @NAME@, %d argument(s)\n", argc - 1);
    for (int index = 1; index < argc; ++index)
    {
        printf("  %s\n", argv[index]);
    }
    return 0;
}
