#include "workspace.h"

#include <algorithm>

namespace FeatherOS::Editor
{

std::string NormalizeRoot(const std::string& path)
{
    std::string text = path;
    while (text.size() > 1 && text.back() == '/')
    {
        text.pop_back();
    }
    return text;
}

bool IsUnder(const std::string& root, const std::string& path)
{
    if (root.empty() || path.size() < root.size() || path.compare(0, root.size(), root) != 0)
    {
        return false;
    }
    return path.size() == root.size() || root == "/" || path[root.size()] == '/';
}

bool Workspace::AddRoot(const std::string& path)
{
    const std::string root = NormalizeRoot(path);
    if (root.empty() || HasRoot(root) || m_roots.size() >= MaximumRoots)
    {
        return false;
    }
    m_roots.push_back(root);
    m_breakpoints.emplace_back();
    if (m_selected.empty())
    {
        m_selected = root;
    }
    return true;
}

bool Workspace::RemoveRoot(const std::string& path)
{
    const std::string root = NormalizeRoot(path);
    const auto found = std::find(m_roots.begin(), m_roots.end(), root);
    if (found == m_roots.end())
    {
        return false;
    }
    const auto index = found - m_roots.begin();
    m_roots.erase(found);
    m_breakpoints.erase(m_breakpoints.begin() + index);
    if (m_selected == root)
    {
        m_selected = m_roots.empty() ? std::string() : m_roots.front();
    }
    return true;
}

void Workspace::Replace(const std::string& path)
{
    m_roots.clear();
    m_breakpoints.clear();
    m_selected.clear();
    m_outside.clear();
    AddRoot(path);
}

const std::vector<std::string>& Workspace::Roots() const
{
    return m_roots;
}

bool Workspace::HasRoot(const std::string& path) const
{
    return std::find(m_roots.begin(), m_roots.end(), NormalizeRoot(path)) != m_roots.end();
}

bool Workspace::Multi() const
{
    return m_roots.size() > 1;
}

std::string Workspace::RootOf(const std::string& path) const
{
    std::string best;
    for (const std::string& root : m_roots)
    {
        if (IsUnder(root, path) && root.size() >= best.size())
        {
            best = root;
        }
    }
    return best;
}

void Workspace::Select(const std::string& path)
{
    const std::string root = RootOf(path);
    if (!root.empty())
    {
        m_selected = root;
    }
}

const std::string& Workspace::Selected() const
{
    return m_selected;
}

std::string Workspace::Active(const std::string& focused_file) const
{
    std::string root = focused_file.empty() ? std::string() : RootOf(focused_file);
    if (!root.empty())
    {
        return root;
    }
    if (!m_selected.empty())
    {
        return m_selected;
    }
    return m_roots.empty() ? std::string() : m_roots.front();
}

void Workspace::SetBreakpoints(const std::vector<Bookmark>& all)
{
    for (std::vector<Bookmark>& list : m_breakpoints)
    {
        list.clear();
    }
    m_outside.clear();
    for (const Bookmark& mark : all)
    {
        const std::string root = RootOf(mark.path);
        const auto found = std::find(m_roots.begin(), m_roots.end(), root);
        if (found == m_roots.end())
        {
            m_outside.push_back(mark);
        }
        else
        {
            m_breakpoints[static_cast<size_t>(found - m_roots.begin())].push_back(mark);
        }
    }
}

std::vector<Bookmark> Workspace::BreakpointsOf(const std::string& root) const
{
    const auto found = std::find(m_roots.begin(), m_roots.end(), NormalizeRoot(root));
    return found == m_roots.end() ? std::vector<Bookmark>()
                                  : m_breakpoints[static_cast<size_t>(found - m_roots.begin())];
}

std::vector<Bookmark> Workspace::AllBreakpoints() const
{
    std::vector<Bookmark> all;
    for (const std::vector<Bookmark>& list : m_breakpoints)
    {
        all.insert(all.end(), list.begin(), list.end());
    }
    all.insert(all.end(), m_outside.begin(), m_outside.end());
    return all;
}

std::vector<Bookmark> Workspace::OutsideBreakpoints() const
{
    return m_outside;
}

std::vector<std::string> Workspace::OtherFiles(const std::vector<std::string>& open) const
{
    std::vector<std::string> others;
    for (const std::string& path : open)
    {
        if (!path.empty() && RootOf(path).empty() &&
            std::find(others.begin(), others.end(), path) == others.end())
        {
            others.push_back(path);
        }
    }
    return others;
}

std::string Workspace::Serialize() const
{
    std::string text;
    for (const std::string& root : m_roots)
    {
        text += "root\t" + root + "\n";
    }
    if (!m_selected.empty())
    {
        text += "selected\t" + m_selected + "\n";
    }
    return text;
}

Workspace Workspace::Parse(std::string_view text, const ExistsFn& exists)
{
    Workspace workspace;
    std::string selected;
    while (!text.empty())
    {
        const size_t end = std::min(text.find('\n'), text.size());
        const std::string_view line = text.substr(0, end);
        text.remove_prefix(std::min(end + 1, text.size()));
        if (line.starts_with("root\t"))
        {
            const std::string path(line.substr(5));
            if (!path.empty() && path[0] == '/' && (!exists || exists(path)))
            {
                workspace.AddRoot(path);
            }
        }
        else if (line.starts_with("selected\t"))
        {
            selected = std::string(line.substr(9));
        }
    }
    if (workspace.HasRoot(selected))
    {
        workspace.m_selected = NormalizeRoot(selected);
    }
    return workspace;
}

} // namespace FeatherOS::Editor
