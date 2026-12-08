#ifndef FEATHEROS_USER_UI_MENU_BAR_MODEL_H
#define FEATHEROS_USER_UI_MENU_BAR_MODEL_H

#include "menu.h"

#include "user/desktop/wire/messages.h"

#include <stddef.h>
#include <stdint.h>

#include <string>
#include <string_view>
#include <vector>

namespace FeatherOS::UI
{

// The menus an application gives the desktop's bar (M42 1.6): titles, each with a MenuModel of
// rows, in the order they were added. It is what `Application::SetMenus` exports as a list of
// MenuItem messages and what a choice that comes back is looked up in.
//
// The export numbers the rows that can be chosen 1, 2, 3, ... in the order of the list, across
// menus; a title, a separator and a header have id 0. Text is cut to what the wire holds and its
// control characters are replaced, so a label made of a file's name is safe to give.
class MenuBarModel
{
public:
    static constexpr size_t MaxMenus = Desktop::Wire::MaxMenus;
    static constexpr size_t MaxItems = Desktop::Wire::MaxMenuItems;

    // The menu of a new title, or null past MaxMenus; valid until the next AddMenu.
    MenuModel* AddMenu(std::string_view title);

    size_t MenuCount() const;
    const std::string& Title(size_t menu) const;
    MenuModel& MenuAt(size_t menu);
    const MenuModel& MenuAt(size_t menu) const;

    // The messages for a list with this serial: for each menu its title (`menu` 0) and its rows
    // (`menu` the title's number). A list past MaxItems ends at the last row that fits. Every
    // message passes Wire::ValidMenuItem.
    std::vector<Desktop::Wire::MenuItem> Export(uint32_t serial) const;

    // Runs the action of the row an export numbered `id`; false for none, a disabled row and a
    // row without an action.
    bool Choose(uint32_t id) const;
    // The flags the export gives the row (Wire::MenuEnabled and the check bits), or false.
    bool FlagsOf(uint32_t id, uint32_t* flags) const;
    // The id of row `row` of menu `menu`: 0 when it is no chooseable row or there is none.
    uint32_t IdOf(size_t menu, size_t row) const;

private:
    struct Menu
    {
        std::string title;
        MenuModel model;
    };

    const MenuItem* Find(uint32_t id) const;

    std::vector<Menu> m_menus;
};

// The wire's number of a toolkit glyph, 0 for none (Wire::GlyphName has the name).
uint32_t WireGlyph(const MenuItem& item);

} // namespace FeatherOS::UI

#endif
