#include "link_shim.h"

#include <cstddef>

namespace FeatherOS::User
{

namespace
{

bool IsDriverOption(const std::string& argument)
{
    return argument == "-nostdlib" || argument == "-nostartfiles" || argument == "-nodefaultlibs" ||
           argument == "-m64" || argument == "-m32" || argument == "-pie" ||
           argument == "-no-pie" || argument == "-static" ||
           argument.compare(0, 10, "--ld-path=") == 0;
}

} // namespace

std::vector<std::string> LinkerArguments(const std::vector<std::string>& gccArguments)
{
    std::vector<std::string> out;
    for (std::size_t index = 0; index < gccArguments.size(); index++)
    {
        const std::string& argument = gccArguments[index];
        if (IsDriverOption(argument))
        {
            continue;
        }
        if (argument == "-Xlinker" && index + 1 < gccArguments.size())
        {
            out.push_back(gccArguments[++index]);
        }
        else if (argument.compare(0, 4, "-Wl,") == 0)
        {
            std::size_t start = 4;
            while (start <= argument.size())
            {
                std::size_t comma = argument.find(',', start);
                if (comma == std::string::npos)
                {
                    comma = argument.size();
                }
                if (comma > start)
                {
                    out.push_back(argument.substr(start, comma - start));
                }
                start = comma + 1;
            }
        }
        else
        {
            out.push_back(argument);
        }
    }
    return out;
}

} // namespace FeatherOS::User
