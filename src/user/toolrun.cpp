#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <string>
#include <vector>

#include "compile_split.h"
#include "run_limited.h"
#include "tool_launcher.h"

using namespace FeatherOS::User;

namespace
{

constexpr const char* ConfigPath = "/opt/dev/toolrun.conf";
constexpr size_t MaximumEntries = 64;
constexpr size_t MaximumConfigBytes = 4096;

} // namespace

static int RunCommand(const std::vector<std::string>& command, const LauncherEntry& entry)
{
    std::vector<char*> raw;
    raw.reserve(command.size() + 1);
    for (const std::string& argument : command)
    {
        raw.push_back(const_cast<char*>(argument.c_str()));
    }
    raw.push_back(nullptr);
    return RunWithPageLimit("toolrun", entry.program, raw.data(), entry.pages);
}

static int RunSplit(const CompileSplit& split, const LauncherEntry* entry)
{
    int status = 0;
    for (const std::vector<std::string>& compile : split.compiles)
    {
        status = RunCommand(compile, *entry);
        if (status != 0)
        {
            break;
        }
    }
    if (status == 0)
    {
        status = RunCommand(split.link, *entry);
    }
    for (const std::string& object : split.objects)
    {
        remove(object.c_str());
    }
    return status;
}

// Started through a link named after a tool (/opt/dev/clang), it runs the program the table
// names with the page limit it lists: a plain spawn gives a child 16384 pages, too few for
// clang. `toolrun <tool> ...` does the same without the link; `toolrun -l` lists the table.
int main(int argc, char** argv)
{
    FILE* file = fopen(ConfigPath, "r");
    if (file == nullptr)
    {
        fprintf(stderr, "toolrun: %s: cannot open (is the toolchain disk mounted at /opt?)\n",
                ConfigPath);
        return 127;
    }
    static char text[MaximumConfigBytes];
    const size_t length = fread(text, 1, sizeof(text) - 1, file);
    fclose(file);
    text[length] = '\0';
    static LauncherEntry entries[MaximumEntries];
    const size_t count = ParseLauncherConfig(text, entries, MaximumEntries);

    const char* name = LauncherBaseName(argv[0]);
    char** arguments = argv;
    if (strcmp(name, "toolrun") == 0)
    {
        if (argc == 2 && strcmp(argv[1], "-l") == 0)
        {
            for (size_t index = 0; index < count; index++)
            {
                printf("%s %lu %s\n", entries[index].name, entries[index].pages,
                       entries[index].program);
            }
            return 0;
        }
        if (argc < 2)
        {
            fprintf(stderr, "usage: toolrun <tool> [arguments...] | toolrun -l\n");
            return 2;
        }
        name = argv[1];
        arguments = argv + 1;
    }
    const LauncherEntry* entry = FindLauncherEntry(entries, count, name);
    if (entry == nullptr)
    {
        fprintf(stderr, "toolrun: %s: not in %s\n", name, ConfigPath);
        return 127;
    }
    arguments[0] = const_cast<char*>(entry->program);
    if (strncmp(LauncherBaseName(entry->program), "clang", 5) == 0)
    {
        const CompileSplit split = SplitCompileAndLink(
            std::vector<std::string>(arguments, arguments + (argv + argc - arguments)));
        if (split.needed)
        {
            return RunSplit(split, entry);
        }
    }
    return RunWithPageLimit("toolrun", entry->program, arguments, entry->pages);
}
