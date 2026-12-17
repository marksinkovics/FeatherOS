#ifndef FEATHEROS_USER_APPS_FILES_PREFERENCES_H
#define FEATHEROS_USER_APPS_FILES_PREFERENCES_H

#include "user/apps/files/model.h"

#include <stddef.h>
#include <stdint.h>

#include <string>
#include <string_view>

namespace FeatherOS::FilesApp
{

constexpr size_t PreferencesLimit = 4096;
// Icon sizes in design pixels; the first is the size the grid always had.
constexpr int32_t IconSizes[] = {32, 48, 64, 96, 128};
constexpr size_t IconSizeCount = sizeof(IconSizes) / sizeof(IconSizes[0]);

// Files' own settings, `key=value` lines under `files.` in one file.
struct Preferences
{
    bool toolbar = true;    // files.toolbar
    bool statusbar = true;  // files.statusbar
    bool show_count = true; // files.show_count
    bool show_free = true;  // files.show_free
    bool show_path = true;  // files.show_path
    bool show_size = true;  // files.show_size
    size_t icon_size = 0;   // files.icon_size: an index into IconSizes, set from the size in px
    bool list = true;       // files.view: icons | list
    SortKey sort = SortKey::Name; // files.sort: name | size | modified
    bool sort_descending = false; // files.sort_desc

    bool operator==(const Preferences&) const = default;
};

// An unknown key, a bad value or a line past the bounds leaves the default.
Preferences ParsePreferences(std::string_view text);
// `text` with the one line of `key` replaced, or added at the end; every other line is kept.
// An empty result means the file would pass PreferencesLimit.
std::string WithSetting(std::string_view text, std::string_view key, std::string_view value);

} // namespace FeatherOS::FilesApp

#endif
