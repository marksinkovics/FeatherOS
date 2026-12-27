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
    // Runs before `argv` when not empty (the CMake configure step).
    std::vector<std::string> prepare;
    // The folder the build tool's relative paths start from; empty means the project folder.
    std::string directory;
    // The folder a clean removes; empty when there is nothing to clean.
    std::string clean_path;
    // A clean that runs the tool itself (`make clean`, `ninja -t clean`) when there is no folder to
    // remove.
    std::vector<std::string> clean_argv;
    std::string note;

    bool Runnable() const;
    // "ninja . build.ninja", or the note.
    std::string Chip() const;
};

using ExistsFn = std::function<bool(const std::string& path)>;
using ReadFn = std::function<bool(const std::string& path, std::string* text)>;

// True when `path` was modified after `other`.
using NewerFn = std::function<bool(const std::string& path, const std::string& other)>;

// build.ninja, then Makefile, feather.build, CMakeLists.txt. A CMake project configures into
// `build/` when that has no build.ninja or `newer` says CMakeLists.txt is newer than it.
// A configure passes -DCMAKE_BUILD_TYPE=Debug (no type means no -g, so nothing to debug), and
// `read` lets an existing build folder whose cache has an empty type be configured again.
BuildPlan DetectBackend(const std::string& folder, const ExistsFn& exists,
                        const NewerFn& newer = {}, const ReadFn& read = {});

struct RunTarget
{
    std::vector<std::string> argv;
    std::string label;
    std::string error;
};

// `.code/run` (one command line, split at blanks), else the one executable named by
// `.code/target`, both relative to `folder`, else the first executable target in a CMake
// project's `build/build.ninja`, else the Makefile (`run`, or `all`'s first dependency), the
// folder's build.ninja (its last output that exists) or an existing `hello`.
RunTarget ResolveRunTarget(const std::string& folder, const ReadFn& read, const ExistsFn& exists);

} // namespace FeatherOS::Editor

#endif
