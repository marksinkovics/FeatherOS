#ifndef FEATHEROS_USER_DESKTOP_SHELL_FEATHER_LISTS_H
#define FEATHEROS_USER_DESKTOP_SHELL_FEATHER_LISTS_H

#include "user/desktop/session/registry.h"
#include "user/desktop/shell/results.h"
#include "user/desktop/shell/settings.h"
#include "user/ui/glyph_ids.h"

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace FeatherOS::Desktop::Shell
{

constexpr size_t MaxFavorites = 16;
constexpr size_t MaxFeatherRecent = 5;

enum class FeatherChip : uint8_t
{
    Favorites,
    Recent,
    All,
    Accessories,
    Games,
    System,
    Settings,
};

constexpr size_t FeatherChipCount = 7;

const char* FeatherChipName(FeatherChip chip);

// One row of the Feather menu's list: an app, or a Settings pane (opened with its ID as the note).
struct FeatherEntry
{
    bool pane = false;
    std::string id;
    std::string name;
    std::string description;
    UI::GlyphId glyph = UI::GlyphId::Shapes;
    bool has_color = false;
    uint32_t color = 0;
    bool enabled = true;
    std::string disabled_reason;
};

struct FeatherSource
{
    const Session::Registry* registry = nullptr;
    std::vector<Candidate> panes;
    std::vector<std::string> favorites;
    std::vector<std::string> recent;
    bool settings_installed = true;
};

// The prototype's `openFeather` lists. A query (substring of name and description, folded for
// ASCII) shows apps and panes together, the best position in the name first; without one the chip
// picks: Favorites and Recent in their own order, the others by name.
std::vector<FeatherEntry> FeatherList(const FeatherSource& source, FeatherChip chip,
                                      std::string_view query);

// `favorites` and `recent` live in Settings::others as comma-separated app IDs.
std::vector<std::string> ReadIdList(const Settings& settings, std::string_view key,
                                    const std::vector<std::string>& fallback, size_t limit);
void WriteIdList(Settings* settings, std::string_view key, const std::vector<std::string>& ids);
const std::vector<std::string>& DefaultFavorites();

// Moves `id` to the front, at most `limit` kept. Returns whether the list changed.
bool PushRecent(std::vector<std::string>* list, std::string_view id, size_t limit);

} // namespace FeatherOS::Desktop::Shell

#endif
