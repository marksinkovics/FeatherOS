#include "bookmarks.h"

#include <algorithm>

namespace FeatherOS::Editor
{

namespace
{

bool Before(const Bookmark& a, const Bookmark& b)
{
    return a.path != b.path ? a.path < b.path : a.line < b.line;
}

} // namespace

bool Bookmarks::Toggle(const std::string& path, size_t line)
{
    const Bookmark mark{path, line};
    const auto at = std::lower_bound(m_items.begin(), m_items.end(), mark, Before);
    if (at != m_items.end() && *at == mark)
    {
        m_items.erase(at);
        return false;
    }
    if (m_items.size() >= Limit)
    {
        return false;
    }
    m_items.insert(at, mark);
    return true;
}

bool Bookmarks::Has(const std::string& path, size_t line) const
{
    return std::binary_search(m_items.begin(), m_items.end(), Bookmark{path, line}, Before);
}

void Bookmarks::Set(std::vector<Bookmark> bookmarks)
{
    std::sort(bookmarks.begin(), bookmarks.end(), Before);
    bookmarks.erase(std::unique(bookmarks.begin(), bookmarks.end()), bookmarks.end());
    if (bookmarks.size() > Limit)
    {
        bookmarks.resize(Limit);
    }
    m_items = std::move(bookmarks);
}

const std::vector<Bookmark>& Bookmarks::All() const
{
    return m_items;
}

std::vector<size_t> Bookmarks::LinesIn(const std::string& path) const
{
    std::vector<size_t> lines;
    for (const Bookmark& mark : m_items)
    {
        if (mark.path == path)
        {
            lines.push_back(mark.line);
        }
    }
    return lines;
}

} // namespace FeatherOS::Editor
