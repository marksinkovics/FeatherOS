#ifndef FEATHEROS_USER_DESKTOP_SHELL_RESULTS_H
#define FEATHEROS_USER_DESKTOP_SHELL_RESULTS_H

#include "user/desktop/shell/commands.h"

#include <stddef.h>
#include <stdint.h>
#include <string>
#include <string_view>
#include <vector>

namespace FeatherOS::Desktop::Shell
{

// Design 1.16.
constexpr size_t MaxQuillBytes = 1024;
constexpr size_t MaxQuillResults = 256;
constexpr size_t QuillGroupItems = 4;
constexpr size_t QuillPrefixItems = 40;
constexpr size_t QuillSuggested = 3;

// One thing Quill can find. The names are text of other programs (registered names, window
// titles): the view draws them as `Foreign`.
struct Candidate
{
    // An app's ID for a window and an app, a command's ID for a command.
    std::string id;
    std::string name;
    std::string description;
    std::string keys;
    // Not empty: shown, and Enter does nothing.
    std::string disabled_reason;
    // The row's tile: a tile in `color` (0xRRGGBB) for an app, the neutral one without.
    UI::GlyphId glyph = UI::GlyphId::Shapes;
    bool has_color = false;
    uint32_t color = 0;
};

struct Pools
{
    std::vector<Candidate> windows;
    std::vector<Candidate> apps;
    std::vector<Candidate> commands;
    std::vector<Candidate> settings;
    // App IDs, the latest first.
    std::vector<std::string> recent;
    // D18 and design 1.8: what needs a program that is not in the registry is disabled.
    bool terminal_installed = false;
    bool settings_installed = false;
    // Copy Result waits for M45's clipboard.
    bool clipboard_available = false;
};

enum class ItemKind : uint8_t
{
    Calculation,
    Run,
    Window,
    App,
    Command,
    Setting,
    Note,
};

struct Item
{
    ItemKind kind = ItemKind::Note;
    // The position in the pool of its kind, -1 for the others.
    int32_t source = -1;
    std::string name;
    std::string description;
    // The Enter action, and the one of Shift+Enter (empty: none).
    std::string verb;
    std::string alternate;
    std::vector<std::string> meta;
    bool enabled = true;
    std::string disabled_reason;
    UI::GlyphId glyph = UI::GlyphId::Shapes;
    bool has_color = false;
    uint32_t color = 0;
};

struct Group
{
    std::string header;
    std::vector<Item> items;
};

std::vector<Candidate> SettingsCandidates();

Candidate CommandCandidate(const Command& command, const CommandContext& context);

// The prototype's quillResults: Answer, Top hit and the pools in order, then Run; a prefix
// (> = $ / @) names one pool. No text: Running, Suggested, Quick actions. Files wait for M44 B1,
// so `/` gives one note. More than MaxQuillBytes of text gives nothing.
std::vector<Group> QuillResults(std::string_view text, const Pools& pools);

} // namespace FeatherOS::Desktop::Shell

#endif
