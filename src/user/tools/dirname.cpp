#include <stdio.h>
#include <string>

int main(int argc, char** argv)
{
    if (argc < 2)
    {
        fprintf(stderr, "usage: dirname string\n");
        return 1;
    }
    std::string path = argv[1];
    while (path.size() > 1 && path.back() == '/')
    {
        path.pop_back();
    }
    const size_t slash = path.rfind('/');
    if (slash == std::string::npos)
    {
        path = ".";
    }
    else
    {
        path.erase(slash);
        while (path.size() > 1 && path.back() == '/')
        {
            path.pop_back();
        }
        if (path.empty())
        {
            path = "/";
        }
    }
    printf("%s\n", path.c_str());
    return 0;
}
