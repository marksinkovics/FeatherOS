#ifndef FEATHEROS_USER_SWIFTC_PLAN_H
#define FEATHEROS_USER_SWIFTC_PLAN_H

#include <string>
#include <vector>

// What swiftc passes to swift-frontend and ld.lld, from the files of the toolchain disk
// (docs/plans/l4-swift-s1.md, docs/plans/dev-ux.md).
namespace FeatherOS::User
{

struct SwiftcPlan
{
    std::vector<std::string> sources;
    std::string output;
    std::string moduleName;
    std::vector<std::string> includes;
    std::vector<std::string> clangArguments;
    std::string optimisation = "-Onone";
    bool embedded = false;
    bool compileOnly = false;
    bool parseAsLibrary = false;
    bool verbose = false;
};

// Reads swiftc's arguments (without the program name): source files, -o, -c, -O levels, -I,
// -Xcc, -D, -module-name, -parse-as-library, -embedded and -v. Fills in the output and module
// names that were not given. On a bad argument returns false with a message in *error.
bool ParseSwiftcArguments(const std::vector<std::string>& arguments, SwiftcPlan* plan,
                          std::string* error);

// The arguments of one swift-frontend run that compiles every source into one object.
std::vector<std::string> FrontendArguments(const SwiftcPlan& plan, const std::string& triple,
                                           const std::string& object);

// The arguments of the ld.lld run that links the object into plan.output.
std::vector<std::string> LinkArguments(const SwiftcPlan& plan, const std::string& object);

} // namespace FeatherOS::User

#endif
