#include "user/debug/elf_symbols.h"
#include "user/profile_report.h"
#include "user/syscall.h"

#include <errno.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ;

namespace
{

using namespace FeatherOS;

bool ReadFile(const char* path, std::vector<uint8_t>* bytes)
{
    FILE* file = fopen(path, "rb");
    if (file == nullptr)
    {
        return false;
    }
    bool ok = fseek(file, 0, SEEK_END) == 0;
    const long size = ok ? ftell(file) : -1;
    ok = ok && size >= 0 && fseek(file, 0, SEEK_SET) == 0;
    if (ok)
    {
        bytes->resize(static_cast<size_t>(size));
        ok = fread(bytes->data(), 1, bytes->size(), file) == bytes->size();
    }
    fclose(file);
    return ok;
}

class ElfSymbolizer : public Profile::Symbolizer
{
public:
    bool Load(const char* path)
    {
        std::vector<uint8_t> bytes;
        return ReadFile(path, &bytes) && table_.Load(bytes.data(), bytes.size());
    }
    std::string Name(uint64_t file_address) const override
    {
        const Debug::Symbol* symbol = table_.Lookup(file_address);
        if (symbol != nullptr)
        {
            return symbol->name;
        }
        char text[24];
        snprintf(text, sizeof(text), "0x%llx", static_cast<unsigned long long>(file_address));
        return text;
    }

private:
    Debug::SymbolTable table_;
};

void Usage()
{
    fprintf(stderr,
            "usage: fprof record [-o file] [-p pages] [-s elf] [-n top] [--stacks] <program> "
            "[arguments...]\n"
            "       fprof report [-s elf] [-n top] [-t percent] [--stacks] <file>\n");
}

bool WriteFile(const char* path, const std::vector<uint8_t>& bytes)
{
    FILE* file = fopen(path, "wb");
    if (file == nullptr)
    {
        return false;
    }
    const bool ok = fwrite(bytes.data(), 1, bytes.size(), file) == bytes.size();
    return fclose(file) == 0 && ok;
}

int Report(const Profile::Profile& profile, const char* elf, size_t top, double tree_percent,
           bool stacks)
{
    if (stacks)
    {
        fputs(Profile::FormatStacks(profile).c_str(), stdout);
    }
    if (elf == nullptr)
    {
        return 0;
    }
    ElfSymbolizer symbols;
    if (!symbols.Load(elf))
    {
        fprintf(stderr, "fprof: cannot read symbols from %s\n", elf);
        return 1;
    }
    fputs(Profile::FormatTop(Profile::Aggregate(profile, symbols), profile.records.size(), top)
              .c_str(),
          stdout);
    if (tree_percent > 0)
    {
        fputs(("\ncall tree\n" + Profile::FormatTree(profile, symbols, tree_percent, 24)).c_str(),
              stdout);
    }
    return 0;
}

int Record(int argc, char** argv)
{
    const char* output = nullptr;
    const char* elf = nullptr;
    unsigned long pages = 0;
    size_t top = 25;
    bool stacks = false;
    int index = 0;
    for (; index < argc && argv[index][0] == '-'; ++index)
    {
        const bool has_value = index + 1 < argc;
        if (strcmp(argv[index], "-o") == 0 && has_value)
        {
            output = argv[++index];
        }
        else if (strcmp(argv[index], "-s") == 0 && has_value)
        {
            elf = argv[++index];
        }
        else if (strcmp(argv[index], "-p") == 0 && has_value)
        {
            pages = strtoul(argv[++index], nullptr, 10);
        }
        else if (strcmp(argv[index], "-n") == 0 && has_value)
        {
            top = strtoul(argv[++index], nullptr, 10);
        }
        else if (strcmp(argv[index], "--stacks") == 0)
        {
            stacks = true;
        }
        else
        {
            Usage();
            return 2;
        }
    }
    if (index >= argc)
    {
        Usage();
        return 2;
    }
    posix_spawnattr_t attributes;
    posix_spawnattr_init(&attributes);
    if (pages != 0 && posix_spawnattr_setpagelimit_np(&attributes, pages) != 0)
    {
        fprintf(stderr, "fprof: cannot set the page limit\n");
        return 2;
    }
    pid_t child = 0;
    const int spawned =
        posix_spawn(&child, argv[index], nullptr, &attributes, argv + index, environ);
    posix_spawnattr_destroy(&attributes);
    if (spawned != 0)
    {
        fprintf(stderr, "fprof: %s: %s\n", argv[index], strerror(spawned));
        return 127;
    }
    User::TraceBlock block = {};
    const uint64_t base = User::Trace(User::TraceRequest::ProfileStart, child, &block);
    if (base >= User::SyscallErrorBase)
    {
        fprintf(stderr, "fprof: cannot profile process %d (error %llu)\n", static_cast<int>(child),
                static_cast<unsigned long long>(base));
        return 1;
    }
    Profile::Profile profile = {};
    profile.header.image_base = base;
    uint64_t next = 1;
    int status = 0;
    bool done = false;
    std::vector<User::ProfileRecord> batch(64);
    const auto drain = [&]
    {
        for (;;)
        {
            User::TraceBlock read = {};
            read.address = next;
            read.buffer = reinterpret_cast<uint64_t>(batch.data());
            read.length = batch.size() * sizeof(User::ProfileRecord);
            const uint64_t count = User::Trace(User::TraceRequest::ProfileRead, child, &read);
            if (count >= User::SyscallErrorBase || count == 0)
            {
                return;
            }
            if (batch[0].sequence > next)
            {
                profile.header.dropped += batch[0].sequence - next;
            }
            profile.records.insert(profile.records.end(), batch.begin(),
                                   batch.begin() + static_cast<std::ptrdiff_t>(count));
            next = batch[count - 1].sequence + 1;
        }
    };
    while (!done)
    {
        usleep(50000);
        done = waitpid(child, &status, WNOHANG) == child;
        drain();
    }
    User::TraceBlock stop = {};
    User::Trace(User::TraceRequest::ProfileStop, child, &stop);
    fprintf(stderr, "fprof: %zu samples, %llu dropped, image base 0x%llx, status %d\n",
            profile.records.size(), static_cast<unsigned long long>(profile.header.dropped),
            static_cast<unsigned long long>(base), status);
    if (output != nullptr && !WriteFile(output, Profile::Serialize(profile)))
    {
        fprintf(stderr, "fprof: cannot write %s\n", output);
        return 1;
    }
    return Report(profile, elf, top, 0, stacks);
}

int ReportCommand(int argc, char** argv)
{
    const char* elf = nullptr;
    size_t top = 25;
    double tree = 0;
    bool stacks = false;
    int index = 0;
    for (; index < argc && argv[index][0] == '-'; ++index)
    {
        const bool has_value = index + 1 < argc;
        if (strcmp(argv[index], "-s") == 0 && has_value)
        {
            elf = argv[++index];
        }
        else if (strcmp(argv[index], "-n") == 0 && has_value)
        {
            top = strtoul(argv[++index], nullptr, 10);
        }
        else if (strcmp(argv[index], "-t") == 0 && has_value)
        {
            tree = strtod(argv[++index], nullptr);
        }
        else if (strcmp(argv[index], "--stacks") == 0)
        {
            stacks = true;
        }
        else
        {
            Usage();
            return 2;
        }
    }
    if (index != argc - 1)
    {
        Usage();
        return 2;
    }
    std::vector<uint8_t> bytes;
    Profile::Profile profile;
    if (!ReadFile(argv[index], &bytes) || !Profile::Parse(bytes.data(), bytes.size(), &profile))
    {
        fprintf(stderr, "fprof: %s is not a profile\n", argv[index]);
        return 1;
    }
    return Report(profile, elf, top, tree, stacks);
}

} // namespace

int main(int argc, char** argv)
{
    if (argc >= 3 && strcmp(argv[1], "record") == 0)
    {
        return Record(argc - 2, argv + 2);
    }
    if (argc >= 3 && strcmp(argv[1], "report") == 0)
    {
        return ReportCommand(argc - 2, argv + 2);
    }
    Usage();
    return 2;
}
