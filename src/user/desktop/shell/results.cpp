#include "user/desktop/shell/results.h"

#include "user/calculator.h"
#include "user/desktop/shell/score.h"

#include <algorithm>
#include <utility>

namespace FeatherOS::Desktop::Shell
{

namespace
{

struct Pane
{
    std::string_view id;
    std::string_view name;
    std::string_view group;
};

// The prototype's SET, which M44's Settings program takes over.
constexpr Pane Panes[] = {
    {"appearance", "Appearance", "Personal"},
    {"desktop", "Desktop", "Personal"},
    {"dockset", "Dock", "Personal"},
    {"menubar", "Menu Bar", "Personal"},
    {"workspaces", "Workspaces", "Personal"},
    {"notify", "Notifications", "Personal"},
    {"display", "Display", "Hardware"},
    {"keyboard", "Keyboard", "Hardware"},
    {"mouse", "Mouse", "Hardware"},
    {"sound", "Sound", "Hardware"},
    {"power", "Power", "Hardware"},
    {"disks", "Disks", "Hardware"},
    {"network", "Network", "Network"},
    {"sharing", "Sharing", "Network"},
    {"users", "Users", "System"},
    {"datetime", "Date & Time", "System"},
    {"services", "Services", "System"},
    {"about", "About", "System"},
};

constexpr std::string_view QuickIds[] = {"desktop.show", "panels.customize", "session.lock"};

enum class Prefix : uint8_t
{
    None,
    Commands,
    Calculate,
    Run,
    Files,
    Windows,
};

Prefix PrefixOf(char character)
{
    switch (character)
    {
    case '>':
        return Prefix::Commands;
    case '=':
        return Prefix::Calculate;
    case '$':
        return Prefix::Run;
    case '/':
        return Prefix::Files;
    case '@':
        return Prefix::Windows;
    default:
        return Prefix::None;
    }
}

bool IsSpace(char character)
{
    return character == ' ' || (character >= '\t' && character <= '\r');
}

std::string_view Trim(std::string_view text)
{
    while (!text.empty() && IsSpace(text.front()))
    {
        text.remove_prefix(1);
    }
    while (!text.empty() && IsSpace(text.back()))
    {
        text.remove_suffix(1);
    }
    return text;
}

int Rank(std::string_view query, const Candidate& candidate)
{
    if (query.empty())
    {
        return 1;
    }
    return std::max({QScore(query, candidate.name), QScore(query, candidate.keys) - 5,
                     QScore(query, candidate.description) - 15});
}

Item MakeItem(ItemKind kind, size_t index, const Candidate& candidate, const Pools& pools)
{
    Item item;
    item.kind = kind;
    item.source = static_cast<int32_t>(index);
    item.name = candidate.name;
    item.description = candidate.description;
    item.disabled_reason = candidate.disabled_reason;
    item.glyph = candidate.glyph;
    item.has_color = candidate.has_color;
    item.color = candidate.color;
    switch (kind)
    {
    case ItemKind::Window:
        item.verb = "Switch to Window";
        item.alternate = "Close Window";
        break;
    case ItemKind::App:
        item.verb = "Open";
        break;
    case ItemKind::Setting:
        item.verb = "Open Setting";
        if (!pools.settings_installed)
        {
            item.disabled_reason = "Settings is not installed";
        }
        break;
    default:
        item.verb = "Run";
        break;
    }
    item.enabled = item.disabled_reason.empty();
    return item;
}

bool HasDigit(std::string_view text)
{
    return std::any_of(text.begin(), text.end(), [](char c) { return c >= '0' && c <= '9'; });
}

bool HasOperator(std::string_view text)
{
    return text.find_first_of("-+*/%^(") != std::string_view::npos;
}

bool StartsWithRadix(std::string_view text)
{
    return text.size() >= 2 && text[0] == '0' &&
           ((text[1] | 0x20) == 'x' || (text[1] | 0x20) == 'b');
}

bool Answer(std::string_view query, const Pools& pools, Item* item)
{
    const std::string expression(query);
    const User::Calculation calculation = User::Calculate(expression.c_str());
    if (calculation.error != User::CalculationError::None)
    {
        return false;
    }
    char text[User::FormattedRationalLength];
    User::FormatRational(calculation.value, text);
    item->kind = ItemKind::Calculation;
    item->glyph = UI::GlyphId::Calc;
    item->name = text;
    item->description = expression + " =";
    item->verb = "Copy Result";
    char based[User::FormattedBaseLength];
    if (User::FormatBase(calculation.value, 16, based))
    {
        item->meta.push_back(std::string("hex ") + based);
        User::FormatBase(calculation.value, 2, based);
        item->meta.push_back(std::string("bin ") + based);
    }
    if (!pools.clipboard_available)
    {
        item->enabled = false;
        item->disabled_reason = "The clipboard is not available yet";
    }
    return true;
}

Item RunItem(std::string_view query, const Pools& pools)
{
    Item item;
    item.kind = ItemKind::Run;
    item.glyph = UI::GlyphId::Term;
    item.name = std::string(query);
    item.description = "Run in Terminal";
    item.verb = "Run in Terminal";
    if (!pools.terminal_installed)
    {
        item.enabled = false;
        item.disabled_reason = "Terminal is not installed";
    }
    return item;
}

struct Ranked
{
    size_t index;
    int score;
};

struct RankedPool
{
    std::string_view header;
    ItemKind kind;
    const std::vector<Candidate>* pool;
    std::vector<Ranked> items;
};

RankedPool RankPool(std::string_view header, ItemKind kind, const std::vector<Candidate>& pool,
                    std::string_view query)
{
    RankedPool ranked{header, kind, &pool, {}};
    for (size_t index = 0; index < pool.size(); ++index)
    {
        const int score = Rank(query, pool[index]);
        if (score > 0)
        {
            ranked.items.push_back({index, score});
        }
    }
    std::stable_sort(ranked.items.begin(), ranked.items.end(),
                     [](const Ranked& left, const Ranked& right)
                     { return left.score > right.score; });
    return ranked;
}

void AddGroup(std::vector<Group>* groups, std::string_view header, std::vector<Item> items)
{
    if (!items.empty())
    {
        groups->push_back({std::string(header), std::move(items)});
    }
}

std::vector<Group> RestingResults(const Pools& pools)
{
    std::vector<Group> groups;
    std::vector<Item> running;
    running.reserve(pools.windows.size());
    for (size_t index = 0; index < pools.windows.size(); ++index)
    {
        running.push_back(MakeItem(ItemKind::Window, index, pools.windows[index], pools));
    }
    AddGroup(&groups, "Running", std::move(running));

    std::vector<Item> suggested;
    size_t taken = 0;
    for (const std::string& id : pools.recent)
    {
        const bool open = std::any_of(pools.windows.begin(), pools.windows.end(),
                                      [&](const Candidate& window) { return window.id == id; });
        if (open)
        {
            continue;
        }
        if (taken++ == QuillSuggested)
        {
            break;
        }
        for (size_t index = 0; index < pools.apps.size(); ++index)
        {
            if (pools.apps[index].id == id)
            {
                suggested.push_back(MakeItem(ItemKind::App, index, pools.apps[index], pools));
                break;
            }
        }
    }
    AddGroup(&groups, "Suggested", std::move(suggested));

    std::vector<Item> quick;
    for (size_t index = 0; index < pools.commands.size(); ++index)
    {
        const std::string_view id = pools.commands[index].id;
        if (std::find(std::begin(QuickIds), std::end(QuickIds), id) != std::end(QuickIds))
        {
            quick.push_back(MakeItem(ItemKind::Command, index, pools.commands[index], pools));
        }
    }
    AddGroup(&groups, "Quick actions", std::move(quick));
    return groups;
}

void Cap(std::vector<Group>* groups)
{
    size_t left = MaxQuillResults;
    for (Group& group : *groups)
    {
        if (group.items.size() > left)
        {
            group.items.resize(left);
        }
        left -= group.items.size();
    }
    std::erase_if(*groups, [](const Group& group) { return group.items.empty(); });
}

} // namespace

std::vector<Candidate> SettingsCandidates()
{
    std::vector<Candidate> list;
    for (const Pane& pane : Panes)
    {
        Candidate candidate;
        candidate.id = std::string(pane.id);
        candidate.name = std::string(pane.name);
        candidate.description = "Settings · " + std::string(pane.group);
        candidate.keys = "settings preferences " + std::string(pane.group);
        candidate.glyph = UI::GlyphId::Sliders;
        list.push_back(std::move(candidate));
    }
    return list;
}

Candidate CommandCandidate(const Command& command, const CommandContext& context)
{
    Candidate candidate;
    candidate.id = std::string(command.id);
    candidate.name = command.name;
    candidate.description = command.description;
    candidate.keys = command.keys;
    candidate.glyph = command.glyph;
    if (!IsAvailable(command, context))
    {
        candidate.disabled_reason = std::string(command.unavailable_reason);
        if (candidate.disabled_reason.empty())
        {
            candidate.disabled_reason = "Not available";
        }
    }
    return candidate;
}

std::vector<Group> QuillResults(std::string_view text, const Pools& pools)
{
    std::vector<Group> groups;
    if (text.size() > MaxQuillBytes)
    {
        return groups;
    }
    text = Trim(text);
    if (text.empty())
    {
        groups = RestingResults(pools);
        Cap(&groups);
        return groups;
    }
    const Prefix prefix = PrefixOf(text[0]);
    const std::string_view query = Trim(prefix == Prefix::None ? text : text.substr(1));

    if (prefix == Prefix::Calculate)
    {
        Item answer;
        if (!query.empty() && Answer(query, pools, &answer))
        {
            AddGroup(&groups, "Answer", {std::move(answer)});
        }
        return groups;
    }
    if (prefix == Prefix::Run)
    {
        if (!query.empty())
        {
            AddGroup(&groups, "Run", {RunItem(query, pools)});
        }
        return groups;
    }
    if (prefix == Prefix::Files)
    {
        Item note;
        note.glyph = UI::GlyphId::Info;
        note.name = "Files are not searched yet";
        note.description = "Searching files comes with the Files app";
        note.enabled = false;
        note.disabled_reason = note.description;
        AddGroup(&groups, "Files", {std::move(note)});
        return groups;
    }

    std::vector<RankedPool> ranked;
    if (prefix == Prefix::Commands)
    {
        ranked.push_back(RankPool("Commands", ItemKind::Command, pools.commands, query));
    }
    else if (prefix == Prefix::Windows)
    {
        ranked.push_back(RankPool("Windows", ItemKind::Window, pools.windows, query));
    }
    else
    {
        ranked.push_back(RankPool("Windows", ItemKind::Window, pools.windows, query));
        ranked.push_back(RankPool("Apps", ItemKind::App, pools.apps, query));
        ranked.push_back(RankPool("Commands", ItemKind::Command, pools.commands, query));
        ranked.push_back(RankPool("Settings", ItemKind::Setting, pools.settings, query));
    }

    const RankedPool* best_pool = nullptr;
    size_t best_position = 0;
    if (prefix == Prefix::None)
    {
        int best_score = 0;
        for (const RankedPool& pool : ranked)
        {
            for (size_t position = 0; position < pool.items.size(); ++position)
            {
                if (pool.items[position].score > best_score)
                {
                    best_score = pool.items[position].score;
                    best_pool = &pool;
                    best_position = position;
                }
            }
        }
        Item answer;
        if (HasDigit(query) && (HasOperator(query) || StartsWithRadix(query)) &&
            Answer(query, pools, &answer))
        {
            AddGroup(&groups, "Answer", {std::move(answer)});
        }
        if (best_pool != nullptr)
        {
            const Ranked& best = best_pool->items[best_position];
            AddGroup(
                &groups, "Top hit",
                {MakeItem(best_pool->kind, best.index, (*best_pool->pool)[best.index], pools)});
        }
    }

    const size_t limit = prefix == Prefix::None ? QuillGroupItems : QuillPrefixItems;
    for (const RankedPool& pool : ranked)
    {
        std::vector<Item> items;
        for (size_t position = 0; position < pool.items.size() && items.size() < limit; ++position)
        {
            if (&pool == best_pool && position == best_position)
            {
                continue;
            }
            const size_t index = pool.items[position].index;
            items.push_back(MakeItem(pool.kind, index, (*pool.pool)[index], pools));
        }
        AddGroup(&groups, pool.header, std::move(items));
    }
    if (prefix == Prefix::None)
    {
        AddGroup(&groups, "Run", {RunItem(query, pools)});
    }
    Cap(&groups);
    return groups;
}

} // namespace FeatherOS::Desktop::Shell
