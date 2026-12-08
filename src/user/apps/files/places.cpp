#include "user/apps/files/places.h"

#include "user/desktop/trash/trash.h"

#include <algorithm>

namespace FeatherOS::FilesApp
{

namespace
{

bool Under(std::string_view path, std::string_view place)
{
    return path == place ||
           (path.size() > place.size() && path.compare(0, place.size(), place) == 0 &&
            path[place.size()] == '/');
}

bool Fixed(std::string_view path)
{
    return path == "/system" || path == "/bin" || path == "/tmp";
}

} // namespace

std::string TrashFolder(std::string_view home)
{
    std::string path(home);
    if (path.empty() || path.back() != '/')
    {
        path += '/';
    }
    return path + ".trash/files";
}

std::vector<std::string> VolumePoints(std::string_view mounts)
{
    std::vector<std::string> points;
    size_t start = 0;
    while (start < mounts.size() && points.size() < MaxPlaces)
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
        const std::string_view point =
            line.substr(first + 1, second == std::string_view::npos ? std::string_view::npos
                                                                    : second - first - 1);
        if (point == "/" || !Desktop::Trash::NormalAbsolutePath(point) || Under(point, "/proc") ||
            Under(point, "/dev") || Fixed(point))
        {
            continue;
        }
        if (std::find(points.begin(), points.end(), point) == points.end())
        {
            points.emplace_back(point);
        }
    }
    return points;
}

std::vector<Place> BuildPlaces(std::string_view home, std::string_view mounts)
{
    std::vector<Place> places;
    places.push_back({"Home", std::string(home), PlaceKind::Home});
    places.push_back({"Root", "/", PlaceKind::Root});
    places.push_back({"System", "/system", PlaceKind::System});
    places.push_back({"Programs", "/bin", PlaceKind::Programs});
    places.push_back({"Temporary", "/tmp", PlaceKind::Temporary});
    places.push_back({"Trash", TrashFolder(home), PlaceKind::Trash});
    for (const std::string& point : VolumePoints(mounts))
    {
        if (places.size() >= MaxPlaces)
        {
            break;
        }
        places.push_back({point.substr(point.rfind('/') + 1), point, PlaceKind::Volume});
    }
    return places;
}

} // namespace FeatherOS::FilesApp
