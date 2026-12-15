#include "user/apps/files/places.h"

#include "user/apps/files/format.h"
#include "user/desktop/session/removable.h"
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

bool IsBus(std::string_view word)
{
    return word == "virtio" || word == "usb" || word == "nvme" || word == "ahci";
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

std::vector<Volume> Volumes(std::string_view mounts)
{
    std::vector<Volume> volumes;
    size_t start = 0;
    while (start < mounts.size() && volumes.size() < MaxPlaces)
    {
        size_t end = mounts.find('\n', start);
        if (end == std::string_view::npos)
        {
            end = mounts.size();
        }
        const std::string_view line = mounts.substr(start, end - start);
        start = end + 1;
        std::string_view words[4];
        size_t count = 0;
        size_t at = 0;
        while (count < 4 && at < line.size())
        {
            size_t stop = line.find(' ', at);
            if (stop == std::string_view::npos)
            {
                stop = line.size();
            }
            words[count++] = line.substr(at, stop - at);
            at = stop + 1;
        }
        if (count < 2)
        {
            continue;
        }
        const std::string decoded = Desktop::Session::UnescapeWord(words[1]);
        const std::string_view point = decoded;
        if (point == "/" || !Desktop::Trash::NormalAbsolutePath(point) || Under(point, "/proc") ||
            Under(point, "/dev") || Fixed(point))
        {
            continue;
        }
        const bool seen = std::any_of(volumes.begin(), volumes.end(),
                                      [&](const Volume& volume) { return volume.point == point; });
        if (!seen)
        {
            volumes.push_back({std::string(point),
                               count > 2 ? std::string(words[2]) : std::string(),
                               count > 3 && words[3].substr(0, 2) == "ro", std::string(words[0])});
        }
    }
    return volumes;
}

std::vector<std::string> VolumePoints(std::string_view mounts)
{
    std::vector<std::string> points;
    for (const Volume& volume : Volumes(mounts))
    {
        points.push_back(volume.point);
    }
    return points;
}

std::string RemovableDiskOf(std::string_view partitions, std::string_view source)
{
    std::string disk;
    size_t start = 0;
    while (start < partitions.size())
    {
        size_t end = partitions.find('\n', start);
        if (end == std::string_view::npos)
        {
            end = partitions.size();
        }
        const std::string_view line = partitions.substr(start, end - start);
        start = end + 1;
        std::string_view words[7];
        size_t count = 0;
        size_t at = 0;
        while (count < 7 && at < line.size())
        {
            size_t stop = line.find(' ', at);
            if (stop == std::string_view::npos)
            {
                stop = line.size();
            }
            if (stop > at)
            {
                words[count++] = line.substr(at, stop - at);
            }
            at = stop + 1;
        }
        if (count < 4)
        {
            continue;
        }
        if (IsBus(words[3]))
        {
            const bool ejected = count > 6 && words[6] == "ejected";
            disk = count > 4 && words[4] == "removable" && !ejected ? std::string(words[0])
                                                                    : std::string();
        }
        else if (words[0] == source)
        {
            return disk;
        }
    }
    return {};
}

std::vector<Place> BuildPlaces(std::string_view home, std::string_view mounts,
                               std::string_view partitions)
{
    std::vector<Place> places;
    places.push_back({"Home", std::string(home), PlaceKind::Home, {}, false, {}, {}});
    places.push_back({"Root", "/", PlaceKind::Root, {}, false, {}, {}});
    places.push_back({"System", "/system", PlaceKind::System, {}, false, {}, {}});
    places.push_back({"Programs", "/bin", PlaceKind::Programs, {}, false, {}, {}});
    places.push_back({"Temporary", "/tmp", PlaceKind::Temporary, {}, false, {}, {}});
    places.push_back({"Trash", TrashFolder(home), PlaceKind::Trash, {}, false, {}, {}});
    for (const Volume& volume : Volumes(mounts))
    {
        if (places.size() >= MaxPlaces)
        {
            break;
        }
        places.push_back({volume.point.substr(volume.point.rfind('/') + 1), volume.point,
                          PlaceKind::Volume, volume.type, volume.read_only, volume.source,
                          RemovableDiskOf(partitions, volume.source)});
    }
    std::string disk;
    for (std::string_view rest = partitions; !rest.empty();)
    {
        const size_t end = rest.find('\n');
        const std::string_view line = rest.substr(0, end);
        rest = end == std::string_view::npos ? std::string_view() : rest.substr(end + 1);
        std::string_view words[7];
        size_t count = 0;
        for (size_t at = 0; at < line.size() && count < 7;)
        {
            size_t stop = line.find(' ', at);
            stop = stop == std::string_view::npos ? line.size() : stop;
            if (stop > at)
            {
                words[count++] = line.substr(at, stop - at);
            }
            at = stop + 1;
        }
        if (count < 4)
        {
            continue;
        }
        if (IsBus(words[3]))
        {
            const bool ejected = count > 6 && words[6] == "ejected";
            disk = count > 4 && words[4] == "removable" && !ejected ? std::string(words[0])
                                                                    : std::string();
            continue;
        }
        const bool mounted = std::any_of(places.begin(), places.end(), [&](const Place& place)
                                         { return place.source == words[0]; });
        if (disk.empty() || words[3] == "-" || mounted || places.size() >= MaxPlaces)
        {
            continue;
        }
        const std::string name(words[0]);
        const std::string label = count > 4 ? Desktop::Session::UnescapeWord(words[4]) : name;
        // Where it lands unless that name is taken; the view looks the mount up afterwards.
        places.push_back({label.empty() ? name : label,
                          "/media/" + Desktop::Session::MediaName(label, name), PlaceKind::Volume,
                          std::string(words[3]), false, name, disk, true});
    }
    return places;
}

std::string RowText(const Place& place)
{
    if (place.mountable)
    {
        return place.label + " (not mounted)";
    }
    return place.kind == PlaceKind::Volume && place.read_only ? place.label + " (ro)" : place.label;
}

const Place* VolumeOf(const std::vector<Place>& places, std::string_view path)
{
    const Place* best = nullptr;
    for (const Place& place : places)
    {
        if (place.kind == PlaceKind::Volume && !place.mountable && Under(path, place.path) &&
            (best == nullptr || place.path.size() > best->path.size()))
        {
            best = &place;
        }
    }
    return best;
}

std::string VolumeDetail(const Place& place, const uint64_t* free_bytes)
{
    std::string text = place.type.empty() ? "volume" : place.type;
    if (place.read_only)
    {
        text += ", read-only";
    }
    if (free_bytes != nullptr)
    {
        text += "\n" + FormatSize(*free_bytes) + " free";
    }
    return text;
}

} // namespace FeatherOS::FilesApp
