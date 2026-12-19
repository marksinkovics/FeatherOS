#ifndef FEATHEROS_USER_DESKTOP_SETTINGS_PANES_H
#define FEATHEROS_USER_DESKTOP_SETTINGS_PANES_H

#include "user/ui/glyph_ids.h"

#include <stdint.h>

#include <span>
#include <string_view>

namespace FeatherOS::Desktop::SettingsPanes
{

// The panes of System Settings as data (M44 D24): the Settings program draws them and the shell's
// Quill lists them, so both name the same panes.
enum class Group : uint8_t
{
    Personal,
    Hardware,
    Network,
    System,
};

enum class Control : uint8_t
{
    Choice, // one of `options`, the key's value is the option's `value`
    Switch, // `on` or `off`
    Slider, // the key's value is a number from 0 to 100
    // The three below belong to administrator rows (`admin`): the program asks the administrator's
    // dialog, not the shell, so they have no key.
    Action, // a push button
    Entry,  // a text field and an Apply button
    Zone,   // a search field, the matching zones and an Apply button
    // The display's resolution: a drop-down of the compositor's modes and an Apply button. The
    // compositor applies it, so the row has no key and its `admin` only marks it as the program's.
    Mode,
};

struct Option
{
    std::string_view value;
    std::string_view label;
};

// A row is real (it has a key the shell answers), an administrator's row (`admin` names what the
// Settings program does, and the shell's relay never sees it: it has no key), or disabled with its
// sentence (I20): a disabled row has no control behind it.
struct Row
{
    std::string_view id;
    std::string_view label;
    std::string_view hint;
    Control control = Control::Switch;
    std::string_view key;
    std::span<const Option> options;
    std::string_view disabled;
    std::string_view admin = {};
};

// What a read-only pane shows: facts the program reads from the system, not a key.
enum class Info : uint8_t
{
    None,
    Display,
    Disks,
    Network,
    About,
    DateTime,
    Users,
    Services,
    Sound,
    Privacy, // the confined apps' folders and Full Disk Access (folder-grants.md step 4)
};

// A pane with rows is built; one with `info` lists facts and then `sentence`, if any; one with
// neither shows `sentence` alone. Only a pane with administrator rows may have rows together with
// `info` (facts first, then the rows) and `sentence` (after the rows).
struct Pane
{
    std::string_view id;
    std::string_view name;
    Group group = Group::Personal;
    std::span<const Row> rows;
    std::string_view sentence;
    Info info = Info::None;
    UI::GlyphId glyph = UI::GlyphId::Gear;
};

std::span<const Pane> Panes();
// 0xRRGGBB: panes are coloured by group, as apps are by category.
uint32_t TileColor(Group group);
const Pane* FindPane(std::string_view id);
std::string_view GroupName(Group group);

// A choice with more than MaximumSegments options, or an option longer than MaximumSegmentChars,
// is a drop-down; fewer and shorter ones are segments side by side.
constexpr size_t MaximumSegments = 3;
constexpr size_t MaximumSegmentChars = 12;
bool UsesDropdown(const Row& row);

constexpr size_t GroupCount = 4;
constexpr std::string_view NotAvailableYet = "Not available yet";

} // namespace FeatherOS::Desktop::SettingsPanes

#endif
