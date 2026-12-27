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

std::string Child(const std::string& folder, const std::string& name)
{
    std::string path = folder;
    path += '/';
    path += name;
    return path;
}

std::vector<std::string> Words(const std::string& text)
{
    std::vector<std::string> words;
    size_t at = 0;
    while ((at = text.find_first_not_of(" \t", at)) != std::string::npos)
    {
        const size_t end = text.find_first_of(" \t", at);
        words.push_back(text.substr(at, end == std::string::npos ? end : end - at));
        at = end == std::string::npos ? text.size() : end;
    }
    return words;
}

// Makefile: a `run` target is `make run`; else the dependency of `all` (or the first target)
// that exists as a file.
bool MakefileTarget(const std::string& folder, const std::string& text, const ExistsFn& exists,
                    RunTarget* target)
{
    std::string first;
    std::string all_dependency;
    bool has_run = false;
    size_t at = 0;
    while (at < text.size())
    {
        size_t end = text.find('\n', at);
        if (end == std::string::npos)
        {
            end = text.size();
        }
        const std::string line = text.substr(at, end - at);
        at = end + 1;
        const size_t colon = line.find(':');
        if (line.empty() || line[0] == '\t' || line[0] == ' ' || line[0] == '#' || line[0] == '.' ||
            colon == std::string::npos || colon == 0 || line.find_first_of("=%$", 0) < colon ||
            (colon + 1 < line.size() && line[colon + 1] == '='))
        {
            continue;
        }
        const std::string name = Trim(line.substr(0, colon));
        if (name == "run")
        {
            has_run = true;
        }
        else if (name == "all" && all_dependency.empty())
        {
            const auto dependencies = Words(line.substr(colon + 1));
            if (!dependencies.empty())
            {
                all_dependency = dependencies[0];
            }
        }
        else if (first.empty() && name != "clean" && name.find(' ') == std::string::npos)
        {
            first = name;
        }
    }
    if (has_run)
    {
        target->argv = {"make", "run"};
        target->label = "make run";
        return true;
    }
    for (const std::string& name : {all_dependency, first})
    {
        if (!name.empty() && exists(Child(folder, name)))
        {
            target->argv = {ResolvePath(folder, name)};
            target->label = "Makefile: " + name;
            return true;
        }
    }
    return false;
}

// build.ninja: the last non-phony output that exists as a file.
bool NinjaTarget(const std::string& folder, const std::string& text, const ExistsFn& exists,
                 RunTarget* target)
{
    size_t at = 0;
    std::string found;
    while (at < text.size())
    {
        size_t end = text.find('\n', at);
        if (end == std::string::npos)
        {
            end = text.size();
        }
        const std::string line = text.substr(at, end - at);
        at = end + 1;
        const size_t colon = line.find(':');
        if (line.compare(0, 6, "build ") != 0 || colon == std::string::npos)
        {
            continue;
        }
        const auto rule = Words(line.substr(colon + 1));
        const std::string name = Trim(line.substr(6, colon - 6));
        if (!rule.empty() && rule[0] != "phony" && !name.empty() &&
            name.find(' ') == std::string::npos && exists(Child(folder, name)))
        {
            found = name;
        }
    }
    if (found.empty())
    {
        return false;
    }
    target->argv = {ResolvePath(folder, found)};
    target->label = "build.ninja: " + found;
    return true;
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

BuildPlan DetectBackend(const std::string& folder, const ExistsFn& exists, const NewerFn& newer,
                        const ReadFn& read)
{
    BuildPlan plan;
    auto has = [&](const char* name) { return exists(Child(folder, name)); };
    if (has("build.ninja"))
    {
        plan.backend = Backend::Ninja;
        plan.name = "ninja";
        plan.file = "build.ninja";
        plan.argv = {"ninja", "-C", folder};
        plan.clean_argv = {"ninja", "-C", folder, "-t", "clean"};
    }
    else if (has("Makefile"))
    {
        plan.backend = Backend::Make;
        plan.name = "make";
        plan.file = "Makefile";
        plan.argv = {"make", "-C", folder};
        plan.clean_argv = {"make", "-C", folder, "clean"};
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
        const std::string build = folder + "/build";
        plan.backend = Backend::CMake;
        plan.name = "cmake";
        plan.file = "CMakeLists.txt";
        plan.argv = {"ninja", "-C", build};
        plan.directory = build;
        plan.clean_path = build;
        const bool configured = exists(build + "/build.ninja");
        std::string cache;
        const bool untyped =
            configured && read && read(build + "/CMakeCache.txt", &cache) &&
            (cache.find("\nCMAKE_BUILD_TYPE:STRING=\n") != std::string::npos ||
             cache.find("\nCMAKE_CXX_FLAGS_DEBUG:STRING=-g\n") != std::string::npos);
        if (!configured || untyped ||
            (newer && newer(folder + "/CMakeLists.txt", build + "/build.ninja")))
        {
            plan.prepare = {"cmake", "-G", "Ninja", "-S", folder, "-B", build};
            if (!configured || untyped)
            {
                // The device's compiler config defaults to -O1, which folds locals away and
                // drops lines; -O0 is not the CMake default for Debug.
                plan.prepare.push_back("-DCMAKE_BUILD_TYPE=Debug");
                plan.prepare.push_back("-DCMAKE_C_FLAGS_DEBUG=-O0 -g -fno-omit-frame-pointer");
                plan.prepare.push_back("-DCMAKE_CXX_FLAGS_DEBUG=-O0 -g -fno-omit-frame-pointer");
            }
        }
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
            target.label = ".code/run";
            return target;
        }
    }
    if (read(folder + "/.code/target", &text))
    {
        const std::string name = Trim(FirstLine(text));
        if (!name.empty() && exists(Child(folder, name)))
        {
            target.argv = {ResolvePath(folder, name)};
            target.label = ".code/target: " + name;
            return target;
        }
    }
    if (read(folder + "/build/build.ninja", &text))
    {
        // `build app: CXX_EXECUTABLE_LINKER__app_Debug objects...`
        size_t at = 0;
        while ((at = text.find("_EXECUTABLE_LINKER__", at)) != std::string::npos)
        {
            const size_t begin = text.rfind('\n', at);
            const size_t line = begin == std::string::npos ? 0 : begin + 1;
            const size_t colon = text.find(':', line);
            at += 1;
            if (text.compare(line, 6, "build ") != 0 || colon == std::string::npos || colon > at)
            {
                continue;
            }
            const std::string name = Trim(text.substr(line + 6, colon - line - 6));
            if (!name.empty() && name.find(' ') == std::string::npos)
            {
                target.argv = {ResolvePath(folder + "/build", name)};
                target.label = "build/build.ninja: " + name;
                return target;
            }
        }
    }
    if (read(folder + "/Makefile", &text) && MakefileTarget(folder, text, exists, &target))
    {
        return target;
    }
    if (read(folder + "/build.ninja", &text) && NinjaTarget(folder, text, exists, &target))
    {
        return target;
    }
    if (exists(folder + "/hello"))
    {
        target.argv = {ResolvePath(folder, "hello")};
        target.label = "hello";
        return target;
    }
    target.error = "no run target: create .code/run";
    return target;
}

} // namespace FeatherOS::Editor
