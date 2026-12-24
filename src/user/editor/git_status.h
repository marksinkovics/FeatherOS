#ifndef FEATHEROS_USER_EDITOR_GIT_STATUS_H
#define FEATHEROS_USER_EDITOR_GIT_STATUS_H

#include <string>
#include <string_view>
#include <vector>

namespace FeatherOS::Editor
{

struct GitChange
{
    // 'M' modified or renamed, 'A' added, 'D' deleted, '?' untracked, 'U' conflicted.
    char chip = 'M';
    bool staged = false;
    // Relative to the repository root, as git prints it.
    std::string path;
};

// The output of `git status --porcelain=v1`; ignored files are left out.
std::vector<GitChange> ParseGitStatus(std::string_view output);

// `git status --porcelain=v1 -uall`.
std::vector<std::string> GitStatusCommand();

} // namespace FeatherOS::Editor

#endif
