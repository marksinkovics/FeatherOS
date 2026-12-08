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
};

constexpr size_t MaxPlaces = 32;

// The mount points of a /proc/mounts text ("<source> <point> <type> <ro|rw> 0 0"), the root, the
// virtual folders and a point that is not a normal absolute path left out, in the text's order
// and without repeats.
std::vector<std::string> VolumePoints(std::string_view mounts);

// Home, Root, System, Programs, Temporary, Trash, then a row per volume (MaxPlaces in all).
std::vector<Place> BuildPlaces(std::string_view home, std::string_view mounts);

std::string TrashFolder(std::string_view home);

} // namespace FeatherOS::FilesApp

#endif
