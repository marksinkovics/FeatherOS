#ifndef FEATHEROS_USER_EDITOR_BUILDER_H
#define FEATHEROS_USER_EDITOR_BUILDER_H

#include <functional>
#include <string>
#include <vector>

namespace FeatherOS::Editor
{

enum class Backend
{
    None,
    Ninja,
    Make,
    Feather,
    CMake,
};

struct BuildPlan
{
    Backend backend = Backend::None;
    // "ninja", "make"; empty when nothing can build.
    std::string name;
    // The project file that chose the backend.
    std::string file;
    // Empty when the backend cannot build yet; `note` then says why.
    std::vector<std::string> argv;
    std::string note;

    bool Runnable() const;
    // "ninja . build.ninja", or the note.
    std::string Chip() const;
};

using ExistsFn = std::function<bool(const std::string& path)>;
using ReadFn = std::function<bool(const std::string& path, std::string* text)>;

// build.ninja, then Makefile, feather.build, CMakeLists.txt.
BuildPlan DetectBackend(const std::string& folder, const ExistsFn& exists);

struct RunTarget
{
    std::vector<std::string> argv;
    std::string error;
};

// `.code/run` (one command line, split at blanks) or else the one executable named by
// `.code/target`, both relative to `folder`.
RunTarget ResolveRunTarget(const std::string& folder, const ReadFn& read, const ExistsFn& exists);

} // namespace FeatherOS::Editor

#endif
