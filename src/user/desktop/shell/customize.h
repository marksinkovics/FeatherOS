#ifndef FEATHEROS_USER_DESKTOP_SHELL_CUSTOMIZE_H
#define FEATHEROS_USER_DESKTOP_SHELL_CUSTOMIZE_H

#include "user/desktop/shell/bar_model.h"
#include "user/desktop/wire/shell_messages.h"
#include "user/graphics/canvas.h"
#include "user/ui/geometry.h"
#include "user/ui/window.h"

#include <stddef.h>
#include <stdint.h>

#include <functional>
#include <string>
#include <vector>

namespace FeatherOS::Desktop::Shell
{

// Customize mode (M42 1.13, A8b): the dashed `accent` outline and the round × that the bar's
// status items and the dock's pinned items wear. `unit` is one device pixel at the scale.
void DrawEditOutline(Graphics::Canvas& canvas, const UI::Rectangle& rect, int32_t unit,
                     Graphics::Color color);
void DrawEditCross(Graphics::Canvas& canvas, const UI::Rectangle& rect, Graphics::Color fill,
                   Graphics::Color mark);

// A drag counts once the pointer moved this far, in design pixels.
constexpr int32_t EditDragSlop = 4;
constexpr int32_t EditBarCross = 10;
constexpr int32_t EditDockCross = 14;
constexpr int32_t EditBarTop = 38;
constexpr size_t EditMaxApps = 6;

struct EditApp
{
    std::string id;
    std::string name;
};

// The edit bar: a layer of `Popover` under the menu bar, not dismissable, that lists what can be
// added and has Done. Escape in it is Done.
class EditBar final
{
public:
    struct Hooks
    {
        std::function<UI::Window*(const Wire::SetLayer& placement, UI::Size size)> open;
        std::function<bool(UI::Window* window, const Wire::SetLayer& placement, UI::Size size)>
            resize;
        std::function<void(UI::Window* window)> close;
        std::function<void()> done;
        std::function<void(BarItemKind kind)> add_status;
        std::function<void(const std::string& id)> add_app;
    };

    explicit EditBar(Hooks hooks);
    EditBar(const EditBar&) = delete;
    EditBar& operator=(const EditBar&) = delete;

    void SetScale(int32_t scale);
    bool Open(int32_t output_width, const std::vector<BarItemKind>& status,
              const std::vector<EditApp>& apps);
    void Refresh(const std::vector<BarItemKind>& status, const std::vector<EditApp>& apps);
    void Close();
    bool IsOpen() const;
    UI::Window* Surface() const;
    UI::Size BufferSize() const;

private:
    void Build(const std::vector<BarItemKind>& status, const std::vector<EditApp>& apps,
               bool fresh);

    Hooks m_hooks;
    int32_t m_scale = 1000;
    int32_t m_output_width = 0;
    UI::Window* m_window = nullptr;
    UI::Size m_size{0, 0};
};

const char* BarStatusLabel(BarItemKind kind);

} // namespace FeatherOS::Desktop::Shell

#endif
