#include <stdio.h>
#include <stdlib.h>
#include <string>
#include <unistd.h>

int main(int argc, char** argv)
{
    const char* path_env = getenv("PATH");
    const std::string path = path_env == nullptr ? "/bin:/usr/bin" : path_env;
    int status = 0;
    for (int i = 1; i < argc; ++i)
    {
        const std::string name = argv[i];
        bool found = false;
        if (name.find('/') != std::string::npos)
        {
            found = access(name.c_str(), X_OK) == 0;
            if (found)
            {
                printf("%s\n", name.c_str());
            }
        }
        else
        {
            size_t from = 0;
            while (!found && from <= path.size())
            {
                size_t end = path.find(':', from);
                if (end == std::string::npos)
                {
                    end = path.size();
                }
                const std::string dir = end == from ? "." : path.substr(from, end - from);
                std::string candidate = dir;
                candidate += '/';
                candidate += name;
                if (access(candidate.c_str(), X_OK) == 0)
                {
                    printf("%s\n", candidate.c_str());
                    found = true;
                }
                from = end + 1;
            }
        }
        if (!found)
        {
            status = 1;
        }
    }
    return status;
}
