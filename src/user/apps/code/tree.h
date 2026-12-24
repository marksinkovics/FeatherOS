#ifndef FEATHEROS_USER_APPS_CODE_TREE_H
#define FEATHEROS_USER_APPS_CODE_TREE_H

#include <stddef.h>
#include <stdint.h>

#include <functional>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace FeatherOS::CodeApp
{

enum class FileKind : uint8_t
{
    Folder,
    Source,
    Header,
    Build,
    Doc,
    Other,
};

FileKind KindOf(std::string_view name, bool folder);

struct TreeEntry
{
    std::string name;
    bool folder = false;
    bool hidden = false;
};

struct TreeRow
{
    std::string name;
    std::string path;
    size_t depth = 0;
    bool folder = false;
    bool expanded = false;
    bool hidden = false;
    FileKind kind = FileKind::Other;
};

// The project tree as a flat list of the visible rows: the folders the user opened, listed when
// first opened and again on Refresh. Folders come before files, each group by name's bytes.
class FileTree
{
public:
    static constexpr size_t None = SIZE_MAX;
    static constexpr size_t MaximumRows = 20000;
    static constexpr size_t MaximumDepth = 24;

    // Fills `entries` with the folder's content; false when it cannot be read.
    using Lister = std::function<bool(const std::string& path, std::vector<TreeEntry>* entries)>;

    explicit FileTree(Lister lister);

    void SetRoot(const std::string& path);
    const std::string& Root() const;
    const std::vector<TreeRow>& Rows() const;

    bool Expand(size_t row);
    bool Collapse(size_t row);
    bool Toggle(size_t row);
    // Opens every folder between the root and `path`; false when `path` is not below the root.
    bool Reveal(const std::string& path);
    // Lists the open folders again; a folder that cannot be read any more closes.
    void Refresh();

    size_t IndexOf(const std::string& path) const;
    // The row of the folder that holds `row`, None for a row of the root.
    size_t ParentOf(size_t row) const;

private:
    const std::vector<TreeEntry>& Listing(const std::string& path);
    void Rebuild();
    void Walk(const std::string& path, size_t depth);

    Lister m_lister;
    std::string m_root;
    std::set<std::string> m_open;
    std::map<std::string, std::vector<TreeEntry>> m_listed;
    std::vector<TreeRow> m_rows;
};

std::string JoinPath(const std::string& folder, const std::string& name);

} // namespace FeatherOS::CodeApp

#endif
