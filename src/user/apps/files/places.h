#ifndef FEATHEROS_USER_APPS_FILES_PLACES_H
#define FEATHEROS_USER_APPS_FILES_PLACES_H

#include <stddef.h>
#include <stdint.h>

#include <string>
#include <string_view>
#include <vector>

namespace FeatherOS::FilesApp
{

enum class PlaceKind : uint8_t
{
    Home,
    Root,
    System,
    Programs,
    Temporary,
    Trash,
    Volume,
};

struct Place
{
    std::string label;
    std::string path;
    PlaceKind kind = PlaceKind::Home;
    // A volume's file system type and mode, from its /proc/mounts line.
    std::string type;
    bool read_only = false;
    // The /proc/mounts source of a volume, and the removable disk it sits on (empty: not
    // ejectable).
    std::string source;
    std::string disk;
    // A volume of a removable disk that is not mounted: its row asks `desktop` to mount it at
    // `path` (/media/<source>).
    bool mountable = false;

    bool operator==(const Place& other) const
    {
        return label == other.label && path == other.path && kind == other.kind &&
               type == other.type && read_only == other.read_only && source == other.source &&
               disk == other.disk && mountable == other.mountable;
    }
};

struct Volume
{
    std::string point;
    std::string type;
    bool read_only = false;
    std::string source;
};

constexpr size_t MaxPlaces = 32;

// The mount points of a /proc/mounts text ("<source> <point> <type> <ro|rw> 0 0"), the root, the
// virtual folders and a point that is not a normal absolute path left out, in the text's order
// and without repeats.
std::vector<std::string> VolumePoints(std::string_view mounts);

// The same volumes with the type (third word) and the mode (fourth word starts with "ro").
std::vector<Volume> Volumes(std::string_view mounts);

// The disk of a /proc/partitions text ("<name> <KiB> <sector> <bus> [removable rw|ro] [ejected]"
// followed by its volume lines) that lists `source` as a volume, only when the disk line says
// removable and not ejected; otherwise "".
std::string RemovableDiskOf(std::string_view partitions, std::string_view source);

// Home, Root, System, Programs, Temporary, Trash, then a row per volume, then one per volume of a
// removable disk that is mounted nowhere (MaxPlaces in all).
std::vector<Place> BuildPlaces(std::string_view home, std::string_view mounts,
                               std::string_view partitions);

std::string TrashFolder(std::string_view home);

// The text of a place's row: the label, and " (ro)" on a read-only volume.
std::string RowText(const Place& place);

// The volume that holds `path` (the longest mount point that is path or a parent of it), or
// nullptr when it is on no volume row.
const Place* VolumeOf(const std::vector<Place>& places, std::string_view path);

// "<type>, read-only" over "<free> free" (the second line only when `free_bytes` is known).
std::string VolumeDetail(const Place& place, const uint64_t* free_bytes);

} // namespace FeatherOS::FilesApp

#endif
