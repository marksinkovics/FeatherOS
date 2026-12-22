#include <stdio.h>

#include <string>
#include <vector>

int main(int argc, char** argv)
{
    const std::vector<std::string> arguments(argv + 1, argv + argc);
    printf("hello from @NAME@, %zu argument(s)\n", arguments.size());
    for (const std::string& argument : arguments)
    {
        printf("  %s\n", argument.c_str());
    }
    return 0;
}
