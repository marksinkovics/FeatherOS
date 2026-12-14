#include "user/desktop/shell/feather_lists.h"

#include "user/desktop/shell/bar_menus.h"
#include "user/desktop/shell/feather_model.h"
#include "user/desktop/wire/glyphs.h"

#include <algorithm>

namespace FeatherOS::Desktop::Shell
{

namespace
{

UI::GlyphId GlyphOfWire(uint32_t wire)
{
    return wire != 0 && Wire::ValidGlyph(wire) ? static_cast<UI::GlyphId>(wire - 1)
                                               : UI::GlyphId::Shapes;
}

std::string Fold(std::string_view text)
{
    std::string folded(text);
    for (char& letter : folded)
    {
        if (letter >= 'A' && letter <= 'Z')
        {
            letter = static_cast<char>(letter - 'A' + 'a');
        }
    }
    return folded;
}

FeatherEntry AppEntryOf(const Session::AppEntry& entry)
{
    FeatherEntry row;
    row.id = entry.id;
    row.name = MenuText(Text::Foreign(entry.name));
    row.description = MenuText(Text::Foreign(entry.description));
    row.glyph = GlyphOfWire(entry.glyph);
    row.has_color = true;
    row.color = entry.color;
    return row;
}

FeatherEntry PaneOf(const Candidate& pane, bool installed)
{
    FeatherEntry row;
    row.pane = true;
    row.id = pane.id;
    row.name = pane.name;
    row.description = pane.description;
    row.glyph = pane.glyph;
    row.has_color = pane.has_color;
    row.color = pane.color;
    row.enabled = installed;
    if (!installed)
    {
        row.disabled_reason = std::string(FeatherNeedsSettings);
    }
    return row;
}

bool Shown(const Session::AppEntry& entry)
{
    return (entry.flags & Session::AppHidden) == 0;
}

} // namespace

const char* FeatherChipName(FeatherChip chip)
{
    switch (chip)
    {
    case FeatherChip::Favorites:
        return "Favorites";
    case FeatherChip::Recent:
        return "Recent";
    case FeatherChip::All:
        return "All";
    case FeatherChip::Accessories:
        return "Accessories";
    case FeatherChip::Games:
        return "Games";
    case FeatherChip::System:
        return "System";
    case FeatherChip::Settings:
        return "Settings";
    }
    return "";
}

std::vector<FeatherEntry> FeatherList(const FeatherSource& source, FeatherChip chip,
                                      std::string_view query)
{
    std::vector<FeatherEntry> apps;
    std::vector<const Session::AppEntry*> entries;
    if (source.registry != nullptr)
    {
        for (const Session::AppEntry& entry : source.registry->Entries())
        {
            if (Shown(entry))
            {
                entries.push_back(&entry);
            }
        }
    }
    std::vector<FeatherEntry> panes;
    panes.reserve(source.panes.size());
    for (const Candidate& pane : source.panes)
    {
        panes.push_back(PaneOf(pane, source.settings_installed));
    }

    const std::string needle = Fold(query);
    const auto trimmed = needle.find_first_not_of(' ');
    if (trimmed != std::string::npos)
    {
        const std::string text = needle.substr(trimmed, needle.find_last_not_of(' ') - trimmed + 1);
        std::vector<std::pair<size_t, FeatherEntry>> found;
        const auto consider = [&](FeatherEntry row)
        {
            const std::string name = Fold(row.name);
            if (Fold(row.name + " " + row.description).find(text) != std::string::npos)
            {
                found.emplace_back(name.find(text), std::move(row));
            }
        };
        for (const Session::AppEntry* entry : entries)
        {
            consider(AppEntryOf(*entry));
        }
        for (FeatherEntry& pane : panes)
        {
            consider(std::move(pane));
        }
        std::stable_sort(found.begin(), found.end(), [](const auto& left, const auto& right)
                         { return left.first < right.first; });
        std::vector<FeatherEntry> list;
        list.reserve(found.size());
        for (auto& item : found)
        {
            list.push_back(std::move(item.second));
        }
        return list;
    }

    const auto by_id = [&](const std::vector<std::string>& ids)
    {
        std::vector<FeatherEntry> list;
        for (const std::string& id : ids)
        {
            for (const Session::AppEntry* entry : entries)
            {
                if (entry->id == id)
                {
                    list.push_back(AppEntryOf(*entry));
                    break;
                }
            }
        }
        return list;
    };
    switch (chip)
    {
    case FeatherChip::Favorites:
        return by_id(source.favorites);
    case FeatherChip::Recent:
        return by_id(source.recent);
    case FeatherChip::Settings:
        return panes;
    default:
        break;
    }
    for (const Session::AppEntry* entry : entries)
    {
        const bool wanted =
            chip == FeatherChip::All ||
            (chip == FeatherChip::Accessories &&
             entry->category == Session::Category::Accessories) ||
            (chip == FeatherChip::Games && entry->category == Session::Category::Games) ||
            (chip == FeatherChip::System && entry->category == Session::Category::System);
        if (wanted)
        {
            apps.push_back(AppEntryOf(*entry));
        }
    }
    std::stable_sort(apps.begin(), apps.end(),
                     [](const FeatherEntry& left, const FeatherEntry& right)
                     { return Fold(left.name) < Fold(right.name); });
    return apps;
}

const std::vector<std::string>& DefaultFavorites()
{
    static const std::vector<std::string> ids = {"files", "terminal", "settings", "tasks", "notes"};
    return ids;
}

std::vector<std::string> ReadIdList(const Settings& settings, std::string_view key,
                                    const std::vector<std::string>& fallback, size_t limit)
{
    for (const auto& [name, value] : settings.others)
    {
        if (name != key)
        {
            continue;
        }
        std::vector<std::string> ids;
        size_t start = 0;
        while (start <= value.size() && ids.size() < limit)
        {
            size_t end = value.find(',', start);
            if (end == std::string::npos)
            {
                end = value.size();
            }
            const std::string id = value.substr(start, end - start);
            if (Session::ValidAppId(id) && std::find(ids.begin(), ids.end(), id) == ids.end())
            {
                ids.push_back(id);
            }
            start = end + 1;
        }
        return ids;
    }
    return fallback;
}

void WriteIdList(Settings* settings, std::string_view key, const std::vector<std::string>& ids)
{
    std::string value;
    for (const std::string& id : ids)
    {
        value += value.empty() ? "" : ",";
        value += id;
    }
    for (auto& [name, text] : settings->others)
    {
        if (name == key)
        {
            text = value;
            return;
        }
    }
    settings->others.emplace_back(std::string(key), value);
}

bool PushRecent(std::vector<std::string>* list, std::string_view id, size_t limit)
{
    if (!list->empty() && list->front() == id)
    {
        return false;
    }
    const std::string name(id);
    list->erase(std::remove(list->begin(), list->end(), name), list->end());
    list->insert(list->begin(), name);
    if (list->size() > limit)
    {
        list->resize(limit);
    }
    return true;
}

} // namespace FeatherOS::Desktop::Shell
