#include "user/uitest/commands.h"

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <vector>

namespace
{

namespace T = FeatherOS::UITestCore;
namespace UI = FeatherOS::UI;

bool Parse(const std::vector<std::string>& words, T::Command* command, std::string* error)
{
    return T::ParseCommand(words, command, error);
}

} // namespace

TEST_CASE("uitest commands: dump, wait, do, focus and text parse as the design writes them",
          "[uitest][commands]")
{
    T::Command command;
    std::string error;

    REQUIRE(Parse({"dump", "--window", "elements", "--bounds"}, &command, &error));
    CHECK(command.verb == T::Verb::Dump);
    CHECK(command.app == "elements");
    CHECK(command.bounds);
    CHECK(command.path.empty());

    REQUIRE(Parse({"wait", "button", "Primary", "focused", "--timeout", "250"}, &command, &error));
    CHECK(command.verb == T::Verb::Wait);
    CHECK(command.path == "/Button:Primary");
    CHECK(command.has_state);
    CHECK(command.state == UI::State::Focused);
    CHECK(command.timeout_ms == 250);

    REQUIRE(Parse({"wait", "Button", "Primary", "--window", "elements"}, &command, &error));
    CHECK(command.path == "elements/Button:Primary");
    CHECK_FALSE(command.has_state);
    CHECK(command.timeout_ms == -1);

    REQUIRE(Parse({"do", "Slider", "Sample slider", "SetValue", "-5"}, &command, &error));
    CHECK(command.action == UI::Action::SetValue);
    CHECK(command.value == -5);
    REQUIRE(Parse({"do", "elements/TextField:Search files", "SetText", "hello world"}, &command,
                  &error));
    CHECK(command.path == "elements/TextField:Search files");
    CHECK(command.action == UI::Action::SetText);
    CHECK(command.text == "hello world");

    REQUIRE(Parse({"focus"}, &command, &error));
    CHECK(command.path.empty());
    REQUIRE(Parse({"focus", "elements/#primary"}, &command, &error));
    CHECK(command.path == "elements/#primary");
    REQUIRE(Parse({"text", "TextField", "Folder name"}, &command, &error));
    CHECK(command.verb == T::Verb::Text);
}

TEST_CASE("uitest commands: what is wrong is said", "[uitest][commands]")
{
    T::Command command;
    std::string error;
    const std::vector<std::vector<std::string>> bad = {
        {},
        {"nothing"},
        {"wait"},
        {"wait", "Button"},
        {"wait", "Button", "Primary", "Flying"},
        {"do", "Button", "Primary"},
        {"do", "Button", "Primary", "Fly"},
        {"do", "Button", "Primary", "SetValue", "many"},
        {"do", "Button", "Primary", "SetValue", "99999999999"},
        {"do", "Button", "Primary", "Press", "1", "2"},
        {"text"},
        {"dump", "--timeout"},
        {"dump", "--timeout", "-3"},
        {"dump", "--timeout", "x"},
        {"dump", "--no-such"},
        {"wait", "elements/Button:Primary", "--window", "elements"},
        {"do", "Button", "a/b", "Press"},
        {"do", "Button", "Primary", "Press", "--window", "x/y"},
    };
    for (const std::vector<std::string>& words : bad)
    {
        const std::string first = words.empty() ? std::string("(no words)") : words.front();
        INFO(first);
        CHECK_FALSE(Parse(words, &command, &error));
        CHECK_FALSE(error.empty());
    }
}

TEST_CASE("uitest commands: roles, states and actions by their toolkit names", "[uitest][commands]")
{
    UI::Role role = UI::Role::Generic;
    CHECK(T::ParseRole("SegmentedControl", &role));
    CHECK(role == UI::Role::SegmentedControl);
    CHECK(T::ParseRole("canvas", &role));
    CHECK(role == UI::Role::Canvas);
    CHECK_FALSE(T::ParseRole("Buttons", &role));
    UI::State state = UI::State::Enabled;
    CHECK(T::ParseState("composing", &state));
    CHECK(state == UI::State::Composing);
    CHECK_FALSE(T::ParseState("", &state));
    UI::Action action = UI::Action::Press;
    CHECK(T::ParseAction("reveal", &action));
    CHECK(action == UI::Action::Reveal);
    CHECK_FALSE(T::ParseAction("Pressed", &action));
}

TEST_CASE("uitest commands: the text of SetText is a word, and -- ends the options",
          "[uitest][commands]")
{
    T::Command command;
    std::string error;
    REQUIRE(Parse({"do", "TextField", "Search", "SetText", "--hello"}, &command, &error));
    CHECK(command.text == "--hello");
    CHECK(command.path == "/TextField:Search");
    REQUIRE(Parse({"do", "elements/TextField:Search", "SetText", "--bounds", "--window", "e"},
                  &command, &error) == false);
    REQUIRE(Parse({"do", "elements/TextField:Search", "SetText", "--bounds"}, &command, &error));
    CHECK(command.text == "--bounds");
    CHECK_FALSE(command.bounds);
    REQUIRE(Parse({"do", "--window", "e", "--", "Button", "Primary", "Press"}, &command, &error));
    CHECK(command.app == "e");
    CHECK(command.path == "e/Button:Primary");
    CHECK_FALSE(Parse({"do", "Button", "Primary", "--hello", "Press"}, &command, &error));
}

TEST_CASE("uitest commands: a script line splits on blanks, and quotes group words",
          "[uitest][commands]")
{
    std::vector<std::string> words;
    REQUIRE(T::SplitWords("do Button 'Show notification' Press", &words));
    CHECK(words == std::vector<std::string>{"do", "Button", "Show notification", "Press"});
    REQUIRE(T::SplitWords("  wait   Button \"a 'b'\"  ", &words));
    CHECK(words == std::vector<std::string>{"wait", "Button", "a 'b'"});
    REQUIRE(T::SplitWords("do TextField Name SetText ''", &words));
    CHECK(words == std::vector<std::string>{"do", "TextField", "Name", "SetText", ""});
    REQUIRE(T::SplitWords("", &words));
    CHECK(words.empty());
    CHECK_FALSE(T::SplitWords("wait Button 'Open", &words));
}

TEST_CASE("uitest commands: advance takes milliseconds and no target", "[uitest][commands]")
{
    T::Command command;
    std::string error;
    REQUIRE(Parse({"advance", "4600"}, &command, &error));
    CHECK(command.verb == T::Verb::Advance);
    CHECK(command.timeout_ms == 4600);
    CHECK_FALSE(Parse({"advance"}, &command, &error));
    CHECK_FALSE(Parse({"advance", "-1"}, &command, &error));
    CHECK_FALSE(Parse({"advance", "x"}, &command, &error));
    CHECK_FALSE(Parse({"advance", "10", "20"}, &command, &error));
    REQUIRE(Parse({"advance", "60000"}, &command, &error));
    CHECK_FALSE(Parse({"advance", "60001"}, &command, &error));
    CHECK_FALSE(Parse({"advance", "3600000"}, &command, &error));
}

TEST_CASE("uitest commands: screenshot takes a file, a window and its shadow",
          "[uitest][commands]")
{
    T::Command command;
    std::string error;
    REQUIRE(Parse({"screenshot", "/tmp/s.png"}, &command, &error));
    CHECK(command.verb == T::Verb::Screenshot);
    CHECK(command.file == "/tmp/s.png");
    CHECK(command.app.empty());
    CHECK_FALSE(command.shadow);
    REQUIRE(Parse({"screenshot", "--window", "elements", "--shadow", "e.png"}, &command, &error));
    CHECK(command.app == "elements");
    CHECK(command.shadow);
    CHECK(command.file == "e.png");
    CHECK_FALSE(Parse({"screenshot"}, &command, &error));
    CHECK_FALSE(Parse({"screenshot", "a.png", "b.png"}, &command, &error));
    CHECK_FALSE(Parse({"screenshot", "--shadow", "a.png"}, &command, &error));
    CHECK_FALSE(Parse({"dump", "--shadow"}, &command, &error));
}

TEST_CASE("uitest commands: key takes chords, click and drag a target or a place",
          "[uitest][commands]")
{
    T::Command command;
    std::string error;
    REQUIRE(T::ParseCommand({"key", "Super+Shift+3", "Ctrl+C"}, &command, &error));
    CHECK(command.verb == T::Verb::Key);
    REQUIRE(command.chords.size() == 2);
    CHECK(command.chords[0].code == 4);
    CHECK(command.chords[0].modifiers == 17);

    REQUIRE(T::ParseCommand({"click", "--right", "--double", "Button", "OK", "--window", "notes"},
                            &command, &error));
    CHECK(command.verb == T::Verb::Click);
    CHECK(command.right);
    CHECK(command.twice);
    REQUIRE(command.targets.size() == 1);
    CHECK(command.targets[0].path == "notes/Button:OK");

    REQUIRE(T::ParseCommand({"drag", "10", "20", "Button", "OK"}, &command, &error));
    REQUIRE(command.targets.size() == 2);
    CHECK(command.targets[0].path.empty());
    CHECK(command.targets[0].x == 10);
    CHECK(command.targets[0].y == 20);
    CHECK(command.targets[1].path == "/Button:OK");

    REQUIRE(T::ParseCommand({"dump", "--desktop", "--bounds"}, &command, &error));
    CHECK(command.desktop);

    const std::vector<std::vector<std::string>> wrong = {
        {"key"},
        {"key", "Hyper+A"},
        {"key", "Tab", "--window", "notes"},
        {"click"},
        {"click", "10"},
        {"click", "10", "ten"},
        {"click", "Button"},
        {"click", "10", "20", "30"},
        {"click", "10", "20", "--window", "notes"},
        {"drag", "10", "20"},
        {"drag", "10", "20", "30"},
        {"wait", "Button", "OK", "--right"},
        {"drag", "--double", "1", "2", "3", "4"},
        {"dump", "--desktop", "--window", "notes"},
    };
    for (const std::vector<std::string>& words : wrong)
    {
        std::string line;
        for (const std::string& word : words)
        {
            line += word + " ";
        }
        CAPTURE(line);
        CHECK_FALSE(T::ParseCommand(words, &command, &error));
    }
}

TEST_CASE("uitest commands: the events of a chord, a click and a drag", "[uitest][commands]")
{
    T::Chord chord;
    REQUIRE(T::ParseChord("Super+Shift+3", &chord));
    const auto keys = T::ChordEvents(chord);
    REQUIRE(keys.size() == 6);
    const uint32_t codes[] = {125, 42, 4, 4, 42, 125};
    for (size_t at = 0; at < keys.size(); ++at)
    {
        CHECK(keys[at].code == codes[at]);
        CHECK(keys[at].pressed == (at < 3 ? 1U : 0U));
    }

    CHECK(T::ClickEvents(5, 6, false, false).size() == 3);
    const auto twice = T::ClickEvents(5, 6, true, true);
    REQUIRE(twice.size() == 5);
    CHECK(twice[1].buttons == 2);
    CHECK(twice[2].buttons == 0);
    CHECK(twice[3].buttons == 2);

    const auto drag = T::DragEvents(0, 0, 80, -16);
    REQUIRE(drag.size() == 11);
    CHECK(drag[0].buttons == 0);
    CHECK(drag[1].buttons == 1);
    CHECK(drag[2].x == 10);
    CHECK(drag[2].y == -2);
    CHECK(drag[9].x == 80);
    CHECK(drag[9].buttons == 1);
    CHECK(drag[10].buttons == 0);
}

TEST_CASE("uitest commands: a script has limits on its size, its lines and its commands",
          "[uitest][commands]")
{
    std::vector<T::ScriptStep> steps;
    std::string error;
    REQUIRE(T::ParseScript("# a comment\n\ndump\nadvance 100\n", &steps, &error));
    CHECK(steps.size() == 2);
    CHECK(steps[1].line == "advance 100");

    CHECK_FALSE(T::ParseScript("", &steps, &error));
    CHECK_FALSE(T::ParseScript("# nothing\n", &steps, &error));
    CHECK_FALSE(T::ParseScript("dump\nwait\n", &steps, &error));
    CHECK(error.starts_with("line 2: "));
    CHECK_FALSE(T::ParseScript("wait Button 'open\n", &steps, &error));

    std::string many;
    for (size_t at = 0; at < T::MaxScriptSteps; ++at)
    {
        many += "dump\n";
    }
    REQUIRE(T::ParseScript(many, &steps, &error));
    CHECK(steps.size() == T::MaxScriptSteps);
    CHECK_FALSE(T::ParseScript(many + "dump\n", &steps, &error));

    const std::string line(T::MaxScriptLine - 16, 'x');
    REQUIRE(T::ParseScript("do Button " + line + " Press\n", &steps, &error));
    CHECK_FALSE(T::ParseScript("do Button " + line + "xxxxxxxxxx Press\n", &steps, &error));

    // Comment lines of 64 bytes: 60 KB is read, 70 KB is refused.
    const std::string padding = "#" + std::string(62, ' ') + "\n";
    std::string big;
    while (big.size() < 60000)
    {
        big += padding;
    }
    REQUIRE(T::ParseScript(big + "dump\n", &steps, &error));
    while (big.size() < 70000)
    {
        big += padding;
    }
    big += "dump\n";
    CHECK_FALSE(T::ParseScript(big, &steps, &error));
}
