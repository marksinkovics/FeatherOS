#include "compile_split.h"

#include <cstddef>

namespace FeatherOS::User
{

namespace
{

bool EndsWith(const std::string& text, const char* suffix)
{
    const std::string tail(suffix);
    return text.size() >= tail.size() &&
           text.compare(text.size() - tail.size(), tail.size(), tail) == 0;
}

bool IsSource(const std::string& argument)
{
    for (const char* suffix : {".c", ".cc", ".cpp", ".cxx", ".C", ".m", ".S", ".i", ".ii"})
    {
        if (EndsWith(argument, suffix))
        {
            return true;
        }
    }
    return false;
}

bool TakesValue(const std::string& argument)
{
    for (const char* option :
         {"-o", "-I", "-D", "-include", "-isystem", "-iquote", "-idirafter", "-x", "-T", "-L", "-l",
          "-MF", "-MT", "-Xclang", "-Xlinker", "-target"})
    {
        if (argument == option)
        {
            return true;
        }
    }
    return false;
}

bool StopsBeforeLink(const std::string& argument)
{
    return argument == "-c" || argument == "-S" || argument == "-E" || argument == "-###" ||
           argument == "-v" || argument == "-fsyntax-only" || argument == "--version" ||
           argument == "-cc1" || argument.compare(0, 2, "-M") == 0;
}

std::string Stem(const std::string& path)
{
    const std::size_t slash = path.rfind('/');
    std::string name = slash == std::string::npos ? path : path.substr(slash + 1);
    const std::size_t dot = name.rfind('.');
    return dot == std::string::npos ? name : name.substr(0, dot);
}

} // namespace

CompileSplit SplitCompileAndLink(const std::vector<std::string>& arguments)
{
    CompileSplit split;
    std::vector<std::size_t> sources;
    for (std::size_t index = 1; index < arguments.size(); index++)
    {
        const std::string& argument = arguments[index];
        if (StopsBeforeLink(argument))
        {
            return split;
        }
        if (TakesValue(argument))
        {
            index++;
        }
        else if (!argument.empty() && argument[0] != '-' && IsSource(argument))
        {
            sources.push_back(index);
        }
    }
    if (sources.empty())
    {
        return split;
    }

    std::vector<std::string> flags;
    flags.push_back(arguments[0]);
    split.link.push_back(arguments[0]);
    std::size_t next = 0;
    for (std::size_t index = 1; index < arguments.size(); index++)
    {
        const std::string& argument = arguments[index];
        const bool isSource = next < sources.size() && sources[next] == index;
        if (isSource)
        {
            next++;
            split.objects.push_back("." + Stem(argument) + "." + std::to_string(next) + ".o");
            split.link.push_back(split.objects.back());
            continue;
        }
        split.link.push_back(argument);
        const bool value = TakesValue(argument) && index + 1 < arguments.size();
        if (value)
        {
            split.link.push_back(arguments[++index]);
        }
        const bool linkerOnly =
            argument == "-o" || argument == "-l" || argument == "-L" || argument == "-T" ||
            argument == "-Xlinker" || argument.compare(0, 2, "-l") == 0 ||
            argument.compare(0, 2, "-L") == 0 || argument.compare(0, 4, "-Wl,") == 0;
        if (argument[0] == '-' && !linkerOnly)
        {
            flags.push_back(argument);
            if (value)
            {
                flags.push_back(arguments[index]);
            }
        }
    }
    for (std::size_t item = 0; item < sources.size(); item++)
    {
        std::vector<std::string> compile = flags;
        compile.push_back("-c");
        compile.push_back(arguments[sources[item]]);
        compile.push_back("-o");
        compile.push_back(split.objects[item]);
        split.compiles.push_back(compile);
    }
    split.needed = true;
    return split;
}

} // namespace FeatherOS::User
