#ifndef FEATHEROS_USER_DESKTOP_COMPOSITOR_DRAG_IMAGE_H
#define FEATHEROS_USER_DESKTOP_COMPOSITOR_DRAG_IMAGE_H

#include "user/desktop/scene/scene.h"
#include "user/text/layout.h"
#include "user/ui/tokens.h"

#include <stdint.h>

#include <string>
#include <string_view>

// What is under the pointer during a drag (docs/design/drag-and-drop.md section 2): the kind's
// glyph, the first item's name or the first line, and how many more there are.
namespace FeatherOS::Desktop
{

constexpr size_t MaxDragLabelClusters = 24;

struct DragLook
{
    bool files = false;
    // Another program's bytes, already cut to MaxDragLabelClusters.
    std::string label;
    uint32_t more = 0;
    int32_t scale = 1000;
    UI::Theme theme = UI::BaseTheme(UI::ThemeId::Dusk);
};

// `content` is a drag's: a file list, or text.
DragLook MakeDragLook(std::string_view content, bool files, int32_t scale, const UI::Theme& theme);

class DragPainter : public NodePainter
{
public:
    void Paint(Graphics::Canvas& canvas) const override;

private:
    friend class DragImage;
    DragLook m_look;
    Text::Layout m_name;
};

// Holds the painter the scene borrows.
class DragImage
{
public:
    DragImage() = default;
    DragImage(const DragImage&) = delete;
    DragImage& operator=(const DragImage&) = delete;

    void Set(Scene& scene, NodeId node, const DragLook& look);
    // Beside the pointer at (x, y).
    void Move(Scene& scene, NodeId node, int32_t x, int32_t y) const;

private:
    DragPainter m_painter;
};

} // namespace FeatherOS::Desktop

#endif
