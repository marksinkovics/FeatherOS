#include "project_root.h"

#include <stddef.h>

namespace FeatherOS::Editor
{

namespace
{

std::string DirectoryOf(const std::string& path)
{
    const size_t slash = path.rfind('/');
    return slash == std::string::npos || slash == 0 ? "/" : path.substr(0, slash);
}

} // namespace

std::string ProjectRootOf(const std::string& directory, const ExistsFn& exists)
{
    static const char* const markers[] = {"build.ninja", "Makefile", "feather.build",
                                          "CMakeLists.txt", ".git"};
    std::string current = directory;
    while (true)
    {
        for (const char* marker : markers)
        {
            if (exists(current == "/" ? "/" + std::string(marker) : current + "/" + marker))
            {
                return current;
            }
        }
        if (current == "/" || current.empty())
        {
            return directory;
        }
        current = DirectoryOf(current);
    }
}

std::string FolderForFile(const std::string& file, const std::string& folder,
                          const ExistsFn& exists)
{
    if (file.empty() || file[0] != '/')
    {
        return folder;
    }
    const std::string prefix = folder == "/" ? "/" : folder + "/";
    if (!folder.empty() && file.compare(0, prefix.size(), prefix) == 0)
    {
        return folder;
    }
    return ProjectRootOf(DirectoryOf(file), exists);
}

} // namespace FeatherOS::Editor
