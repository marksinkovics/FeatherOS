#ifndef FEATHEROS_USER_UITEST_COMMANDS_H
#define FEATHEROS_USER_UITEST_COMMANDS_H

#include "user/ui/semantic.h"
#include "user/uitest/chord.h"

#include <stdint.h>

#include <string>
#include <vector>

namespace FeatherOS::UITestCore
{

enum class Verb : uint8_t
{
    Dump,
    Wait,
    Do,
    Focus,
    Text,
    Advance,
    Screenshot,
    Key,
    Click,
    Drag,
};

// Where a click or a drag goes: an element's path, or a place on the screen when it is empty.
struct Target
{
    std::string path;
    int32_t x = 0;
    int32_t y = 0;
};

struct Command
{
    Verb verb = Verb::Dump;
    // `--window`: the program or window the target is in; empty for any, and for a screenshot of
    // the screen.
    std::string app;
    // The element, as UITestCore's paths write it; empty for dump, and for focus without one.
    std::string path;
    bool has_state = false;
    UI::State state = UI::State::Visible;
    UI::Action action = UI::Action::Press;
    int32_t value = 0;
    std::string text;
    bool bounds = false;
    std::string file;
    bool shadow = false;
    // `dump --desktop`: the compositor's own tree.
    bool desktop = false;
    std::vector<Chord> chords;
    // One for a click, FROM and TO for a drag.
    std::vector<Target> targets;
    bool right = false;
    bool twice = false;
    // In compositor milliseconds; -1 for the verb's own (wait 5000, the rest one look); advance's
    // is the time to move.
    int64_t timeout_ms = -1;
};

// The words after the program's name. `ROLE "NAME"` or a path, as Usage says. False leaves the
// reason in `error`.
bool ParseCommand(const std::vector<std::string>& words, Command* command, std::string* error);

// One line of a --script file as words: blanks separate them, and single or double quotes group
// them (a name with a space). False for a quote left open.
bool SplitWords(const std::string& line, std::vector<std::string>* words);

// What a --script file may hold.
constexpr size_t MaxScriptBytes = 64 * 1024;
constexpr size_t MaxScriptSteps = 1000;
constexpr size_t MaxScriptLine = 1024;

struct ScriptStep
{
    std::string line;
    Command command;
};

// The commands of a --script file's text, one a line; blank lines and lines starting with '#' are
// skipped. False leaves "line N: reason" in `error`, also for a text or line past the limits or
// without a command.
bool ParseScript(const std::string& text, std::vector<ScriptStep>* steps, std::string* error);

bool ParseRole(const std::string& word, UI::Role* role);
bool ParseState(const std::string& word, UI::State* state);
bool ParseAction(const std::string& word, UI::Action* action);

const char* Usage();

} // namespace FeatherOS::UITestCore

#endif
