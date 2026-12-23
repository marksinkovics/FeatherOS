#ifndef FEATHEROS_USER_LINK_SHIM_H
#define FEATHEROS_USER_LINK_SHIM_H

#include <string>
#include <vector>

// The driver of a "none" target links through a program it calls gcc (Generic_GCC), not through
// the linker. ldshim stands in for that program: it turns the arguments the driver built for gcc
// into ld.lld's.
namespace FeatherOS::User
{

// Drops the gcc driver's own options (-nostdlib, -m64, --ld-path=, -pie, -static), splits
// -Wl,a,b and -Xlinker into linker arguments and keeps the rest (inputs, -o, -T, -L, -l, -z).
std::vector<std::string> LinkerArguments(const std::vector<std::string>& gccArguments);

} // namespace FeatherOS::User

#endif
