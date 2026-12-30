#ifndef FEATHEROS_USER_APPS_CODE_WINDOWS_H
#define FEATHEROS_USER_APPS_CODE_WINDOWS_H

#include <string>
#include <string_view>
#include <vector>

namespace FeatherOS::CodeApp
{

// The projects open in the windows of one Code process, in the order they were opened, and the
// process-wide "reopen" preference. A project is named by its first root; no two windows hold the
// same one.
class WindowSet
{
public:
    // False when the project is empty or already open.
    bool Add(const std::string& project);
    // Replaces `from` by `to` in place; false when `from` is absent or `to` is held by another.
    bool Rename(const std::string& from, const std::string& to);
    // The last project stays so that the next launch comes back to it.
    bool Remove(const std::string& project);
    bool Contains(const std::string& project) const;
    const std::vector<std::string>& Projects() const;
    bool Reopen() const;
    void SetReopen(bool reopen);

    std::string Serialize() const;
    static WindowSet Parse(std::string_view text);

private:
    std::vector<std::string> m_projects;
    bool m_reopen = true;
};

// The file of a project's own state (tabs, bookmarks, panel) in `folder`: a readable name and a
// hash of the whole path, so that two projects of the same name do not share one.
std::string ProjectSessionFile(const std::string& folder, const std::string& project);

} // namespace FeatherOS::CodeApp

#endif
