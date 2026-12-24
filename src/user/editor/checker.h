#ifndef FEATHEROS_USER_EDITOR_CHECKER_H
#define FEATHEROS_USER_EDITOR_CHECKER_H

#include "builder.h"
#include "lexer.h"

#include <string>
#include <string_view>
#include <vector>

namespace FeatherOS::Editor
{

struct CompileEntry
{
    std::string directory;
    std::string file;
    std::vector<std::string> arguments;
};

// A compile_commands.json array; entries without a file or a command are dropped.
std::vector<CompileEntry> ParseCompileCommands(std::string_view json);

// Splits at blanks; single and double quotes group and a backslash escapes the next byte.
std::vector<std::string> SplitCommand(std::string_view command);

struct CheckPlan
{
    // Empty when the file is not checked; `note` says why.
    std::vector<std::string> argv;
    std::string directory;
    std::string note;
};

// The syntax-only compile of one file: the project's compile_commands.json entry for it (flags
// kept, output and dependency options dropped), else `cc`, `c++` or `swiftc` with defaults.
CheckPlan PlanCheck(Language language, const std::string& path, const std::string& folder,
                    const ReadFn& read_all, const ExistsFn& exists);

} // namespace FeatherOS::Editor

#endif
