#include "clang_flags.h"

namespace FeatherOS::Lsp
{

namespace
{

constexpr const char* CompileDatabase = "compile_commands.json";

std::string Quoted(const std::string& value)
{
    std::string out = "'";
    for (const char c : value)
    {
        out += c == '\'' ? "''" : std::string(1, c);
    }
    return out + "'";
}

void Fragment(std::string* out, const char* match, const char* compiler,
              const ToolchainFlags& flags, const std::vector<std::string>& extra)
{
    *out += "If:\n  PathMatch: '";
    *out += match;
    *out += "'\nCompileFlags:\n  Compiler: ";
    *out += compiler;
    *out += "\n  Add:\n";
    std::vector<std::string> all;
    if (!flags.target.empty())
    {
        all.push_back("--target=" + flags.target);
    }
    if (!flags.resource_dir.empty())
    {
        all.push_back("-resource-dir=" + flags.resource_dir);
    }
    all.insert(all.end(), extra.begin(), extra.end());
    for (const std::string& flag : all)
    {
        *out += "    - " + Quoted(flag) + "\n";
    }
}

std::string Join(const std::string& folder, const std::string& name)
{
    return folder + "/" + name;
}

} // namespace

ToolchainFlags ToolchainFlags::Device()
{
    ToolchainFlags flags;
#if defined(__aarch64__) && !defined(__APPLE__)
    flags.target = "aarch64-unknown-none-elf";
#else
    flags.target = "x86_64-unknown-none-elf";
#endif
    flags.resource_dir = "/opt/lib/clang/21";
    flags.c_flags = {"-isystem", "/opt/include", "-std=gnu17"};
    flags.cxx_flags = {"-nostdinc++",      "-isystem",   "/opt/include", "-isystem",
                       "/opt/include/c++", "-std=c++20", "-fexceptions", "-frtti"};
    return flags;
}

std::string ClangdConfig(const ToolchainFlags& flags)
{
    std::string out = std::string(GeneratedMarker) + "\n";
    Fragment(&out, ".*\\.c", "/opt/bin/clang", flags, flags.c_flags);
    out += "---\n";
    Fragment(&out, ".*\\.(cc|cpp|cxx|h|hh|hpp|hxx)", "/opt/bin/clang++", flags, flags.cxx_flags);
    return out;
}

FlagsPlan PrepareFlags(const std::string& folder, const std::string& preferred,
                       const ToolchainFlags& flags, const ReadFn& read, const ExistsFn& exists,
                       const WriteFn& write)
{
    FlagsPlan plan;
    std::vector<std::string> candidates;
    if (!preferred.empty())
    {
        candidates.push_back(Join(folder, preferred));
    }
    candidates.push_back(Join(folder, "build"));
    candidates.push_back(Join(folder, "build-release"));
    candidates.push_back(folder);
    for (const std::string& directory : candidates)
    {
        if (exists(Join(directory, CompileDatabase)))
        {
            plan.server_arguments.push_back("--compile-commands-dir=" + directory);
            return plan;
        }
    }
    if (exists(Join(folder, "compile_flags.txt")))
    {
        return plan;
    }
    const std::string target = Join(folder, ".clangd");
    const std::string text = ClangdConfig(flags);
    std::string current;
    if (exists(target))
    {
        if (!read(target, &current) ||
            current.compare(0, std::char_traits<char>::length(GeneratedMarker), GeneratedMarker) !=
                0)
        {
            return plan;
        }
        if (current == text)
        {
            return plan;
        }
    }
    if (!write(target, text))
    {
        plan.note = "cannot write " + target;
        return plan;
    }
    plan.written = target;
    return plan;
}

void AddCompileDbFlag(std::vector<std::string>* configure)
{
    for (const std::string& argument : *configure)
    {
        if (argument.compare(0, 31, "-DCMAKE_EXPORT_COMPILE_COMMANDS") == 0)
        {
            return;
        }
    }
    configure->push_back(CmakeExportFlag);
}

} // namespace FeatherOS::Lsp
