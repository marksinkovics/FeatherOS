#ifndef FEATHEROS_USER_DESKTOP_COMPOSITOR_CURSOR_H
#define FEATHEROS_USER_DESKTOP_COMPOSITOR_CURSOR_H

#include "user/graphics/color.h"
#include "user/graphics/dirty_region.h"
#include "user/graphics/surface.h"
#include "user/ui/pointer_ids.h"

#include <stdint.h>

#include <vector>

namespace FeatherOS::Desktop
{

// The pointer as a sprite over a back buffer (D9). A frame is Restore, then whatever paints, then
// Draw: Restore puts back the pixels Draw saved, so Paint starts on a buffer without the pointer
// (I10), and Draw saves what lies under the pointer's new place and draws it. The rectangles they
// return are the whole damage of a pointer move, to present beside what was painted.
//
// The setters only say what is wanted; nothing is written until Draw.
class Cursor
{
public:
    static constexpr int32_t MaxSize = 128;

    void SetVisible(bool visible);
    // The hotspot, in target pixels; far off the screen is fine.
    void SetPosition(int32_t x, int32_t y);
    void SetShape(UI::PointerId shape);
    // A spinner's frame; the other pointers ignore it.
    void SetFrame(uint32_t frame);
    // The side of the square the pointer is drawn in, 1 to MaxSize.
    void SetSize(int32_t size);
    void SetAccent(Graphics::Color accent);

    // True when Draw would put something else on the screen than is there now.
    bool Changed() const;
    // The rectangle of the target that holds the pointer's pixels now, empty when nothing of it is
    // on the screen.
    Graphics::Rectangle Drawn() const;

    // Writes the saved pixels back and returns the rectangle they cover (empty when none). A target
    // of another size than Draw's drops them instead: it is a new buffer.
    Graphics::Rectangle Restore(Graphics::Surface* target);
    // Draws the wanted pointer, clipped to the target, and returns the rectangle it touched. Pixels
    // that Restore did not put back are put back first, and then the result is the bounding box of
    // both rectangles.
    Graphics::Rectangle Draw(Graphics::Surface* target);
    // Drops the saved pixels without writing them, for a target that is gone.
    void Forget();

private:
    struct Look
    {
        bool visible = false;
        UI::PointerId shape = UI::PointerId::Arrow;
        int32_t x = 0;
        int32_t y = 0;
        int32_t size = 24;
        Graphics::Color accent = 0xFF000000U;
        uint32_t frame = 0;
    };

    static bool Same(const Look& first, const Look& second);
    static Graphics::Rectangle Place(const Look& look);

    Look m_wanted;
    Look m_drawn;
    bool m_saved = false;
    Graphics::Rectangle m_saved_area = {0, 0, 0, 0};
    int32_t m_saved_width = 0;
    int32_t m_saved_height = 0;
    std::vector<uint32_t> m_pixels;
};

} // namespace FeatherOS::Desktop

#endif
