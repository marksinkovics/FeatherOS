#ifndef FEATHEROS_USER_EDITOR_BOOKMARKS_H
#define FEATHEROS_USER_EDITOR_BOOKMARKS_H

#include <stddef.h>

#include <string>
#include <vector>

namespace FeatherOS::Editor
{

struct Bookmark
{
    std::string path;
    // 0-based. A bookmark keeps its line number when text above it changes.
    size_t line = 0;

    bool operator==(const Bookmark& other) const = default;
};

// The bookmarks of the open project, ordered by path and then line.
class Bookmarks
{
public:
    static constexpr size_t Limit = 256;

    // True when the line now carries a bookmark; false when it was removed or the limit stopped it.
    bool Toggle(const std::string& path, size_t line);
    bool Has(const std::string& path, size_t line) const;
    void Set(std::vector<Bookmark> bookmarks);
    const std::vector<Bookmark>& All() const;
    std::vector<size_t> LinesIn(const std::string& path) const;

private:
    std::vector<Bookmark> m_items;
};

} // namespace FeatherOS::Editor

#endif
