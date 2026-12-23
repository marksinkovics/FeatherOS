#ifndef FEATHEROS_USER_COMPILE_SPLIT_H
#define FEATHEROS_USER_COMPILE_SPLIT_H

#include <string>
#include <vector>

// With more than one job (compile and link) clang runs each in a child with the default page
// limit, too small for it. The launcher instead runs one clang per source with -c, then one
// link, each under the raised limit.
namespace FeatherOS::User
{

struct CompileSplit
{
    bool needed = false;
    std::vector<std::vector<std::string>> compiles;
    std::vector<std::string> link;
    std::vector<std::string> objects;
};

CompileSplit SplitCompileAndLink(const std::vector<std::string>& arguments);

} // namespace FeatherOS::User

#endif
