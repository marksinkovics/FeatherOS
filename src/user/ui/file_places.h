#ifndef FEATHEROS_USER_UI_FILE_PLACES_H
#define FEATHEROS_USER_UI_FILE_PLACES_H

#include "glyph_ids.h"

#include <stddef.h>

#include <string>
#include <string_view>
#include <vector>

namespace FeatherOS::UI
{

// A row of the sidebar of a file dialog; the glyphs are Files' own (Home, Gear, Folder, Disk).
struct FilePlace
{
    std::string label;
    std::string path;
    GlyphId glyph = GlyphId::Folder;
};

constexpr size_t MaxFilePlaces = 16;

// Home, Root, System, Temporary, then one row per mount point of a /proc/mounts text that is a
// normal absolute path outside /proc, /sys, /dev and the fixed places, labelled by its last name.
std::vector<FilePlace> BuildFilePlaces(std::string_view home, std::string_view mounts);

// The text of /proc/mounts; empty when it cannot be read.
std::string ReadMounts();

} // namespace FeatherOS::UI

#endif
