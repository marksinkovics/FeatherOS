#ifndef FEATHEROS_USER_DESKTOP_SHELL_FEATHER_POPOVER_H
#define FEATHEROS_USER_DESKTOP_SHELL_FEATHER_POPOVER_H

#include "user/desktop/shell/feather_lists.h"
#include "user/desktop/wire/shell_messages.h"
#include "user/ui/geometry.h"
#include "user/ui/window.h"

#include <stddef.h>
#include <stdint.h>

#include <functional>
#include <string>
#include <vector>

namespace FeatherOS::Desktop::Shell
{

constexpr int32_t FeatherWidth = 600;
constexpr int32_t FeatherHeight = 430;
constexpr int32_t FeatherSideWidth = 190;

// A row of the side column: what the old Feather menu held, with its glyph.
struct FeatherSide
{
    std::string label;
    UI::GlyphId glyph = UI::GlyphId::Shapes;
    bool separator = false;
    bool enabled = true;
    std::string reason;
};

// The Feather menu as the prototype's popover (M42 1.7, A4): a side column of actions, a search
// field, the chips and the list. One layer of `Popover`, dismissable. A press on a row closes it
// first, then the hook runs.
class FeatherPopover final
{
public:
    struct Hooks
    {
        std::function<UI::Window*(const Wire::SetLayer& placement, UI::Size size)> open;
        std::function<void(UI::Window* window)> close;
        std::function<void(size_t side)> side;
        std::function<void(const FeatherEntry& entry)> run;
        std::function<void()> closed;
        std::function<void(const std::string& line)> say;
        // Left or Right at the search field's end: the neighbouring menu of the bar.
        std::function<void(bool right)> edge;
    };

    explicit FeatherPopover(Hooks hooks);
    FeatherPopover(const FeatherPopover&) = delete;
    FeatherPopover& operator=(const FeatherPopover&) = delete;

    void SetScale(int32_t scale);
    bool Open(FeatherSource source, std::vector<FeatherSide> side, std::string user,
              int32_t anchor_left);
    void Close();
    bool IsOpen() const;

    FeatherChip Chip() const;
    // Same as a press on the chip; for tests and keys.
    void SetChip(FeatherChip chip);
    const std::vector<FeatherEntry>& Entries() const;
    size_t Selected() const;

    UI::Window* Surface() const;
    const Wire::SetLayer& Placement() const;
    UI::Size BufferSize() const;

private:
    class Frame;
    class Field;
    class Pick;

    void Build();
    void Fill();
    void Move(int delta);
    void Choose();
    void Retext();
    void Ended();
    void Mark();

    Hooks m_hooks;
    UI::Window* m_window = nullptr;
    int32_t m_scale = 1000;
    int32_t m_left = 0;
    Wire::SetLayer m_placement = {};
    UI::Size m_size = {};

    FeatherSource m_source;
    std::vector<FeatherSide> m_side;
    std::string m_user;
    FeatherChip m_chip = FeatherChip::Favorites;
    std::string m_query;
    std::vector<FeatherEntry> m_entries;
    size_t m_selected = 0;
    bool m_moved = false;

    Field* m_field = nullptr;
    UI::Widget* m_list = nullptr;
    UI::Widget* m_scroll = nullptr;
    std::vector<Pick*> m_chips;
    std::vector<Pick*> m_rows;
};

} // namespace FeatherOS::Desktop::Shell

#endif
