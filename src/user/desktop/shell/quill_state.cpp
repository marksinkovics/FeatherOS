#include "user/desktop/shell/quill_state.h"

#include "user/desktop/shell/bar_menus.h"
#include "user/desktop/shell/dialogs.h"
#include "user/desktop/wire/glyphs.h"
#include "user/text/foreign.h"

#include <algorithm>
#include <string.h>
#include <utility>

namespace FeatherOS::Desktop::Shell
{

namespace
{

constexpr size_t MinimumSearchBytes = 2;

UI::GlyphId GlyphOfWire(uint32_t wire)
{
    return wire != 0 && Wire::ValidGlyph(wire) ? static_cast<UI::GlyphId>(wire - 1)
                                               : UI::GlyphId::Shapes;
}

} // namespace

QuillSources BuildQuillSources(const ShellMirror& mirror, const Session::Registry& registry,
                               const CommandContext& context, bool trash_full,
                               const std::vector<std::string>& recent)
{
    QuillSources sources;
    Pools& pools = sources.pools;

    std::vector<uint32_t> ordered;
    ordered.reserve(mirror.windows.size());
    for (const auto& window : mirror.windows)
    {
        ordered.push_back(window.first);
    }
    std::stable_sort(ordered.begin(), ordered.end(), [&](uint32_t a, uint32_t b)
                     { return mirror.windows.at(a).order < mirror.windows.at(b).order; });
    for (const uint32_t id : ordered)
    {
        const auto window = mirror.windows.find(id);
        if (pools.windows.size() >= MaxQuillResults)
        {
            break;
        }
        Candidate candidate;
        candidate.id = std::to_string(window->first);
        const auto app = mirror.apps.find(window->second.app);
        std::string owner = "App";
        if (app != mirror.apps.end())
        {
            owner = AppLabel(app->second, registry);
            const std::string_view id(app->second.app_id,
                                      strnlen(app->second.app_id, sizeof(app->second.app_id)));
            if (const Session::AppEntry* entry = registry.Find(id);
                entry != nullptr && (app->second.flags & Wire::ShellAppLaunched) != 0)
            {
                candidate.glyph = GlyphOfWire(entry->glyph);
                candidate.has_color = true;
                candidate.color = entry->color;
            }
        }
        const std::string_view title(window->second.title,
                                     strnlen(window->second.title, sizeof(window->second.title)));
        std::string name = MenuText(Text::Foreign(title));
        candidate.name = name.empty() ? owner : name;
        candidate.description = owner;
        pools.windows.push_back(std::move(candidate));
    }

    for (const Session::AppEntry& entry : registry.Entries())
    {
        if ((entry.flags & Session::AppHidden) != 0 || pools.apps.size() >= MaxQuillResults)
        {
            continue;
        }
        Candidate candidate;
        candidate.id = entry.id;
        candidate.name = MenuText(Text::Foreign(entry.name));
        candidate.description = MenuText(Text::Foreign(entry.description));
        candidate.keys = entry.keywords;
        candidate.glyph = GlyphOfWire(entry.glyph);
        candidate.has_color = true;
        candidate.color = entry.color;
        pools.apps.push_back(std::move(candidate));
    }

    sources.commands = QCommands(context);
    for (const Command& command : sources.commands)
    {
        Candidate candidate = CommandCandidate(command, context);
        if (command.id == "trash.empty")
        {
            candidate.description = trash_full ? "Has items" : "Empty";
        }
        pools.commands.push_back(std::move(candidate));
    }
    pools.settings = SettingsCandidates();
    pools.recent = recent;
    pools.terminal_installed = registry.Find("terminal") != nullptr;
    pools.settings_installed = registry.Find("settings") != nullptr;
    pools.clipboard_available = false;
    return sources;
}

void QuillState::SetPools(Pools pools)
{
    m_pools = std::move(pools);
    const size_t keep = m_selected;
    Recompute();
    Select(keep);
}

const Pools& QuillState::GetPools() const
{
    return m_pools;
}

void QuillState::SetText(std::string_view text)
{
    m_text.assign(text.substr(0, MaxQuillBytes + 1));
    Recompute();
}

const std::string& QuillState::Text() const
{
    return m_text;
}

void QuillState::Recompute()
{
    m_groups = QuillResults(m_text, m_pools);
    m_flat.clear();
    for (size_t group = 0; group < m_groups.size(); ++group)
    {
        for (size_t item = 0; item < m_groups[group].items.size(); ++item)
        {
            m_flat.push_back({group, item});
        }
    }
    m_selected = 0;
}

const std::vector<Group>& QuillState::Groups() const
{
    return m_groups;
}

size_t QuillState::Count() const
{
    return m_flat.size();
}

const Item* QuillState::ItemAt(size_t flat) const
{
    return flat < m_flat.size() ? &m_groups[m_flat[flat].first].items[m_flat[flat].second]
                                : nullptr;
}

size_t QuillState::FlatIndex(size_t group, size_t item) const
{
    size_t index = 0;
    for (size_t at = 0; at < group && at < m_groups.size(); ++at)
    {
        index += m_groups[at].items.size();
    }
    return index + item;
}

size_t QuillState::Selected() const
{
    return m_selected;
}

const Item* QuillState::Current() const
{
    return ItemAt(m_selected);
}

bool QuillState::Select(size_t flat)
{
    if (m_flat.empty())
    {
        m_selected = 0;
        return false;
    }
    flat = std::min(flat, m_flat.size() - 1);
    const bool changed = flat != m_selected;
    m_selected = flat;
    return changed;
}

void QuillState::Move(int delta)
{
    if (m_flat.empty())
    {
        return;
    }
    const int64_t count = static_cast<int64_t>(m_flat.size());
    const int64_t next = (static_cast<int64_t>(m_selected) + delta) % count;
    m_selected = static_cast<size_t>(next < 0 ? next + count : next);
}

std::string QuillState::Completion() const
{
    const Item* item = Current();
    if (item == nullptr)
    {
        return {};
    }
    switch (item->kind)
    {
    case ItemKind::Window:
    case ItemKind::App:
    case ItemKind::Command:
    case ItemKind::Setting:
        return item->name;
    default:
        return {};
    }
}

QuillState::Escape QuillState::PressEscape()
{
    if (m_text.empty())
    {
        return Escape::Close;
    }
    SetText({});
    return Escape::Cleared;
}

std::string QuillState::EmptyMessage() const
{
    size_t start = 0;
    size_t end = m_text.size();
    while (start < end && m_text[start] == ' ')
    {
        ++start;
    }
    while (end > start && m_text[end - 1] == ' ')
    {
        --end;
    }
    return end - start >= MinimumSearchBytes ? "No result" : "Keep typing";
}

std::string QuillState::Verb() const
{
    const Item* item = Current();
    return item != nullptr && !item->verb.empty() ? item->verb : "Open";
}

std::string QuillState::Alternate() const
{
    const Item* item = Current();
    return item != nullptr ? item->alternate : std::string();
}

} // namespace FeatherOS::Desktop::Shell
