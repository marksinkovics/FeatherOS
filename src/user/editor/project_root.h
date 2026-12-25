#ifndef FEATHEROS_USER_EDITOR_PROJECT_ROOT_H
#define FEATHEROS_USER_EDITOR_PROJECT_ROOT_H

#include "builder.h"

#include <string>

namespace FeatherOS::Editor
{

// The nearest directory at or above `directory` holding build.ninja, Makefile, feather.build,
// CMakeLists.txt or .git; `directory` itself when none does.
std::string ProjectRootOf(const std::string& directory, const ExistsFn& exists);

// The folder to show after `file` was opened: `folder` when the file is inside it, else the
// project root of the file's directory.
std::string FolderForFile(const std::string& file, const std::string& folder,
                          const ExistsFn& exists);

} // namespace FeatherOS::Editor

#endif
