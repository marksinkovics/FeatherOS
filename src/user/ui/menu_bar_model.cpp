#include "menu_bar_model.h"

#include "glyph_ids.h"

namespace FeatherOS::UI
{

namespace
{

namespace Wire = Desktop::Wire;

// A tab or newline in a label would end it early or add a line to a row that has one.
std::string Flat(std::string_view text)
{
    std::string result(text);
    for (char& byte : result)
    {
        if (byte == '\t' || byte == '\n' || byte == '\r')
        {
            byte = ' ';
        }
    }
    return result;
}

} // namespace

uint32_t WireGlyph(const MenuItem& item)
{
    // The wire numbers are the toolkit's order plus one, as it was when they were fixed.
    return item.glyph.has_value() ? static_cast<uint32_t>(*item.glyph) + 1 : 0;
}

MenuModel* MenuBarModel::AddMenu(std::string_view title)
{
    if (m_menus.size() >= MaxMenus)
    {
        return nullptr;
    }
    m_menus.push_back({std::string(title), {}});
    return &m_menus.back().model;
}

size_t MenuBarModel::MenuCount() const
{
    return m_menus.size();
}

const std::string& MenuBarModel::Title(size_t menu) const
{
    return m_menus.at(menu).title;
}

MenuModel& MenuBarModel::MenuAt(size_t menu)
{
    return m_menus.at(menu).model;
}

const MenuModel& MenuBarModel::MenuAt(size_t menu) const
{
    return m_menus.at(menu).model;
}

std::vector<Wire::MenuItem> MenuBarModel::Export(uint32_t serial) const
{
    std::vector<Wire::MenuItem> items;
    uint32_t id = 0;
    for (size_t menu = 0; menu < m_menus.size(); ++menu)
    {
        const MenuModel& model = m_menus[menu].model;
        // A title that cannot show its first row is left out whole.
        if (items.size() + 2 > MaxItems)
        {
            break;
        }
        const auto make = [&](uint32_t owner, uint32_t kind, uint32_t flags, uint32_t row_id,
                              uint32_t glyph, const std::string& text)
        {
            Wire::MenuItem item = {};
            item.serial = serial;
            item.index = static_cast<uint32_t>(items.size());
            item.menu = owner;
            item.kind = kind;
            item.flags = flags;
            item.id = row_id;
            item.glyph = glyph;
            Wire::CopyString(item.text, Wire::MenuTextLength, text.c_str());
            Wire::CleanMenuItem(&item);
            return item;
        };
        items.push_back(
            make(0, Wire::MenuKindItem, Wire::MenuEnabled, 0, 0, Flat(m_menus[menu].title)));
        for (size_t row = 0; row < model.Count() && items.size() < MaxItems; ++row)
        {
            const MenuItem& source = model.At(row);
            const auto owner = static_cast<uint32_t>(menu + 1);
            if (source.kind == MenuItem::Kind::Separator)
            {
                items.push_back(make(owner, Wire::MenuKindSeparator, 0, 0, 0, ""));
                continue;
            }
            if (source.kind == MenuItem::Kind::Header)
            {
                items.push_back(make(owner, Wire::MenuKindHeader, 0, 0, 0, Flat(source.text)));
                continue;
            }
            // The bar has no child menus yet: a row with one cannot be chosen.
            uint32_t flags = source.enabled && !source.submenu ? Wire::MenuEnabled : 0;
            if (source.check)
            {
                flags |= Wire::MenuCheck | (source.checked ? Wire::MenuChecked : 0);
            }
            std::string text = Flat(source.text);
            if (!source.shortcut.empty())
            {
                text += '\t' + Flat(source.shortcut);
            }
            items.push_back(make(owner, Wire::MenuKindItem, flags, ++id, WireGlyph(source), text));
        }
    }
    return items;
}

const MenuItem* MenuBarModel::Find(uint32_t id) const
{
    uint32_t number = 0;
    for (const Menu& menu : m_menus)
    {
        for (size_t row = 0; row < menu.model.Count(); ++row)
        {
            const MenuItem& item = menu.model.At(row);
            if (item.kind == MenuItem::Kind::Item && ++number == id)
            {
                return &item;
            }
        }
    }
    return nullptr;
}

bool MenuBarModel::Choose(uint32_t id) const
{
    const MenuItem* item = Find(id);
    if (item == nullptr || !item->enabled || !item->action)
    {
        return false;
    }
    // The action may replace the application's menus; this model stays as it was.
    const std::function<void()> action = item->action;
    action();
    return true;
}

bool MenuBarModel::FlagsOf(uint32_t id, uint32_t* flags) const
{
    const MenuItem* item = Find(id);
    if (item == nullptr)
    {
        return false;
    }
    *flags = (item->enabled && !item->submenu ? Wire::MenuEnabled : 0) |
             (item->check ? Wire::MenuCheck | (item->checked ? Wire::MenuChecked : 0) : 0);
    return true;
}

uint32_t MenuBarModel::IdOf(size_t menu, size_t row) const
{
    uint32_t id = 0;
    for (size_t at = 0; at < m_menus.size(); ++at)
    {
        const MenuModel& model = m_menus[at].model;
        for (size_t index = 0; index < model.Count(); ++index)
        {
            if (model.At(index).kind == MenuItem::Kind::Item)
            {
                ++id;
            }
            if (at == menu && index == row)
            {
                return model.At(index).kind == MenuItem::Kind::Item ? id : 0;
            }
        }
    }
    return 0;
}

} // namespace FeatherOS::UI
