#include "file_places.h"

#include <fcntl.h>
#include <unistd.h>

#include <set>

namespace FeatherOS::UI
{

namespace
{

bool Under(std::string_view path, std::string_view place)
{
    return path == place ||
           (path.size() > place.size() && path.compare(0, place.size(), place) == 0 &&
            path[place.size()] == '/');
}

// "\040" in /proc/mounts is a space.
std::string Unescape(std::string_view word)
{
    std::string out;
    for (size_t index = 0; index < word.size(); ++index)
    {
        if (word[index] == '\\' && index + 3 < word.size() && word[index + 1] >= '0' &&
            word[index + 1] <= '3' && word[index + 2] >= '0' && word[index + 2] <= '7' &&
            word[index + 3] >= '0' && word[index + 3] <= '7')
        {
            out += static_cast<char>(((word[index + 1] - '0') << 6) |
                                     ((word[index + 2] - '0') << 3) | (word[index + 3] - '0'));
            index += 3;
        }
        else
        {
            out += word[index];
        }
    }
    return out;
}

bool Plain(const std::string& point)
{
    if (point.size() < 2 || point[0] != '/' || point.back() == '/' ||
        point.find("//") != std::string::npos || point.find("/./") != std::string::npos ||
        point.find("/../") != std::string::npos)
    {
        return false;
    }
    for (const char* hidden : {"/proc", "/sys", "/dev", "/system", "/tmp", "/bin"})
    {
        if (Under(point, hidden))
        {
            return false;
        }
    }
    return true;
}

} // namespace

std::vector<FilePlace> BuildFilePlaces(std::string_view home, std::string_view mounts)
{
    std::vector<FilePlace> places;
    places.push_back({"Home", std::string(home), GlyphId::Home});
    places.push_back({"Root", "/", GlyphId::Disk});
    places.push_back({"System", "/system", GlyphId::Gear});
    places.push_back({"Temporary", "/tmp", GlyphId::Folder});
    std::set<std::string> seen;
    size_t start = 0;
    while (start < mounts.size() && places.size() < MaxFilePlaces)
    {
        size_t end = mounts.find('\n', start);
        if (end == std::string_view::npos)
        {
            end = mounts.size();
        }
        const std::string_view line = mounts.substr(start, end - start);
        start = end + 1;
        const size_t first = line.find(' ');
        if (first == std::string_view::npos)
        {
            continue;
        }
        const size_t second = line.find(' ', first + 1);
        const std::string point = Unescape(line.substr(first + 1, second == std::string_view::npos
                                                                      ? std::string_view::npos
                                                                      : second - first - 1));
        if (!Plain(point) || !seen.insert(point).second)
        {
            continue;
        }
        places.push_back({point.substr(point.rfind('/') + 1), point, GlyphId::Disk});
    }
    return places;
}

std::string ReadMounts()
{
    std::string text;
    const int fd = open("/proc/mounts", O_RDONLY);
    if (fd < 0)
    {
        return text;
    }
    char buffer[512];
    ssize_t got;
    while (text.size() < (1U << 16) && (got = read(fd, buffer, sizeof(buffer))) > 0)
    {
        text.append(buffer, static_cast<size_t>(got));
    }
    close(fd);
    return text;
}

} // namespace FeatherOS::UI
