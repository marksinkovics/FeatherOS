#include "user/debug/debugger.h"
#include "user/debug/system_tracee.h"

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

namespace
{

using namespace FeatherOS::Debug;

constexpr size_t MaximumProgramBytes = 256U << 20;

bool ReadFile(const std::string& path, std::vector<uint8_t>* contents)
{
    const int file = open(path.c_str(), O_RDONLY);
    if (file < 0)
    {
        return false;
    }
    uint8_t chunk[16384];
    ssize_t count;
    while (contents->size() < MaximumProgramBytes && (count = read(file, chunk, sizeof(chunk))) > 0)
    {
        contents->insert(contents->end(), chunk, chunk + count);
    }
    close(file);
    return !contents->empty();
}

std::string FindProgram(const std::string& name)
{
    if (name.find('/') != std::string::npos)
    {
        return name;
    }
    std::string search = "/bin:/opt/bin";
    if (const char* path = getenv("PATH"); path != nullptr && *path != '\0')
    {
        search = path;
    }
    size_t begin = 0;
    while (begin <= search.size())
    {
        size_t end = search.find(':', begin);
        end = end == std::string::npos ? search.size() : end;
        const std::string candidate = search.substr(begin, end - begin) + "/" + name;
        struct stat info;
        if (stat(candidate.c_str(), &info) == 0)
        {
            return candidate;
        }
        begin = end + 1;
    }
    return name;
}

} // namespace

int main(int argc, char** argv)
{
    int first = 1;
    const char* script_path = nullptr;
    uint64_t attach_process = 0;
    if (argc > 3 && strcmp(argv[1], "-p") == 0)
    {
        attach_process = strtoull(argv[2], nullptr, 10);
        argv += 2;
        argc -= 2;
    }
    if (argc > 3 && strcmp(argv[1], "-x") == 0)
    {
        script_path = argv[2];
        first = 3;
    }
    if (argc <= first)
    {
        fprintf(stderr, "usage: fdb [-p pid] [-x commands] <program> [args]\n");
        return 2;
    }
    argv += first - 1;
    argc -= first - 1;
    std::string command_line = argv[1];
    for (int index = 2; index < argc; ++index)
    {
        command_line += std::string(" ") + argv[index];
    }
    std::vector<uint8_t> image;
    SymbolTable symbols;
    if (!ReadFile(FindProgram(argv[1]), &image) || !symbols.Load(image.data(), image.size()))
    {
        printf("fdb: no symbols for %s; only addresses will work\n", argv[1]);
    }
    DwarfInfo dwarf;
    const bool has_lines = dwarf.Load(std::move(image));

    SystemTracee tracee;
    Debugger debugger(tracee, NativeArch(), symbols,
                      [](const std::string& text)
                      {
                          fputs(text.c_str(), stdout);
                          fflush(stdout);
                      });
    debugger.SetCommandLine(command_line);
    if (has_lines)
    {
        debugger.SetDebugInfo(&dwarf);
        debugger.SetSourceReader(
            [](const std::string& path, std::string* text)
            {
                std::vector<uint8_t> contents;
                if (!ReadFile(path, &contents))
                {
                    return false;
                }
                text->assign(contents.begin(), contents.end());
                return true;
            });
    }
    printf("fdb: %s, %zu function symbols; help lists the commands\n", argv[1], symbols.Count());
    if (has_lines)
    {
        printf("fdb: line information for %zu functions\n", dwarf.FunctionCount());
    }
    if (attach_process != 0 && !debugger.Attach(attach_process))
    {
        return 1;
    }
    if (script_path != nullptr)
    {
        std::vector<uint8_t> commands;
        if (!ReadFile(script_path, &commands))
        {
            printf("fdb: cannot read %s\n", script_path);
        }
        else if (!debugger.ExecuteScript(std::string(commands.begin(), commands.end())))
        {
            return 0;
        }
    }
    char line[512];
    for (;;)
    {
        fputs("(fdb) ", stdout);
        fflush(stdout);
        if (fgets(line, sizeof(line), stdin) == nullptr || !debugger.Execute(line))
        {
            break;
        }
    }
    debugger.Kill();
    return 0;
}
