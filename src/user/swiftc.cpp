#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <string>
#include <vector>

#include "run_limited.h"
#include "swiftc_plan.h"

using namespace FeatherOS::User;

namespace
{

constexpr const char* Frontend = "/opt/bin/swift-frontend";
constexpr const char* Linker = "/opt/bin/ld.lld";
// The Swift frontend peaks near 70,000 pages on the toolkit window app and the full-Swift link
// near 76,000 (docs/limits.md).
constexpr unsigned long Pages = 131072;

#if defined(__x86_64__)
constexpr const char* Triple = "x86_64-unknown-none-elf";
#else
constexpr const char* Triple = "aarch64-none-none-elf";
#endif

bool HasMainAttribute(const std::string& path)
{
    FILE* file = fopen(path.c_str(), "r");
    if (file == nullptr)
    {
        return false;
    }
    std::string text;
    char buffer[1024];
    size_t count = 0;
    do
    {
        count = fread(buffer, 1, sizeof(buffer), file);
        text.append(buffer, count);
    } while (count == sizeof(buffer));
    fclose(file);
    return text.find("@main") != std::string::npos;
}

int Run(const char* program, const std::vector<std::string>& arguments, bool verbose)
{
    std::vector<char*> argv;
    argv.push_back(const_cast<char*>(program));
    for (const std::string& argument : arguments)
    {
        argv.push_back(const_cast<char*>(argument.c_str()));
    }
    argv.push_back(nullptr);
    if (verbose)
    {
        for (char* word : argv)
        {
            if (word != nullptr)
            {
                fprintf(stderr, "%s ", word);
            }
        }
        fputc('\n', stderr);
    }
    return RunWithPageLimit("swiftc", program, argv.data(), Pages);
}

} // namespace

// swiftc a.swift [b.swift ...] [-o out] [-O] [-c] [-embedded] [-I dir] [-Xcc flag] [-v]: one
// swift-frontend run over all sources (whole module), then ld.lld. A source with @main is
// compiled as a library, as the Swift driver does for it.
int main(int argc, char** argv)
{
    std::vector<std::string> arguments(argv + 1, argv + argc);
    SwiftcPlan plan;
    std::string error;
    if (!ParseSwiftcArguments(arguments, &plan, &error))
    {
        fprintf(stderr, "swiftc: %s\n", error.c_str());
        fprintf(stderr, "usage: swiftc <file.swift>... [-o out] [-O|-Onone|-Osize] [-c] "
                        "[-embedded] [-I dir] [-Xcc flag] [-module-name name] [-v]\n");
        return 2;
    }
    for (const std::string& source : plan.sources)
    {
        if (HasMainAttribute(source))
        {
            plan.parseAsLibrary = true;
        }
    }
    const std::string object = plan.compileOnly ? plan.output : plan.output + ".o";
    int status = Run(Frontend, FrontendArguments(plan, Triple, object), plan.verbose);
    if (status != 0 || plan.compileOnly)
    {
        return status;
    }
    status = Run(Linker, LinkArguments(plan, object), plan.verbose);
    unlink(object.c_str());
    return status;
}
