#include "swiftc_plan.h"

#include <cstddef>
#include <initializer_list>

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

std::string Stem(const std::string& path)
{
    const std::size_t slash = path.rfind('/');
    std::string name = slash == std::string::npos ? path : path.substr(slash + 1);
    const std::size_t dot = name.rfind('.');
    if (dot != std::string::npos && dot != 0)
    {
        name.resize(dot);
    }
    return name;
}

std::string Identifier(const std::string& text)
{
    std::string name;
    for (const char letter : text)
    {
        const bool word = (letter >= 'a' && letter <= 'z') || (letter >= 'A' && letter <= 'Z') ||
                          (letter >= '0' && letter <= '9') || letter == '_';
        name += word ? letter : '_';
    }
    if (name.empty() || (name[0] >= '0' && name[0] <= '9'))
    {
        name.insert(0, 1, '_');
    }
    return name;
}

void Append(std::vector<std::string>* list, std::initializer_list<const char*> items)
{
    for (const char* item : items)
    {
        list->push_back(item);
    }
}

} // namespace

bool ParseSwiftcArguments(const std::vector<std::string>& arguments, SwiftcPlan* plan,
                          std::string* error)
{
    for (std::size_t index = 0; index < arguments.size(); index++)
    {
        const std::string& argument = arguments[index];
        auto value = [&](std::string* out)
        {
            if (index + 1 >= arguments.size())
            {
                *error = argument + ": missing value";
                return false;
            }
            *out = arguments[++index];
            return true;
        };
        std::string text;
        if (argument == "-o")
        {
            if (!value(&plan->output))
            {
                return false;
            }
        }
        else if (argument == "-module-name")
        {
            if (!value(&plan->moduleName))
            {
                return false;
            }
        }
        else if (argument == "-I" || argument == "-Xcc" || argument == "-D")
        {
            if (!value(&text))
            {
                return false;
            }
            if (argument == "-I")
            {
                plan->includes.push_back(text);
            }
            else
            {
                plan->clangArguments.push_back(argument == "-D" ? "-D" + text : text);
            }
        }
        else if (argument.compare(0, 2, "-I") == 0 && argument.size() > 2)
        {
            plan->includes.push_back(argument.substr(2));
        }
        else if (argument.compare(0, 2, "-D") == 0 && argument.size() > 2)
        {
            plan->clangArguments.push_back(argument);
        }
        else if (argument == "-c")
        {
            plan->compileOnly = true;
        }
        else if (argument == "-embedded")
        {
            plan->embedded = true;
        }
        else if (argument == "-parse-as-library")
        {
            plan->parseAsLibrary = true;
        }
        else if (argument == "-v")
        {
            plan->verbose = true;
        }
        else if (argument == "-Onone" || argument == "-Osize" || argument == "-Ounchecked")
        {
            plan->optimisation = argument;
        }
        else if (argument.compare(0, 2, "-O") == 0)
        {
            plan->optimisation = "-O";
        }
        else if (!argument.empty() && argument[0] == '-')
        {
            *error = argument + ": unknown option";
            return false;
        }
        else if (EndsWith(argument, ".swift"))
        {
            plan->sources.push_back(argument);
        }
        else
        {
            *error = argument + ": not a .swift file";
            return false;
        }
    }
    if (plan->sources.empty())
    {
        *error = "no input files";
        return false;
    }
    if (plan->output.empty())
    {
        plan->output = Stem(plan->sources[0]) + (plan->compileOnly ? ".o" : "");
    }
    if (plan->moduleName.empty())
    {
        plan->moduleName = Identifier(Stem(plan->output));
    }
    return true;
}

std::vector<std::string> FrontendArguments(const SwiftcPlan& plan, const std::string& triple,
                                           const std::string& object)
{
    std::vector<std::string> out;
    out.push_back("-frontend");
    out.push_back("-c");
    for (const std::string& source : plan.sources)
    {
        out.push_back(source);
    }
    Append(&out, {"-o"});
    out.push_back(object);
    Append(&out, {"-target"});
    out.push_back(triple);
    Append(&out, {"-wmo", "-disable-stack-protector", "-resource-dir", "/opt/lib/swift"});
    out.push_back("-module-name");
    out.push_back(plan.moduleName);
    out.push_back(plan.optimisation);
    if (plan.parseAsLibrary)
    {
        out.push_back("-parse-as-library");
    }
    if (plan.embedded)
    {
        Append(&out, {"-enable-experimental-feature", "Embedded", "-I", "/opt/swift", "-I",
                      "/opt/lib/swift/embedded"});
    }
    else
    {
        Append(&out, {"-runtime-compatibility-version", "none", "-I", "/opt/swift", "-I",
                      "/opt/lib/swift/full"});
    }
    for (const std::string& directory : plan.includes)
    {
        out.push_back("-I");
        out.push_back(directory);
    }
    Append(&out, {"-Xcc", "-I/opt/include", "-Xcc", "-ffreestanding"});
    if (!plan.embedded)
    {
        Append(&out, {"-Xcc", "-D__featheros__"});
    }
    for (const std::string& argument : plan.clangArguments)
    {
        out.push_back("-Xcc");
        out.push_back(argument);
    }
    Append(&out, {"-module-cache-path", "/opt/work/.swift-module-cache"});
    return out;
}

std::vector<std::string> LinkArguments(const SwiftcPlan& plan, const std::string& object)
{
    std::vector<std::string> out;
    Append(&out, {"--mmap-output-file", "-pie", "--no-dynamic-linker", "-z", "text", "-T",
                  "/opt/lib/linker.ld", "-e", "_start", "--gc-sections", "--build-id=none", "-z",
                  "max-page-size=0x1000", "--no-dependent-libraries", "-o"});
    out.push_back(plan.output);
    out.push_back(object);
    out.push_back("/opt/lib/crt0.o");
    if (plan.embedded)
    {
        Append(&out, {"/opt/lib/libswiftUnicodeDataTables.a", "/opt/lib/libfeatheros_c.a"});
        return out;
    }
    Append(&out,
           {"/opt/lib/swift-full/stdlib_public_runtime_SwiftRT-ELF-WASM.o",
            "/opt/lib/swift-full/Swift.o", "/opt/lib/swift-full/SwiftOnoneSupport.o",
            "--start-group", "/opt/lib/swift-full/libfeatheros_swift_full_string_processing.a",
            "/opt/lib/swift-full/libfeatheros_swift_full_concurrency.a",
            "/opt/lib/swift-full/libfeatheros_swift_runtime.a", "/opt/lib/libfeatheros_cxx.a",
            "/opt/lib/libfeatheros_c.a", "--end-group"});
    return out;
}

} // namespace FeatherOS::User
