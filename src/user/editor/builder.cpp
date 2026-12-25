#include "builder.h"

#include "diagnostics.h"

namespace FeatherOS::Editor
{

namespace
{

std::string FirstLine(const std::string& text)
{
    const size_t end = text.find_first_of("\r\n");
    return text.substr(0, end);
}

std::string Trim(const std::string& text)
{
    const size_t begin = text.find_first_not_of(" \t");
    if (begin == std::string::npos)
    {
        return {};
    }
    return text.substr(begin, text.find_last_not_of(" \t") - begin + 1);
}

} // namespace

bool BuildPlan::Runnable() const
{
    return !argv.empty();
}

std::string BuildPlan::Chip() const
{
    return Runnable() ? name + " . " + file : note;
}

BuildPlan DetectBackend(const std::string& folder, const ExistsFn& exists)
{
    BuildPlan plan;
    auto has = [&](const char* name) { return exists(folder + "/" + name); };
    if (has("build.ninja"))
    {
        plan = {Backend::Ninja, "ninja", "build.ninja", {"ninja", "-C", folder}, {}};
    }
    else if (has("Makefile"))
    {
        plan = {Backend::Make, "make", "Makefile", {"make", "-C", folder}, {}};
    }
    else if (has("feather.build"))
    {
        plan.backend = Backend::Feather;
        plan.name = "feather";
        plan.file = "feather.build";
        plan.note = "feather.build generator not available yet";
    }
    else if (has("CMakeLists.txt"))
    {
        plan.backend = Backend::CMake;
        plan.file = "CMakeLists.txt";
        plan.note = "CMake not available yet";
    }
    else
    {
        plan.note = "nothing to build in " + folder;
    }
    return plan;
}

RunTarget ResolveRunTarget(const std::string& folder, const ReadFn& read, const ExistsFn& exists)
{
    RunTarget target;
    std::string text;
    if (read(folder + "/.code/run", &text))
    {
        const std::string line = Trim(FirstLine(text));
        size_t start = 0;
        while (start < line.size())
        {
            const size_t end = line.find_first_of(" \t", start);
            std::string word = line.substr(start, end == std::string::npos ? end : end - start);
            if (target.argv.empty() && word.find('/') != std::string::npos && word.front() != '/')
            {
                word = ResolvePath(folder, word);
            }
            target.argv.push_back(word);
            start = end == std::string::npos ? line.size() : line.find_first_not_of(" \t", end);
            if (start == std::string::npos)
            {
                break;
            }
        }
        if (!target.argv.empty())
        {
            return target;
        }
    }
    if (read(folder + "/.code/target", &text))
    {
        const std::string name = Trim(FirstLine(text));
        if (!name.empty() && exists(folder + "/" + name))
        {
            target.argv = {ResolvePath(folder, name)};
            return target;
        }
    }
    target.error = "no run target: create .code/run";
    return target;
}

} // namespace FeatherOS::Editor
