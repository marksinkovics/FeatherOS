#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <vector>
#include <unistd.h>

int main(int argc, char** argv)
{
    bool directory = false;
    bool dry = false;
    std::string templ;
    for (int i = 1; i < argc; ++i)
    {
        if (strcmp(argv[i], "-d") == 0)
        {
            directory = true;
        }
        else if (strcmp(argv[i], "-u") == 0)
        {
            dry = true;
        }
        else if (strncmp(argv[i], "--tmpdir", 8) == 0 || strcmp(argv[i], "-t") == 0 ||
                 strcmp(argv[i], "-q") == 0)
        {
        }
        else
        {
            templ = argv[i];
        }
    }
    if (templ.empty())
    {
        const char* tmp = getenv("TMPDIR");
        templ = std::string(tmp == nullptr ? "/tmp" : tmp) + "/tmp.XXXXXXXXXX";
    }
    std::vector<char> buffer(templ.begin(), templ.end());
    buffer.push_back('\0');
    if (dry)
    {
        printf("%s\n", templ.c_str());
        return 0;
    }
    if (directory ? mkdtemp(buffer.data()) == nullptr : mkstemp(buffer.data()) < 0)
    {
        perror("mktemp");
        return 1;
    }
    printf("%s\n", buffer.data());
    return 0;
}
