#include <catch2/catch_test_macros.hpp>

#include "user/calculator.h"
#include "user/desktop/shell/commands.h"
#include "user/desktop/shell/results.h"
#include "user/desktop/shell/score.h"

#include <algorithm>
#include <fstream>
#include <string>
#include <vector>

using namespace FeatherOS::Desktop::Shell;
namespace User = FeatherOS::User;

namespace
{

// tests/unit/user/data/quill_oracle.txt is what the prototype's own script answers
// (tools/gui/quill_oracle.mjs): qScore, calcEval, qCommands and quillResults.
std::vector<std::string> Split(const std::string& line)
{
    std::vector<std::string> fields;
    size_t start = 0;
    for (;;)
    {
        const size_t tab = line.find('\t', start);
        if (tab == std::string::npos)
        {
            fields.push_back(line.substr(start));
            return fields;
        }
        fields.push_back(line.substr(start, tab - start));
        start = tab + 1;
    }
}

struct ExpectedItem
{
    std::string kind;
    int source;
    std::string name;
    std::string description;
    std::string verb;
    std::string alternate;
    std::string meta;
};

struct ExpectedGroup
{
    std::string header;
    std::vector<ExpectedItem> items;
};

struct ExpectedQuery
{
    std::string text;
    std::vector<ExpectedGroup> groups;
};

struct Scenario
{
    std::string name;
    CommandContext context;
    std::vector<std::vector<std::string>> commands;
    std::vector<std::vector<std::string>> windows;
    std::vector<std::vector<std::string>> apps;
    std::vector<std::vector<std::string>> settings;
    std::vector<std::string> recent;
    std::vector<ExpectedQuery> queries;
};

struct ScoreRow
{
    std::string query;
    std::string text;
    int value;
};

struct Oracle
{
    std::vector<ScoreRow> scores;
    std::vector<std::vector<std::string>> calcs;
    std::vector<Scenario> scenarios;
};

Snap SnapOf(const std::string& name)
{
    if (name == "left")
    {
        return Snap::Left;
    }
    if (name == "right")
    {
        return Snap::Right;
    }
    return name == "max" ? Snap::Maximized : Snap::None;
}

const Oracle& TheOracle()
{
    static const Oracle oracle = []
    {
        Oracle result;
        std::ifstream file(std::string(FEATHEROS_TREE_DIRECTORY) + "/quill_oracle.txt");
        REQUIRE(file.is_open());
        std::string line;
        while (std::getline(file, line))
        {
            if (line.empty() || line[0] == '#')
            {
                continue;
            }
            const std::vector<std::string> f = Split(line);
            if (f[0] == "score")
            {
                result.scores.push_back({f[1], f[2], std::stoi(f[3])});
            }
            else if (f[0] == "calc")
            {
                result.calcs.push_back(f);
            }
            else if (f[0] == "scenario")
            {
                result.scenarios.emplace_back();
                result.scenarios.back().name = f[1];
            }
            else if (f[0] == "state")
            {
                CommandContext& c = result.scenarios.back().context;
                c.theme_family = static_cast<uint32_t>(std::stoi(f[1]));
                c.theme_mode = f[2] == "light" ? ThemeMode::Light : ThemeMode::Dark;
                c.workspace = static_cast<uint32_t>(std::stoi(f[3]));
                c.workspace_count = static_cast<uint32_t>(std::stoi(f[4]));
                c.motion = f[5] == "1";
                c.window_buttons_left = f[6] == "left";
                c.trash_items = static_cast<uint32_t>(std::stoi(f[7]));
                c.has_focus = f[8] == "1";
                c.focused_name = f[9];
                c.focused_snap = SnapOf(f[10]);
                c.focused_workspace = static_cast<uint32_t>(std::stoi(f[11]));
            }
            else if (f[0] == "command")
            {
                result.scenarios.back().commands.push_back({f[1], f[2], f[3]});
            }
            else if (f[0] == "window")
            {
                result.scenarios.back().windows.push_back({f[1], f[2], f[3], f[4]});
            }
            else if (f[0] == "app")
            {
                result.scenarios.back().apps.push_back({f[1], f[2], f[3], f[4]});
            }
            else if (f[0] == "setting")
            {
                result.scenarios.back().settings.push_back({f[1], f[2], f[3]});
            }
            else if (f[0] == "recent")
            {
                const std::string& ids = f[1];
                size_t start = 0;
                while (start < ids.size())
                {
                    size_t space = ids.find(' ', start);
                    space = space == std::string::npos ? ids.size() : space;
                    result.scenarios.back().recent.push_back(ids.substr(start, space - start));
                    start = space + 1;
                }
            }
            else if (f[0] == "query")
            {
                result.scenarios.back().queries.push_back({f[1], {}});
            }
            else if (f[0] == "group")
            {
                result.scenarios.back().queries.back().groups.push_back({f[1], {}});
            }
            else if (f[0] == "item")
            {
                result.scenarios.back().queries.back().groups.back().items.push_back(
                    {f[1], std::stoi(f[2]), f[3], f[4], f[5], f[6], f[7]});
            }
        }
        return result;
    }();
    return oracle;
}

const char* KindName(ItemKind kind)
{
    switch (kind)
    {
    case ItemKind::Calculation:
        return "calc";
    case ItemKind::Run:
        return "shell";
    case ItemKind::Window:
        return "win";
    case ItemKind::App:
        return "app";
    case ItemKind::Command:
        return "cmd";
    case ItemKind::Setting:
        return "set";
    case ItemKind::Note:
        return "note";
    }
    return "";
}

std::string Join(const std::vector<std::string>& parts)
{
    std::string text;
    for (size_t index = 0; index < parts.size(); ++index)
    {
        text += (index == 0 ? "" : "|") + parts[index];
    }
    return text;
}

bool OmittedFromTheOracle(const std::string& name)
{
    return name == "Compare Themes" || name.rfind("Rendering: ", 0) == 0 || name == "Mode: Auto";
}

Pools PoolsOf(const Scenario& scenario)
{
    Pools pools;
    pools.terminal_installed = true;
    pools.settings_installed = true;
    pools.clipboard_available = true;
    for (const auto& w : scenario.windows)
    {
        pools.windows.push_back({w[3], w[0], w[1], w[2], ""});
    }
    for (const auto& a : scenario.apps)
    {
        pools.apps.push_back({a[0], a[1], a[2], a[3], ""});
    }
    // The registry's commands know their ids; the prototype's two studio commands do not.
    const std::vector<Command> ours = QCommands(scenario.context);
    for (const auto& c : scenario.commands)
    {
        std::string id;
        for (const Command& command : ours)
        {
            if (command.name == c[0])
            {
                id = std::string(command.id);
            }
        }
        pools.commands.push_back({id, c[0], c[1], c[2], ""});
    }
    for (const auto& s : scenario.settings)
    {
        pools.settings.push_back({"", s[0], s[1], s[2], ""});
    }
    pools.recent = scenario.recent;
    return pools;
}

class Recorder final : public Actions
{
public:
    std::vector<std::string> calls;

    void SnapFocused(Snap snap) override { Note("snap", static_cast<uint32_t>(snap)); }
    void MinimizeFocused() override { Note("minimize", 0); }
    void CloseFocused() override { Note("close", 0); }
    void MoveFocusedToWorkspace(uint32_t workspace) override { Note("move", workspace); }
    void GoToWorkspace(uint32_t workspace) override { Note("go", workspace); }
    void ShowDesktop() override { Note("desktop", 0); }
    void SetThemeFamily(uint32_t family) override { Note("family", family); }
    void SetThemeMode(ThemeMode mode) override { Note("mode", static_cast<uint32_t>(mode)); }
    void OpenOverview() override { Note("overview", 0); }
    void SwitchWindow() override { Note("switch", 0); }
    void EmptyTrash() override { Note("trash", 0); }
    void SetWindowButtonsLeft(bool left) override { Note("buttons", left ? 1 : 0); }
    void SetMotion(bool on) override { Note("motion", on ? 1 : 0); }
    void CustomizePanels() override { Note("customize", 0); }
    void ShowShortcuts() override { Note("shortcuts", 0); }
    void ShowAbout() override { Note("about", 0); }
    void LockScreen() override { Note("lock", 0); }
    void Sleep() override { Note("sleep", 0); }
    void LogOut() override { Note("logout", 0); }
    void Restart() override { Note("restart", 0); }
    void ShutDown() override { Note("shutdown", 0); }

private:
    void Note(const char* name, uint32_t argument)
    {
        calls.push_back(std::string(name) + ":" + std::to_string(argument));
    }
};

std::vector<std::string> Names(const std::vector<Command>& commands)
{
    std::vector<std::string> names;
    for (const Command& command : commands)
    {
        names.push_back(command.name);
    }
    return names;
}

} // namespace

TEST_CASE("quill.score: the prototype's qScore, 4092 pairs", "[quill]")
{
    REQUIRE(TheOracle().scores.size() > 1000);
    for (const ScoreRow& row : TheOracle().scores)
    {
        INFO("query '" << row.query << "' text '" << row.text << "'");
        REQUIRE(QScore(row.query, row.text) == row.value);
    }
}

TEST_CASE("quill.score: each rule and its number", "[quill]")
{
    REQUIRE(QScore("files", "Files") == 100);
    REQUIRE(QScore("fil", "Files") == 90);
    REQUIRE(QScore("sea", "Quill search") == 75);
    REQUIRE(QScore("ill", "Quill search") == 55);
    REQUIRE(QScore("uls", "Quill search") == 20);
    REQUIRE(QScore("zzz", "Quill search") == 0);
    // A prefix beats a word, a word beats the inside: the numbers are an order.
    REQUIRE(QScore("a", "a b") == 90);
    REQUIRE(QScore("b", "a b") == 75);
    REQUIRE(QScore("c", "abc") == 55);
}

TEST_CASE("quill.score: ASCII case folds, other bytes do not, a short spread is nothing", "[quill]")
{
    REQUIRE(QScore("FILES", "files") == 100);
    REQUIRE(QScore("files", "FiLeS") == 100);
    REQUIRE(QScore("É", "é") == 0);
    REQUIRE(QScore("é", "é") == 100);
    // Fewer than three characters never spread.
    REQUIRE(QScore("fe", "f x e") == 0);
    REQUIRE(QScore("fxe", "f x e") == 20);
    // The letters must come within twice the query's length.
    REQUIRE(QScore("abc", "a....b....c") == 0);
    REQUIRE(QScore("abc", "a.b.c") == 20);
    REQUIRE(QScore("abc", "a..b.c") == 20);
    REQUIRE(QScore("abc", "a..b..c") == 0);
}

TEST_CASE("quill.calculator: the prototype's answers, errors and what is left out", "[quill]")
{
    size_t exact = 0;
    for (const std::vector<std::string>& row : TheOracle().calcs)
    {
        const std::string& expression = row[1];
        const std::string& kind = row[2];
        INFO("expression '" << expression << "' (" << kind << ")");
        const User::Calculation calculation = User::Calculate(expression.c_str());
        if (kind != "exact")
        {
            REQUIRE(calculation.error != User::CalculationError::None);
            continue;
        }
        ++exact;
        REQUIRE(calculation.error == User::CalculationError::None);
        char text[User::FormattedRationalLength];
        User::FormatRational(calculation.value, text);
        REQUIRE(row[3] == text);
        char based[User::FormattedBaseLength];
        const bool has_base = User::FormatBase(calculation.value, 16, based);
        REQUIRE(has_base == !row[4].empty());
        if (has_base)
        {
            REQUIRE("hex " + std::string(based) == row[4]);
            REQUIRE(User::FormatBase(calculation.value, 2, based));
            REQUIRE("bin " + std::string(based) == row[5]);
        }
    }
    REQUIRE(exact > 50);
}

TEST_CASE("quill.commands: qCommands per state against the prototype's list", "[quill]")
{
    for (const Scenario& scenario : TheOracle().scenarios)
    {
        INFO("scenario " << scenario.name);
        std::vector<std::vector<std::string>> expected;
        for (const auto& command : scenario.commands)
        {
            if (!OmittedFromTheOracle(command[0]))
            {
                expected.push_back(command);
            }
        }
        const std::vector<Command> ours = QCommands(scenario.context);
        REQUIRE(ours.size() == expected.size());
        for (size_t index = 0; index < ours.size(); ++index)
        {
            INFO("command " << expected[index][0]);
            REQUIRE(ours[index].name == expected[index][0]);
            REQUIRE(ours[index].description == expected[index][1]);
            REQUIRE(ours[index].keys == expected[index][2]);
        }
    }
}

TEST_CASE("quill.commands: states the prototype's script has no scenario for", "[quill]")
{
    CommandContext context;
    context.workspace_count = 2;
    std::vector<std::string> names = Names(QCommands(context));
    REQUIRE(std::find(names.begin(), names.end(), "Snap Window Left") == names.end());
    REQUIRE(std::find(names.begin(), names.end(), "Go to Workspace 1") == names.end());
    REQUIRE(std::find(names.begin(), names.end(), "Go to Workspace 2") != names.end());
    REQUIRE(std::find(names.begin(), names.end(), "Compare Themes") == names.end());
    REQUIRE(std::find(names.begin(), names.end(), "Mode: Auto") == names.end());
    for (const std::string& name : names)
    {
        REQUIRE(name.rfind("Rendering", 0) != 0);
    }

    context.trash_items = 1;
    context.has_focus = true;
    context.focused_name = "Files";
    context.focused_snap = Snap::Right;
    for (const Command& command : QCommands(context))
    {
        if (command.id == "trash.empty")
        {
            REQUIRE(command.description == "1 item");
        }
        REQUIRE(command.name != "Snap Window Right");
        REQUIRE(command.name != "Move Window to Workspace 1");
    }

    context.workspace_count = 400;
    size_t goes = 0;
    for (const Command& command : QCommands(context))
    {
        goes += command.id == "workspace.go" ? 1 : 0;
    }
    REQUIRE(goes == MaxWorkspaces - 1);
}

TEST_CASE("quill.commands: one registry, the same code from every entry (I16)", "[quill]")
{
    CommandContext context;
    context.has_focus = true;
    context.focused_name = "Files";
    context.focused_snap = Snap::Left;
    context.workspace_count = 3;
    const std::vector<Command> commands = QCommands(context);
    size_t run = 0;
    for (const Command& command : commands)
    {
        Recorder from_quill;
        Recorder from_menu;
        const bool available = IsAvailable(command, context);
        REQUIRE(RunCommand(command, context, from_quill) == available);
        REQUIRE(RunCommandById(command.id, command.argument, context, from_menu) == available);
        REQUIRE(from_quill.calls == from_menu.calls);
        REQUIRE(from_quill.calls.size() == (available ? 1U : 0U));
        run += available ? 1 : 0;
    }
    REQUIRE(run == commands.size() - 1);

    Recorder actions;
    REQUIRE(RunCommandById("workspace.go", 3, context, actions));
    REQUIRE(RunCommandById("window.move_to_workspace", 2, context, actions));
    REQUIRE(RunCommandById("window.restore", 0, context, actions));
    REQUIRE(RunCommandById("theme.family", 2, context, actions));
    REQUIRE(RunCommandById("window.buttons", 0, context, actions));
    REQUIRE(actions.calls ==
            std::vector<std::string>{"go:3", "move:2", "snap:0", "family:2", "buttons:0"});
    REQUIRE(!RunCommandById("workspace.go", 1, context, actions));
    REQUIRE(!RunCommandById("no.such.command", 0, context, actions));
    REQUIRE(actions.calls.size() == 5);
}

TEST_CASE("quill.commands: Lock and Sleep are disabled, the confirming ones say so", "[quill]")
{
    const CommandContext context;
    Recorder actions;
    for (const Command& command : QCommands(context))
    {
        const bool asks = command.name.find("…") != std::string::npos;
        REQUIRE(command.confirms == asks);
        if (command.id == "session.sleep")
        {
            REQUIRE(!IsAvailable(command, context));
            REQUIRE(!command.unavailable_reason.empty());
            REQUIRE(!RunCommand(command, context, actions));
            REQUIRE(!CommandCandidate(command, context).disabled_reason.empty());
        }
        else
        {
            REQUIRE(IsAvailable(command, context));
            REQUIRE(CommandCandidate(command, context).disabled_reason.empty());
        }
    }
    REQUIRE(actions.calls.empty());
}

TEST_CASE("quill.results: quillResults against the prototype, every scenario and query", "[quill]")
{
    size_t queries = 0;
    for (const Scenario& scenario : TheOracle().scenarios)
    {
        const Pools pools = PoolsOf(scenario);
        for (const ExpectedQuery& query : scenario.queries)
        {
            INFO("scenario " << scenario.name << ", query '" << query.text << "'");
            ++queries;
            const std::vector<Group> groups = QuillResults(query.text, pools);
            REQUIRE(groups.size() == query.groups.size());
            for (size_t g = 0; g < groups.size(); ++g)
            {
                INFO("group " << query.groups[g].header);
                REQUIRE(groups[g].header == query.groups[g].header);
                REQUIRE(groups[g].items.size() == query.groups[g].items.size());
                for (size_t i = 0; i < groups[g].items.size(); ++i)
                {
                    const Item& item = groups[g].items[i];
                    const ExpectedItem& expected = query.groups[g].items[i];
                    INFO("item " << expected.name);
                    REQUIRE(KindName(item.kind) == expected.kind);
                    REQUIRE(item.source == expected.source);
                    if (item.kind == ItemKind::Calculation && expected.name.size() > item.name.size())
                    {
                        // The prototype answers 12 digits, we round exact fractions to six places
                        // (design 1.14): all but our last digit agree.
                        REQUIRE(expected.name.rfind(item.name.substr(0, item.name.size() - 1), 0) ==
                                0);
                    }
                    else
                    {
                        REQUIRE(item.name == expected.name);
                    }
                    if (item.kind != ItemKind::Run)
                    {
                        REQUIRE(item.description == expected.description);
                    }
                    REQUIRE(item.verb == expected.verb);
                    REQUIRE(item.alternate == expected.alternate);
                    REQUIRE(Join(item.meta) == expected.meta);
                    REQUIRE(item.enabled);
                }
            }
        }
    }
    REQUIRE(queries > 200);
}

TEST_CASE("quill.results: the settings panes are the prototype's", "[quill]")
{
    const std::vector<Candidate> panes = SettingsCandidates();
    for (const Scenario& scenario : TheOracle().scenarios)
    {
        REQUIRE(panes.size() == scenario.settings.size());
        for (size_t index = 0; index < panes.size(); ++index)
        {
            REQUIRE(panes[index].name == scenario.settings[index][0]);
            REQUIRE(panes[index].description == scenario.settings[index][1]);
            REQUIRE(panes[index].keys == scenario.settings[index][2]);
        }
    }
}

TEST_CASE("quill: a command longer than a launch note is not offered to run", "[quill]")
{
    Pools pools = PoolsOf(TheOracle().scenarios[1]);
    pools.terminal_installed = true;
    const std::vector<Group> fits = QuillResults("$" + std::string(255, 'a'), pools);
    REQUIRE(fits.size() == 1);
    REQUIRE(fits[0].items[0].enabled);
    const std::vector<Group> longer = QuillResults("$" + std::string(256, 'a'), pools);
    REQUIRE(longer.size() == 1);
    REQUIRE(!longer[0].items[0].enabled);
}

TEST_CASE("quill.results: what needs a program that is not there is shown and disabled", "[quill]")
{
    const Scenario& scenario = TheOracle().scenarios[1];
    Pools pools = PoolsOf(scenario);
    pools.terminal_installed = false;
    pools.settings_installed = false;
    pools.clipboard_available = false;

    const std::vector<Group> run = QuillResults("$ls -la", pools);
    REQUIRE(run.size() == 1);
    REQUIRE(run[0].items[0].name == "ls -la");
    REQUIRE(!run[0].items[0].enabled);
    REQUIRE(run[0].items[0].disabled_reason == "Terminal is not installed");

    const std::vector<Group> answer = QuillResults("=2+2", pools);
    REQUIRE(answer.size() == 1);
    REQUIRE(answer[0].items[0].name == "4");
    REQUIRE(!answer[0].items[0].enabled);
    REQUIRE(answer[0].items[0].disabled_reason.find("clipboard") != std::string::npos);

    const std::vector<Group> settings = QuillResults("disp", pools);
    bool found = false;
    for (const Group& group : settings)
    {
        for (const Item& item : group.items)
        {
            if (item.kind == ItemKind::Setting)
            {
                found = true;
                REQUIRE(!item.enabled);
                REQUIRE(item.disabled_reason == "Settings is not installed");
            }
        }
    }
    REQUIRE(found);

    pools.settings_installed = true;
    pools.terminal_installed = true;
    for (const Group& group : QuillResults("disp", pools))
    {
        for (const Item& item : group.items)
        {
            REQUIRE(item.enabled);
        }
    }
}

TEST_CASE("quill.results: a disabled command stays in the list with its reason", "[quill]")
{
    const CommandContext context;
    Pools pools;
    for (const Command& command : QCommands(context))
    {
        pools.commands.push_back(CommandCandidate(command, context));
    }
    const std::vector<Group> groups = QuillResults(">sleep", pools);
    REQUIRE(groups.size() == 1);
    REQUIRE(groups[0].header == "Commands");
    REQUIRE(groups[0].items[0].name == "Sleep");
    REQUIRE(!groups[0].items[0].enabled);
    REQUIRE(!groups[0].items[0].disabled_reason.empty());

    // With no text, Lock Screen is one of the quick actions, found by its id.
    const std::vector<Group> resting = QuillResults("", pools);
    REQUIRE(resting.size() == 1);
    REQUIRE(resting[0].header == "Quick actions");
    REQUIRE(resting[0].items.size() == 3);
}

TEST_CASE("quill.results: bounds of design 1.16", "[quill]")
{
    Pools pools;
    pools.terminal_installed = true;
    for (size_t index = 0; index < 600; ++index)
    {
        pools.commands.push_back({"c", "item " + std::to_string(index), "", "", ""});
        pools.windows.push_back({"w", "window " + std::to_string(index), "", "", ""});
    }
    // 4 in each group, 40 with a prefix, never more than 256 in all.
    const std::vector<Group> plain = QuillResults("item", pools);
    REQUIRE(plain.size() == 3);
    REQUIRE(plain[0].header == "Top hit");
    REQUIRE(plain[1].items.size() == 4);
    REQUIRE(plain[2].header == "Run");
    const std::vector<Group> prefixed = QuillResults(">item", pools);
    REQUIRE(prefixed.size() == 1);
    REQUIRE(prefixed[0].items.size() == 40);
    // The stable order: equal scores keep the pool's order.
    REQUIRE(prefixed[0].items[0].name == "item 0");
    REQUIRE(prefixed[0].items[39].name == "item 39");

    const std::vector<Group> resting = QuillResults("", pools);
    size_t total = 0;
    for (const Group& group : resting)
    {
        total += group.items.size();
    }
    REQUIRE(total == MaxQuillResults);

    REQUIRE(QuillResults(std::string(MaxQuillBytes + 1, 'a'), pools).empty());
    REQUIRE(!QuillResults(std::string(MaxQuillBytes, 'a'), pools).empty());
}

TEST_CASE("quill.results: the Files prefix says why it finds nothing", "[quill]")
{
    const std::vector<Group> groups = QuillResults("/notes", Pools{});
    REQUIRE(groups.size() == 1);
    REQUIRE(groups[0].header == "Files");
    REQUIRE(groups[0].items.size() == 1);
    REQUIRE(groups[0].items[0].kind == ItemKind::Note);
    REQUIRE(!groups[0].items[0].enabled);
}

TEST_CASE("quill.results: the answer's gate and its hex and binary lines", "[quill]")
{
    Pools pools;
    pools.clipboard_available = true;
    const auto answer = [&](const char* text) { return QuillResults(text, pools); };
    // A digit and an operator, or a 0x or 0b start; not a bare number or a name with a digit.
    REQUIRE(answer("12").front().header == "Run");
    REQUIRE(answer("2 apples").front().header == "Run");
    REQUIRE(answer("0xff").front().header == "Answer");
    REQUIRE(answer("0xff").front().items[0].name == "255");
    REQUIRE(answer("0xff").front().items[0].meta ==
            std::vector<std::string>{"hex 0xff", "bin 0b11111111"});
    REQUIRE(answer("1/4").front().items[0].meta.empty());
    REQUIRE(answer("-3 + 1").front().items[0].meta.empty());
    REQUIRE(answer("2 ^ 10").front().items[0].description == "2 ^ 10 =");
    // A failing sum is no answer, and a function or pi is none either (design 1.14).
    REQUIRE(answer("1/0").front().header == "Run");
    REQUIRE(answer("sqrt(4)").front().header == "Run");
    REQUIRE(answer("pi * 2").front().header == "Run");
    REQUIRE(QuillResults("=1/0", pools).empty());
    REQUIRE(QuillResults("=", pools).empty());
}
