#include "windows.h"

#include "model.h"

#include <stdint.h>
#include <stdio.h>

#include <algorithm>

namespace FeatherOS::CodeApp
{

namespace
{

constexpr char Header[] = "code-windows 1";
constexpr size_t NameLimit = 32;

} // namespace

bool WindowSet::Add(const std::string& project)
{
    if (project.empty() || Contains(project))
    {
        return false;
    }
    m_projects.push_back(project);
    return true;
}

bool WindowSet::Rename(const std::string& from, const std::string& to)
{
    const auto at = std::find(m_projects.begin(), m_projects.end(), from);
    if (at == m_projects.end() || to.empty())
    {
        return false;
    }
    if (from == to)
    {
        return true;
    }
    if (Contains(to))
    {
        return false;
    }
    *at = to;
    return true;
}

bool WindowSet::Remove(const std::string& project)
{
    if (m_projects.size() <= 1)
    {
        return false;
    }
    const auto at = std::find(m_projects.begin(), m_projects.end(), project);
    if (at == m_projects.end())
    {
        return false;
    }
    m_projects.erase(at);
    return true;
}

bool WindowSet::Contains(const std::string& project) const
{
    return std::find(m_projects.begin(), m_projects.end(), project) != m_projects.end();
}

const std::vector<std::string>& WindowSet::Projects() const
{
    return m_projects;
}

bool WindowSet::Reopen() const
{
    return m_reopen;
}

void WindowSet::SetReopen(bool reopen)
{
    m_reopen = reopen;
}

std::string WindowSet::Serialize() const
{
    std::string text = std::string(Header) + "\nreopen\t" + (m_reopen ? "1" : "0") + "\n";
    for (const std::string& project : m_projects)
    {
        text += "open\t" + project + "\n";
    }
    return text;
}

WindowSet WindowSet::Parse(std::string_view text)
{
    WindowSet set;
    bool first = true;
    while (!text.empty())
    {
        const size_t end = text.find('\n');
        const std::string_view line = text.substr(0, end);
        text = end == std::string_view::npos ? std::string_view() : text.substr(end + 1);
        if (first)
        {
            first = false;
            if (line != Header)
            {
                return set;
            }
            continue;
        }
        if (line == "reopen\t0")
        {
            set.m_reopen = false;
        }
        else if (line.substr(0, 5) == "open\t" && line.size() > 5 && line[5] == '/')
        {
            set.Add(std::string(line.substr(5)));
        }
    }
    return set;
}

std::string ProjectSessionFile(const std::string& folder, const std::string& project)
{
    uint64_t hash = 14695981039346656037ULL;
    for (const char c : project)
    {
        hash = (hash ^ static_cast<uint8_t>(c)) * 1099511628211ULL;
    }
    std::string name;
    for (const char c : BaseName(project))
    {
        const bool plain = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                           (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.';
        name += plain ? c : '_';
    }
    name = name.substr(0, NameLimit);
    char digits[17];
    snprintf(digits, sizeof(digits), "%016llx", static_cast<unsigned long long>(hash));
    return folder + "/" + name + "-" + digits;
}

} // namespace FeatherOS::CodeApp
