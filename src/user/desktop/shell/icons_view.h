#ifndef FEATHEROS_USER_DESKTOP_SHELL_ICONS_VIEW_H
#define FEATHEROS_USER_DESKTOP_SHELL_ICONS_VIEW_H

#include "user/desktop/session/registry.h"
#include "user/desktop/wire/messages.h"
#include "user/ui/menu.h"
#include "user/ui/widget.h"

#include <stddef.h>
#include <stdint.h>

#include <functional>
#include <string>
#include <vector>

namespace FeatherOS::Desktop::Shell
{

// The desk's icons and its root menu (M42 1.13): one layer of kind Desktop at the right edge.
constexpr int32_t DeskIconsMargin = 14;
constexpr int32_t DeskIconsTop = 40;
constexpr int32_t DeskIconsWidth = 76;
constexpr int32_t DeskIconsPitch = 84;
constexpr int32_t DeskIconSize = 48;
// Below this width (design pixels) the desk shows no icons.
constexpr int32_t DeskIconsMinWidth = 720;

enum class DeskIcon : uint8_t
{
    Home,
    System,
    Trash,
};
constexpr size_t DeskIconCount = 3;

const char* DeskIconName(DeskIcon icon);
bool DeskIconsFit(int32_t output_width, int32_t scale);

enum class RootAction : uint8_t
{
    Terminal,
    Files,
    Settings,
    Tasks,
    ShowDesktop,
    LogOut,
};

struct RootRow
{
    bool separator = false;
    RootAction action = RootAction::Terminal;
    std::string label;
    bool enabled = true;
};

// The apps' rows are enabled when the registry has the app.
std::vector<RootRow> RootMenuRows(const Session::Registry& registry);
UI::MenuModel MakeRootMenu(const std::vector<RootRow>& rows,
                           const std::function<void(RootAction action)>& choose);

class DeskIconTile;

class DeskIconsView final : public UI::Widget
{
public:
    struct Callbacks
    {
        std::function<void(DeskIcon icon)> open;
    };

    explicit DeskIconsView(Callbacks callbacks);
    ~DeskIconsView() override;

    static Wire::SetLayer Placement(int32_t scale);
    static UI::Size BufferSize(int32_t scale);
    // An icon's slot in the buffer.
    static UI::Rectangle IconRect(DeskIcon icon, int32_t scale);

    void SetTrashFull(bool full);
    bool TrashFull() const
    {
        return m_trash_full;
    }
    void Arrange(const UI::Rectangle& bounds) override;

private:
    friend class DeskIconTile;

    Callbacks m_callbacks;
    bool m_trash_full = false;
    DeskIconTile* m_tiles[DeskIconCount] = {};
};

} // namespace FeatherOS::Desktop::Shell

#endif
