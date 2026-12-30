#include "tree.h"

#include <algorithm>

namespace FeatherOS::CodeApp
{

namespace
{

bool EndsWith(std::string_view text, std::string_view suffix)
{
    return text.size() >= suffix.size() && text.substr(text.size() - suffix.size()) == suffix;
}

bool IsOneOf(std::string_view text, std::initializer_list<std::string_view> names)
{
    return std::find(names.begin(), names.end(), text) != names.end();
}

std::string_view ExtensionOf(std::string_view name)
{
    const size_t dot = name.rfind('.');
    return dot == std::string_view::npos || dot == 0 ? std::string_view() : name.substr(dot + 1);
}

} // namespace

std::string JoinPath(const std::string& folder, const std::string& name)
{
    return (folder == "/" ? std::string() : folder) + "/" + name;
}

FileKind KindOf(std::string_view name, bool folder)
{
    if (folder)
    {
        return FileKind::Folder;
    }
    if (IsOneOf(name, {"CMakeLists.txt", "Makefile", "makefile", "GNUmakefile", "build.ninja",
                       "feather.build", "Package.swift", "Dockerfile"}) ||
        IsOneOf(ExtensionOf(name), {"cmake", "mk", "ninja", "build"}))
    {
        return FileKind::Build;
    }
    const std::string_view extension = ExtensionOf(name);
    if (IsOneOf(extension, {"h", "hpp", "hh", "hxx", "inc"}))
    {
        return FileKind::Header;
    }
    if (IsOneOf(extension, {"c", "cc", "cpp", "cxx", "m", "mm", "swift", "s", "S", "asm", "py",
                            "sh", "rs", "ld"}))
    {
        return FileKind::Source;
    }
    if (IsOneOf(extension, {"md", "txt", "rst", "adoc", "html"}) ||
        IsOneOf(name, {"README", "LICENSE", "NOTICE", "AUTHORS"}) || EndsWith(name, ".markdown"))
    {
        return FileKind::Doc;
    }
    return FileKind::Other;
}

FileTree::FileTree(Lister lister) : m_lister(std::move(lister)) {}

void FileTree::SetRoot(const std::string& path)
{
    m_root = path;
    m_multi = false;
    m_roots.clear();
    m_others.clear();
    m_open.clear();
    m_listed.clear();
    Rebuild();
}

void FileTree::SetRoots(const std::vector<std::string>& roots,
                        const std::vector<std::string>& others)
{
    if (!m_multi)
    {
        m_open.clear();
    }
    for (const std::string& root : roots)
    {
        if (std::find(m_roots.begin(), m_roots.end(), root) == m_roots.end())
        {
            m_open.insert(root);
        }
    }
    if (m_others.empty() && !others.empty())
    {
        m_open.insert(std::string(OthersPath));
    }
    m_multi = true;
    m_roots = roots;
    m_others = others;
    m_root = roots.empty() ? std::string() : roots.front();
    m_listed.clear();
    Rebuild();
}

bool FileTree::Multi() const
{
    return m_multi;
}

const std::string& FileTree::Root() const
{
    return m_root;
}

const std::vector<TreeRow>& FileTree::Rows() const
{
    return m_rows;
}

const std::vector<TreeEntry>& FileTree::Listing(const std::string& path)
{
    auto found = m_listed.find(path);
    if (found != m_listed.end())
    {
        return found->second;
    }
    std::vector<TreeEntry> entries;
    if (!m_lister || !m_lister(path, &entries))
    {
        entries.clear();
        m_open.erase(path);
    }
    std::stable_sort(
        entries.begin(), entries.end(), [](const TreeEntry& left, const TreeEntry& right)
        { return left.folder != right.folder ? left.folder : left.name < right.name; });
    return m_listed.emplace(path, std::move(entries)).first->second;
}

void FileTree::Walk(const std::string& path, size_t depth)
{
    const std::vector<TreeEntry>& entries = Listing(path);
    for (const TreeEntry& entry : entries)
    {
        if (m_rows.size() >= MaximumRows)
        {
            return;
        }
        TreeRow row;
        row.name = entry.name;
        row.path = JoinPath(path, entry.name);
        row.depth = depth;
        row.folder = entry.folder;
        row.hidden = entry.hidden;
        row.kind = KindOf(entry.name, entry.folder);
        row.expanded = entry.folder && depth < MaximumDepth && m_open.count(row.path) != 0;
        const bool descend = row.expanded;
        const std::string child = row.path;
        const size_t at = m_rows.size();
        m_rows.push_back(std::move(row));
        if (descend)
        {
            Walk(child, depth + 1);
            m_rows[at].expanded = m_open.count(child) != 0;
        }
    }
}

void FileTree::Rebuild()
{
    m_rows.clear();
    if (m_multi)
    {
        const auto node = [this](const std::string& name, const std::string& path)
        {
            TreeRow row;
            row.name = name;
            row.path = path;
            row.folder = true;
            row.expanded = m_open.count(path) != 0;
            row.kind = FileKind::Folder;
            m_rows.push_back(std::move(row));
            return m_rows.size() - 1;
        };
        for (const std::string& root : m_roots)
        {
            const size_t at = node(root == "/" ? "/" : root.substr(root.rfind('/') + 1), root);
            if (m_rows[at].expanded)
            {
                Walk(root, 1);
                m_rows[at].expanded = m_open.count(root) != 0;
            }
        }
        if (!m_others.empty())
        {
            const size_t at = node("Other files", std::string(OthersPath));
            if (m_rows[at].expanded)
            {
                for (const std::string& file : m_others)
                {
                    TreeRow row;
                    row.name = file.substr(file.rfind('/') + 1);
                    row.path = file;
                    row.depth = 1;
                    row.kind = KindOf(row.name, false);
                    m_rows.push_back(std::move(row));
                }
            }
        }
        return;
    }
    if (!m_root.empty())
    {
        Walk(m_root, 0);
    }
}

bool FileTree::Expand(size_t row)
{
    if (row >= m_rows.size() || !m_rows[row].folder || m_rows[row].expanded ||
        m_rows[row].depth >= MaximumDepth)
    {
        return false;
    }
    m_open.insert(m_rows[row].path);
    Rebuild();
    return true;
}

bool FileTree::Collapse(size_t row)
{
    if (row >= m_rows.size() || !m_rows[row].expanded)
    {
        return false;
    }
    m_open.erase(m_rows[row].path);
    Rebuild();
    return true;
}

bool FileTree::Toggle(size_t row)
{
    return row < m_rows.size() && (m_rows[row].expanded ? Collapse(row) : Expand(row));
}

bool FileTree::Reveal(const std::string& path)
{
    if (m_multi)
    {
        if (std::find(m_others.begin(), m_others.end(), path) != m_others.end())
        {
            m_open.insert(std::string(OthersPath));
            Rebuild();
            return true;
        }
        for (const std::string& root : m_roots)
        {
            const std::string prefix = root == "/" ? "/" : root + "/";
            if (path.size() > prefix.size() && path.compare(0, prefix.size(), prefix) == 0)
            {
                m_open.insert(root);
                for (size_t slash = path.find('/', prefix.size()); slash != std::string::npos;
                     slash = path.find('/', slash + 1))
                {
                    m_open.insert(path.substr(0, slash));
                }
                Rebuild();
                return true;
            }
        }
        return false;
    }
    const std::string prefix = m_root == "/" ? "/" : m_root + "/";
    if (m_root.empty() || path.size() <= prefix.size() ||
        path.compare(0, prefix.size(), prefix) != 0)
    {
        return false;
    }
    for (size_t slash = path.find('/', prefix.size()); slash != std::string::npos;
         slash = path.find('/', slash + 1))
    {
        m_open.insert(path.substr(0, slash));
    }
    Rebuild();
    return true;
}

void FileTree::Refresh()
{
    m_listed.clear();
    Rebuild();
}

size_t FileTree::IndexOf(const std::string& path) const
{
    for (size_t index = m_rows.size(); index-- > 0;)
    {
        if (m_rows[index].path == path)
        {
            return index;
        }
    }
    return None;
}

size_t FileTree::ParentOf(size_t row) const
{
    if (row >= m_rows.size() || m_rows[row].depth == 0)
    {
        return None;
    }
    for (size_t index = row; index-- > 0;)
    {
        if (m_rows[index].depth + 1 == m_rows[row].depth)
        {
            return index;
        }
    }
    return None;
}

} // namespace FeatherOS::CodeApp
