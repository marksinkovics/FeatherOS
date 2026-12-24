#include <stdio.h>
#include <string.h>
#include <string>

int main(int argc, char** argv)
{
    if (argc < 2)
    {
        fprintf(stderr, "usage: basename string [suffix]\n");
        return 1;
    }
    std::string path = argv[1];
    while (path.size() > 1 && path.back() == '/')
    {
        path.pop_back();
    }
    if (path != "/")
    {
        const size_t slash = path.rfind('/');
        if (slash != std::string::npos)
        {
            path.erase(0, slash + 1);
        }
        if (argc > 2)
        {
            const std::string suffix = argv[2];
            if (path.size() > suffix.size() &&
                path.compare(path.size() - suffix.size(), suffix.size(), suffix) == 0)
            {
                path.erase(path.size() - suffix.size());
            }
        }
    }
    printf("%s\n", path.c_str());
    return 0;
}
