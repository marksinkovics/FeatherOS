#include "user/uitest/commands.h"

#include "user/graphics/region.h"

#include "user/desktop/wire/messages.h"

#include <ctype.h>
#include <stdlib.h>

#include <limits>
#include <utility>

namespace FeatherOS::UITestCore
{

namespace
{

constexpr UI::Role LastRole = UI::Role::Canvas;
constexpr uint32_t StateCount = 21;
constexpr uint32_t ActionCount = 13;
constexpr int64_t MaximumTimeoutMs = 3600 * 1000;

bool SameWord(const std::string& word, const char* name)
{
    size_t at = 0;
    for (; at < word.size() && name[at] != 0; ++at)
    {
        if (tolower(static_cast<unsigned char>(word[at])) !=
            tolower(static_cast<unsigned char>(name[at])))
        {
            return false;
        }
    }
    return at == word.size() && name[at] == 0;
}

const char* ActionName(UI::Action action)
{
    switch (action)
    {
    case UI::Action::Press:
        return "Press";
    case UI::Action::Toggle:
        return "Toggle";
    case UI::Action::Increment:
        return "Increment";
    case UI::Action::Decrement:
        return "Decrement";
    case UI::Action::SetValue:
        return "SetValue";
    case UI::Action::SetText:
        return "SetText";
    case UI::Action::SetSelection:
        return "SetSelection";
    case UI::Action::Select:
        return "Select";
    case UI::Action::Sort:
        return "Sort";
    case UI::Action::ShowMenu:
        return "ShowMenu";
    case UI::Action::Dismiss:
        return "Dismiss";
    case UI::Action::Focus:
        return "Focus";
    case UI::Action::Reveal:
        return "Reveal";
    }
    return "";
}

bool ParseNumber(const std::string& word, int64_t limit, int64_t* number)
{
    if (word.empty() || word.size() > 12)
    {
        return false;
    }
    char* end = nullptr;
    const long long parsed = strtoll(word.c_str(), &end, 10);
    if (*end != 0 || parsed < -limit || parsed > limit)
    {
        return false;
    }
    *number = parsed;
    return true;
}

// `ROLE "NAME"` or a path, from positional[*next] on.
bool ParsePath(const std::vector<std::string>& positional, const std::string& app, size_t* next,
               std::string* path, std::string* error)
{
    const std::string& first = positional[*next];
    UI::Role role = UI::Role::Generic;
    if (!ParseRole(first, &role))
    {
        if (!app.empty())
        {
            *error = "--window goes with ROLE \"NAME\", not with a path";
            return false;
        }
        *path = first;
        ++*next;
        return true;
    }
    if (*next + 1 >= positional.size())
    {
        *error = "a role needs a name: " + first + " \"NAME\"";
        return false;
    }
    const std::string& name = positional[*next + 1];
    // A path has no escape, so a name or program with a slash would be several segments.
    if (name.find('/') != std::string::npos || app.find('/') != std::string::npos)
    {
        *error = "a name or --window with a \"/\" cannot be written in a path";
        return false;
    }
    *path = app + "/" + UI::RoleName(role) + ":" + name;
    *next += 2;
    return true;
}

bool ParseTargets(const std::vector<std::string>& positional, Command* command, size_t* next,
                  std::string* error)
{
    const size_t wanted = command->verb == Verb::Drag ? 2 : 1;
    bool named = false;
    while (command->targets.size() < wanted)
    {
        if (*next >= positional.size())
        {
            *error = wanted == 2 ? "drag takes FROM and TO" : "a target is needed";
            return false;
        }
        Target target;
        int64_t x = 0;
        int64_t y = 0;
        if (ParseNumber(positional[*next], Graphics::Region::Limit, &x))
        {
            if (*next + 1 >= positional.size() ||
                !ParseNumber(positional[*next + 1], Graphics::Region::Limit, &y))
            {
                *error = "a place is X Y";
                return false;
            }
            target.x = static_cast<int32_t>(x);
            target.y = static_cast<int32_t>(y);
            *next += 2;
        }
        else
        {
            // --window narrows the ROLE "NAME" targets; a path says its program itself.
            UI::Role role = UI::Role::Generic;
            const bool by_role = ParseRole(positional[*next], &role);
            named = named || by_role;
            if (!ParsePath(positional, by_role ? command->app : std::string(), next, &target.path,
                           error))
            {
                return false;
            }
            if (target.path.empty())
            {
                *error = "a target is needed";
                return false;
            }
        }
        command->targets.push_back(std::move(target));
    }
    if (!command->app.empty() && !named)
    {
        *error = "--window goes with ROLE \"NAME\"";
        return false;
    }
    return true;
}

} // namespace

bool ParseRole(const std::string& word, UI::Role* role)
{
    for (uint32_t index = 0; index <= static_cast<uint32_t>(LastRole); ++index)
    {
        if (SameWord(word, UI::RoleName(static_cast<UI::Role>(index))))
        {
            *role = static_cast<UI::Role>(index);
            return true;
        }
    }
    return false;
}

bool ParseState(const std::string& word, UI::State* state)
{
    for (uint32_t bit = 0; bit < StateCount; ++bit)
    {
        const UI::State candidate = static_cast<UI::State>(1U << bit);
        if (SameWord(word, UI::StateName(candidate)))
        {
            *state = candidate;
            return true;
        }
    }
    return false;
}

bool ParseAction(const std::string& word, UI::Action* action)
{
    for (uint32_t bit = 0; bit < ActionCount; ++bit)
    {
        const UI::Action candidate = static_cast<UI::Action>(1U << bit);
        if (SameWord(word, ActionName(candidate)))
        {
            *action = candidate;
            return true;
        }
    }
    return false;
}

bool SplitWords(const std::string& line, std::vector<std::string>* words)
{
    words->clear();
    std::string word;
    bool in_word = false;
    char quote = 0;
    for (const char c : line)
    {
        if (quote != 0)
        {
            if (c == quote)
            {
                quote = 0;
            }
            else
            {
                word += c;
            }
        }
        else if (c == '"' || c == '\'')
        {
            quote = c;
            in_word = true;
        }
        else if (c == ' ' || c == '\t' || c == '\r')
        {
            if (in_word)
            {
                words->push_back(word);
                word.clear();
                in_word = false;
            }
        }
        else
        {
            word += c;
            in_word = true;
        }
    }
    if (in_word)
    {
        words->push_back(word);
    }
    return quote == 0;
}

bool ParseScript(const std::string& text, std::vector<ScriptStep>* steps, std::string* error)
{
    steps->clear();
    if (text.size() > MaxScriptBytes)
    {
        *error = "the script is over " + std::to_string(MaxScriptBytes) + " bytes";
        return false;
    }
    size_t number = 0;
    for (size_t start = 0; start < text.size();)
    {
        size_t end = text.find('\n', start);
        end = end == std::string::npos ? text.size() : end;
        ScriptStep step;
        step.line = text.substr(start, end - start);
        start = end + 1;
        ++number;
        const std::string where = "line " + std::to_string(number) + ": ";
        if (step.line.size() > MaxScriptLine)
        {
            *error = where + "over " + std::to_string(MaxScriptLine) + " bytes";
            return false;
        }
        std::vector<std::string> words;
        std::string reason;
        if (!SplitWords(step.line, &words))
        {
            reason = "a quote is not closed";
        }
        else if (words.empty() || words[0][0] == '#')
        {
            continue;
        }
        else
        {
            ParseCommand(words, &step.command, &reason);
        }
        if (!reason.empty())
        {
            *error = where + reason;
            return false;
        }
        if (steps->size() == MaxScriptSteps)
        {
            *error = where + "more than " + std::to_string(MaxScriptSteps) + " commands";
            return false;
        }
        steps->push_back(std::move(step));
    }
    if (steps->empty())
    {
        *error = "no command";
        return false;
    }
    return true;
}

const char* Usage()
{
    return "usage: uitest dump [--window APP | --desktop] [--bounds]\n"
           "       uitest wait TARGET [STATE] [--timeout MS]\n"
           "       uitest do TARGET ACTION [VALUE] [--timeout MS]\n"
           "       uitest focus [TARGET]\n"
           "       uitest text TARGET\n"
           "       uitest advance MS\n"
           "       uitest screenshot [--window APP] [--shadow] FILE\n"
           "       uitest key CHORD...\n"
           "       uitest click [--right] [--double] (TARGET | X Y) [--timeout MS]\n"
           "       uitest drag FROM TO [--timeout MS]   (FROM, TO: TARGET or X Y)\n"
           "       uitest --script FILE\n"
           "TARGET is ROLE \"NAME\" [--window APP], or a path APP/Role:Name/#identifier/...\n"
           "STATE and ACTION are the toolkit's names (Focused, Press, SetText ...); VALUE is a\n"
           "number, or the text for SetText. Times are compositor milliseconds;\n"
           "advance moves them with no real wait. Exit 0, 1 (not\n"
           "found, timed out) or 2 (refused, or the compositor does not allow it).\n"
           "screenshot writes the screen, or the one window of APP (without its shadow unless\n"
           "--shadow), to FILE as a PNG and prints its size and checksum.\n"
           "dump --desktop prints the compositor's own tree: the windows and their frames.\n"
           "key, click and drag inject input as the keyboard and the mouse would. A CHORD is\n"
           "Super+Shift+3, Ctrl+C, Tab ... (modifiers Ctrl, Shift, Alt, Super); X Y are screen\n"
           "pixels; an element is clicked at its centre.\n"
           "--script runs the commands of FILE, one a line ('#' starts a comment; single or "
           "double\n"
           "quotes group a name), on one connection and prints \"uitest: [N] LINE\" before and\n"
           "\"uitest: [N] exit C\" after each; the exit is the highest code.\n";
}

bool ParseCommand(const std::vector<std::string>& words, Command* command, std::string* error)
{
    Command parsed;
    if (words.empty())
    {
        *error = "a command is needed";
        return false;
    }
    const std::string& verb = words.front();
    if (verb == "dump")
    {
        parsed.verb = Verb::Dump;
    }
    else if (verb == "wait")
    {
        parsed.verb = Verb::Wait;
    }
    else if (verb == "do")
    {
        parsed.verb = Verb::Do;
    }
    else if (verb == "focus")
    {
        parsed.verb = Verb::Focus;
    }
    else if (verb == "text")
    {
        parsed.verb = Verb::Text;
    }
    else if (verb == "advance")
    {
        parsed.verb = Verb::Advance;
    }
    else if (verb == "screenshot")
    {
        parsed.verb = Verb::Screenshot;
    }
    else if (verb == "key")
    {
        parsed.verb = Verb::Key;
    }
    else if (verb == "click")
    {
        parsed.verb = Verb::Click;
    }
    else if (verb == "drag")
    {
        parsed.verb = Verb::Drag;
    }
    else
    {
        *error = "no command \"" + verb + "\"";
        return false;
    }
    UI::Role role_probe = UI::Role::Generic;
    std::vector<std::string> positional;
    bool options_ended = false;
    for (size_t at = 1; at < words.size(); ++at)
    {
        const std::string& word = words[at];
        // The text of SetText is a word of its own, whatever it starts with.
        const size_t action_at =
            !positional.empty() && ParseRole(positional[0], &role_probe) ? 2 : 1;
        const bool text_follows = parsed.verb == Verb::Do && positional.size() == action_at + 1 &&
                                  SameWord(positional.back(), "SetText");
        const bool option = !options_ended && !text_follows && word.starts_with("--");
        if (!option)
        {
            positional.push_back(word);
        }
        else if (word == "--")
        {
            options_ended = true;
        }
        else if (word == "--bounds")
        {
            parsed.bounds = true;
        }
        else if (word == "--shadow" && parsed.verb == Verb::Screenshot)
        {
            parsed.shadow = true;
        }
        else if (word == "--desktop" && parsed.verb == Verb::Dump)
        {
            parsed.desktop = true;
        }
        else if (word == "--right" && parsed.verb == Verb::Click)
        {
            parsed.right = true;
        }
        else if (word == "--double" && parsed.verb == Verb::Click)
        {
            parsed.twice = true;
        }
        else if (word == "--window" || word == "--timeout")
        {
            if (at + 1 >= words.size())
            {
                *error = word + " needs a value";
                return false;
            }
            const std::string& value = words[++at];
            if (word == "--window")
            {
                parsed.app = value;
            }
            else if (!ParseNumber(value, MaximumTimeoutMs, &parsed.timeout_ms) ||
                     parsed.timeout_ms < 0)
            {
                *error = "--timeout takes milliseconds up to " + std::to_string(MaximumTimeoutMs);
                return false;
            }
        }
        else
        {
            *error = "no option " + word;
            return false;
        }
    }

    size_t next = 0;
    const bool needs_target = parsed.verb == Verb::Wait || parsed.verb == Verb::Do ||
                              parsed.verb == Verb::Focus || parsed.verb == Verb::Text;
    if (needs_target && !positional.empty() &&
        !ParsePath(positional, parsed.app, &next, &parsed.path, error))
    {
        return false;
    }
    if (needs_target && parsed.path.empty() && parsed.verb != Verb::Focus)
    {
        *error = "a target is needed";
        return false;
    }
    if (parsed.desktop && !parsed.app.empty())
    {
        *error = "--desktop and --window do not go together";
        return false;
    }
    switch (parsed.verb)
    {
    case Verb::Advance:
        if (positional.size() != 1 ||
            !ParseNumber(positional[0], Desktop::Wire::MaxAdvanceMs, &parsed.timeout_ms) ||
            parsed.timeout_ms < 0)
        {
            *error =
                "advance takes milliseconds up to " + std::to_string(Desktop::Wire::MaxAdvanceMs);
            return false;
        }
        next = 1;
        break;
    case Verb::Screenshot:
        if (positional.size() != 1 || positional[0].empty())
        {
            *error = "screenshot takes one FILE";
            return false;
        }
        if (parsed.shadow && parsed.app.empty())
        {
            *error = "--shadow goes with --window";
            return false;
        }
        parsed.file = positional[0];
        next = 1;
        break;
    case Verb::Key:
        if (positional.empty() || !parsed.app.empty() || parsed.timeout_ms >= 0)
        {
            *error = "key takes chords only";
            return false;
        }
        for (; next < positional.size(); ++next)
        {
            Chord chord;
            if (!ParseChord(positional[next], &chord))
            {
                *error = "no chord \"" + positional[next] + "\"";
                return false;
            }
            parsed.chords.push_back(chord);
        }
        break;
    case Verb::Click:
    case Verb::Drag:
        if (!ParseTargets(positional, &parsed, &next, error))
        {
            return false;
        }
        break;
    case Verb::Wait:
        if (next < positional.size())
        {
            if (!ParseState(positional[next], &parsed.state))
            {
                *error = "no state \"" + positional[next] + "\"";
                return false;
            }
            parsed.has_state = true;
            ++next;
        }
        break;
    case Verb::Do:
        if (next >= positional.size() || !ParseAction(positional[next], &parsed.action))
        {
            *error = next >= positional.size() ? "an action is needed"
                                               : "no action \"" + positional[next] + "\"";
            return false;
        }
        ++next;
        if (next < positional.size())
        {
            int64_t number = 0;
            if (parsed.action == UI::Action::SetText)
            {
                parsed.text = positional[next];
            }
            else if (ParseNumber(positional[next], std::numeric_limits<int32_t>::max(), &number))
            {
                parsed.value = static_cast<int32_t>(number);
            }
            else
            {
                *error = "the value of " + std::string(ActionName(parsed.action)) +
                         " is a number, not \"" + positional[next] + "\"";
                return false;
            }
            ++next;
        }
        break;
    default:
        break;
    }
    if (next < positional.size())
    {
        *error = "too many words: \"" + positional[next] + "\"";
        return false;
    }
    *command = std::move(parsed);
    return true;
}

} // namespace FeatherOS::UITestCore
