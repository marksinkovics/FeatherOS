#ifndef FEATHEROS_USER_TOOLS_TOOL_IO_H
#define FEATHEROS_USER_TOOLS_TOOL_IO_H

#include <errno.h>
#include <stddef.h>
#include <string>
#include <vector>

namespace FeatherOS::User::Tools
{

// The last path component of argv[0].
std::string ProgramName(const char* argv0);

// A whole file, or standard input for "-". False sets errno.
bool ReadAll(const std::string& path, std::string* data);
bool WriteAll(int descriptor, const std::string& data);
bool WriteFile(const std::string& path, const std::string& data, unsigned mode);

// "program: subject: reason" on standard error.
void ReportError(const char* program, const std::string& subject, int error);

// Calls visit for path and, when it is a directory (not followed through a link), everything
// below it, parents first; with after_children the directory is visited after its contents.
// visit returns false to skip a directory's contents (before-order only) or to stop on error.
struct WalkEntry
{
    std::string path;
    bool directory;
    bool link;
    int depth;
};
using WalkVisitor = bool (*)(const WalkEntry&, void*);
bool Walk(const std::string& path, bool after_children, WalkVisitor visit, void* context,
          int max_depth = 1 << 20);

// mkdir -p; mode applies to the directories created.
bool MakeDirectories(const std::string& path, unsigned mode);

std::string JoinPath(const std::string& directory, const std::string& name);

} // namespace FeatherOS::User::Tools

#endif
