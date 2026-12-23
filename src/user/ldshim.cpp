#include <string>
#include <vector>

#include "link_shim.h"
#include "run_limited.h"

using namespace FeatherOS::User;

namespace
{

constexpr const char* Linker = "/opt/bin/ld.lld";
constexpr unsigned long Pages = 131072;

} // namespace

// Named by the cfg files' -ccc-gcc-name: what clang runs for the link of cc and c++.
int main(int argc, char** argv)
{
    const std::vector<std::string> arguments =
        LinkerArguments(std::vector<std::string>(argv + 1, argv + argc));
    std::vector<char*> command;
    command.push_back(const_cast<char*>(Linker));
    for (const std::string& argument : arguments)
    {
        command.push_back(const_cast<char*>(argument.c_str()));
    }
    command.push_back(nullptr);
    return RunWithPageLimit("ldshim", Linker, command.data(), Pages);
}
