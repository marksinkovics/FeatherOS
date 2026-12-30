#include <catch2/catch_test_macros.hpp>

#include "user/lsp/clang_flags.h"

#include <map>
#include <set>

using namespace FeatherOS::Lsp;

namespace
{

struct Files
{
    std::map<std::string, std::string> contents;
    bool writable = true;

    ExistsFn Exists()
    {
        return [this](const std::string& path) { return contents.count(path) != 0; };
    }
    ReadFn Read()
    {
        return [this](const std::string& path, std::string* text)
        {
            const auto found = contents.find(path);
            if (found == contents.end())
            {
                return false;
            }
            *text = found->second;
            return true;
        };
    }
    WriteFn Write()
    {
        return [this](const std::string& path, const std::string& text)
        {
            if (!writable)
            {
                return false;
            }
            contents[path] = text;
            return true;
        };
    }
};

ToolchainFlags Sample()
{
    ToolchainFlags flags;
    flags.target = "x86_64-unknown-none-elf";
    flags.resource_dir = "/opt/lib/clang/21";
    flags.c_flags = {"-isystem", "/opt/include"};
    flags.cxx_flags = {"-nostdinc++", "-isystem", "/opt/include/c++"};
    return flags;
}

} // namespace

TEST_CASE("clang flags: a simple project gets a generated .clangd", "[lsp][flags]")
{
    Files files;
    const FlagsPlan plan =
        PrepareFlags("/p", "", Sample(), files.Read(), files.Exists(), files.Write());
    CHECK(plan.server_arguments.empty());
    CHECK(plan.written == "/p/.clangd");
    const std::string& text = files.contents["/p/.clangd"];
    CHECK(text.compare(0, std::string(GeneratedMarker).size(), GeneratedMarker) == 0);
    CHECK(text.find("--target=x86_64-unknown-none-elf") != std::string::npos);
    CHECK(text.find("-resource-dir=/opt/lib/clang/21") != std::string::npos);
    CHECK(text.find("PathMatch: '.*\\.c'") != std::string::npos);
    CHECK(text.find("Compiler: /opt/bin/clang++") != std::string::npos);
    CHECK(text.find("- '/opt/include/c++'") != std::string::npos);
    CHECK(text.find("\n---\n") != std::string::npos);
}

TEST_CASE("clang flags: a CMake build folder's database is passed to clangd", "[lsp][flags]")
{
    Files files;
    files.contents["/p/build-release/compile_commands.json"] = "[]";
    files.contents["/p/build/compile_commands.json"] = "[]";
    FlagsPlan plan =
        PrepareFlags("/p", "build-release", Sample(), files.Read(), files.Exists(), files.Write());
    REQUIRE(plan.server_arguments.size() == 1);
    CHECK(plan.server_arguments[0] == "--compile-commands-dir=/p/build-release");
    CHECK(plan.written.empty());
    CHECK(files.contents.count("/p/.clangd") == 0);

    plan = PrepareFlags("/p", "", Sample(), files.Read(), files.Exists(), files.Write());
    CHECK(plan.server_arguments[0] == "--compile-commands-dir=/p/build");
}

TEST_CASE("clang flags: the project's own files are never replaced", "[lsp][flags]")
{
    Files own;
    own.contents["/p/.clangd"] = "CompileFlags:\n  Add: [-DMINE]\n";
    FlagsPlan plan = PrepareFlags("/p", "", Sample(), own.Read(), own.Exists(), own.Write());
    CHECK(plan.written.empty());
    CHECK(own.contents["/p/.clangd"] == "CompileFlags:\n  Add: [-DMINE]\n");

    Files flat;
    flat.contents["/p/compile_flags.txt"] = "-DX\n";
    plan = PrepareFlags("/p", "", Sample(), flat.Read(), flat.Exists(), flat.Write());
    CHECK(plan.written.empty());
    CHECK(flat.contents.count("/p/.clangd") == 0);
}

TEST_CASE("clang flags: a generated .clangd is refreshed, a read-only folder is a note",
          "[lsp][flags]")
{
    Files files;
    files.contents["/p/.clangd"] = std::string(GeneratedMarker) + "\nold\n";
    FlagsPlan plan = PrepareFlags("/p", "", Sample(), files.Read(), files.Exists(), files.Write());
    CHECK(plan.written == "/p/.clangd");
    CHECK(files.contents["/p/.clangd"] == ClangdConfig(Sample()));
    plan = PrepareFlags("/p", "", Sample(), files.Read(), files.Exists(), files.Write());
    CHECK(plan.written.empty());

    Files locked;
    locked.writable = false;
    plan = PrepareFlags("/p", "", Sample(), locked.Read(), locked.Exists(), locked.Write());
    CHECK(plan.written.empty());
    CHECK(plan.note == "cannot write /p/.clangd");
}

TEST_CASE("clang flags: quotes in a flag are escaped", "[lsp][flags]")
{
    ToolchainFlags flags = Sample();
    flags.c_flags.push_back("-DNAME='x'");
    CHECK(ClangdConfig(flags).find("- '-DNAME=''x'''") != std::string::npos);
}

TEST_CASE("clang flags: the CMake export flag is added once", "[lsp][flags]")
{
    std::vector<std::string> configure = {"cmake", "-G", "Ninja"};
    AddCompileDbFlag(&configure);
    AddCompileDbFlag(&configure);
    CHECK(configure.size() == 4);
    CHECK(configure.back() == "-DCMAKE_EXPORT_COMPILE_COMMANDS=ON");
    std::vector<std::string> off = {"cmake", "-DCMAKE_EXPORT_COMPILE_COMMANDS=OFF"};
    AddCompileDbFlag(&off);
    CHECK(off.size() == 2);
}
