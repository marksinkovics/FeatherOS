#ifndef FEATHEROS_USER_EDITOR_WORKSPACE_H
#define FEATHEROS_USER_EDITOR_WORKSPACE_H

#include "bookmarks.h"
#include "builder.h"

#include <string>
#include <string_view>
#include <vector>

namespace FeatherOS::Editor
{

// The folders open in the editor (roots) and what belongs to each: the selected root of the tree,
// the breakpoints of each root. Files under no root are "other files". Paths are absolute with no
// trailing slash (except "/").
class Workspace
{
public:
    static constexpr size_t MaximumRoots = 16;

    // False for an empty path, a duplicate or the limit.
    bool AddRoot(const std::string& path);
    // Drops the root with its breakpoints; the selection moves to the first root left.
    bool RemoveRoot(const std::string& path);
    // One root, nothing else: what Open Folder does.
    void Replace(const std::string& path);
    const std::vector<std::string>& Roots() const;
    bool HasRoot(const std::string& path) const;
    // More than one root: the tree shows root nodes and the active root follows the focused file.
    bool Multi() const;

    // The longest root holding `path` (or equal to it); empty when none does.
    std::string RootOf(const std::string& path) const;

    // Selecting a path inside a root selects that root; other paths are ignored.
    void Select(const std::string& path);
    const std::string& Selected() const;
    // The root of `focused_file`, else the selected root, else the first, else empty.
    std::string Active(const std::string& focused_file) const;

    // Every breakpoint of the workspace, in the order of `all`, split by root. Breakpoints under no
    // root keep their own group.
    void SetBreakpoints(const std::vector<Bookmark>& all);
    std::vector<Bookmark> BreakpointsOf(const std::string& root) const;
    std::vector<Bookmark> AllBreakpoints() const;
    std::vector<Bookmark> OutsideBreakpoints() const;

    // The paths of `open` under no root, without duplicates.
    std::vector<std::string> OtherFiles(const std::vector<std::string>& open) const;

    // "root<TAB>path" lines and a "selected<TAB>path" line.
    std::string Serialize() const;
    // Roots for which `exists` is false are skipped silently.
    static Workspace Parse(std::string_view text, const ExistsFn& exists);

private:
    std::vector<std::string> m_roots;
    std::string m_selected;
    std::vector<std::vector<Bookmark>> m_breakpoints;
    std::vector<Bookmark> m_outside;
};

std::string NormalizeRoot(const std::string& path);
bool IsUnder(const std::string& root, const std::string& path);

} // namespace FeatherOS::Editor

#endif
