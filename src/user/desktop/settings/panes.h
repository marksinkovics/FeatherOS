#ifndef FEATHEROS_USER_DESKTOP_SETTINGS_PANES_H
#define FEATHEROS_USER_DESKTOP_SETTINGS_PANES_H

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
};

struct Option
{
    std::string_view value;
    std::string_view label;
};

// A row is real (it has a key the shell answers) or disabled with its sentence (I20): a disabled
// row has no control behind it.
struct Row
{
    std::string_view id;
    std::string_view label;
    std::string_view hint;
    Control control = Control::Switch;
    std::string_view key;
    std::span<const Option> options;
    std::string_view disabled;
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
};

// A pane with rows is built; one with `info` lists facts and then `sentence`, if any; one with
// neither shows `sentence` alone.
struct Pane
{
    std::string_view id;
    std::string_view name;
    Group group = Group::Personal;
    std::span<const Row> rows;
    std::string_view sentence;
    Info info = Info::None;
};

std::span<const Pane> Panes();
const Pane* FindPane(std::string_view id);
std::string_view GroupName(Group group);

constexpr size_t GroupCount = 4;
constexpr std::string_view NotAvailableYet = "Not available yet";

} // namespace FeatherOS::Desktop::SettingsPanes

#endif
