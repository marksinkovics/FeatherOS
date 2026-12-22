#include <stdio.h>

int main(int argc, char** argv)
{
    printf("sdk-c %d args, first %s\n", argc - 1, argc > 1 ? argv[1] : "none");
    return 0;
}
