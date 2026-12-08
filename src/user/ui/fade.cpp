#include "fade.h"

#include <algorithm>

namespace FeatherOS::UI
{

bool Faded(const Widget& widget)
{
    for (const Widget* node = &widget; node != nullptr; node = node->Parent())
    {
        if (!node->Enabled())
        {
            return true;
        }
    }
    return false;
}

void PaintFaded(Graphics::Canvas& canvas, const Rectangle& extent, uint8_t opacity,
                const std::function<void(Graphics::Canvas&)>& paint)
{
    if (opacity == 255)
    {
        // Without room to save, the picture is painted unclipped rather than leave the clip cut.
        const bool saved = canvas.Save();
        if (saved)
        {
            canvas.ClipTo(extent);
        }
        paint(canvas);
        if (saved)
        {
            canvas.Restore();
        }
        return;
    }
    if (opacity == 0)
    {
        return;
    }
    const Rectangle clip = canvas.Clip();
    const int64_t origin_x = canvas.OriginX();
    const int64_t origin_y = canvas.OriginY();
    const int64_t left = std::max<int64_t>(extent.x, clip.x - origin_x);
    const int64_t top = std::max<int64_t>(extent.y, clip.y - origin_y);
    const int64_t right = std::min<int64_t>(static_cast<int64_t>(extent.x) + extent.width,
                                            static_cast<int64_t>(clip.x) + clip.width - origin_x);
    const int64_t bottom = std::min<int64_t>(static_cast<int64_t>(extent.y) + extent.height,
                                             static_cast<int64_t>(clip.y) + clip.height - origin_y);
    if (left >= right || top >= bottom)
    {
        return;
    }
    Graphics::Surface layer(static_cast<int32_t>(right - left), static_cast<int32_t>(bottom - top),
                            Graphics::PixelFormat::PremultipliedArgb);
    if (!layer.Valid())
    {
        return;
    }
    layer.Fill(0);
    Graphics::Canvas scratch(layer);
    scratch.Translate(static_cast<int32_t>(-left), static_cast<int32_t>(-top));
    paint(scratch);
    canvas.DrawSurfaceFaded(layer, static_cast<int32_t>(left), static_cast<int32_t>(top), opacity);
}

} // namespace FeatherOS::UI
