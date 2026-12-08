#include "user/desktop/compositor/cursor.h"

#include "user/graphics/canvas.h"
#include "user/ui/art.h"

namespace FeatherOS::Desktop
{

namespace
{

using Graphics::Rectangle;

constexpr int32_t PositionLimit = 1 << 20;

int32_t ClampPosition(int32_t value)
{
    return value < -PositionLimit ? -PositionLimit
                                  : (value > PositionLimit ? PositionLimit : value);
}

bool Empty(const Rectangle& rectangle)
{
    return rectangle.width <= 0 || rectangle.height <= 0;
}

Rectangle Intersect(const Rectangle& first, const Rectangle& second)
{
    const int32_t left = first.x > second.x ? first.x : second.x;
    const int32_t top = first.y > second.y ? first.y : second.y;
    const int32_t right = first.x + first.width < second.x + second.width ? first.x + first.width
                                                                          : second.x + second.width;
    const int32_t bottom = first.y + first.height < second.y + second.height
                               ? first.y + first.height
                               : second.y + second.height;
    if (right <= left || bottom <= top)
    {
        return {0, 0, 0, 0};
    }
    return {left, top, right - left, bottom - top};
}

Rectangle Union(const Rectangle& first, const Rectangle& second)
{
    if (Empty(first))
    {
        return second;
    }
    if (Empty(second))
    {
        return first;
    }
    const int32_t left = first.x < second.x ? first.x : second.x;
    const int32_t top = first.y < second.y ? first.y : second.y;
    const int32_t right = first.x + first.width > second.x + second.width ? first.x + first.width
                                                                          : second.x + second.width;
    const int32_t bottom = first.y + first.height > second.y + second.height
                               ? first.y + first.height
                               : second.y + second.height;
    return {left, top, right - left, bottom - top};
}

bool UsableTarget(const Graphics::Surface* target)
{
    return target != nullptr && target->Valid() && target->Format() == Graphics::PixelFormat::Xrgb;
}

} // namespace

void Cursor::SetVisible(bool visible)
{
    m_wanted.visible = visible;
}

void Cursor::SetPosition(int32_t x, int32_t y)
{
    m_wanted.x = ClampPosition(x);
    m_wanted.y = ClampPosition(y);
}

void Cursor::SetShape(UI::PointerId shape)
{
    m_wanted.shape = shape;
}

void Cursor::SetFrame(uint32_t frame)
{
    m_wanted.frame = frame;
}

void Cursor::SetSize(int32_t size)
{
    m_wanted.size = size < 1 ? 1 : (size > MaxSize ? MaxSize : size);
}

void Cursor::SetAccent(Graphics::Color accent)
{
    m_wanted.accent = accent;
}

bool Cursor::Same(const Look& first, const Look& second)
{
    if (!first.visible || !second.visible)
    {
        return first.visible == second.visible;
    }
    const uint32_t frames = UI::PointerFrameCount(first.shape);
    return first.shape == second.shape && first.x == second.x && first.y == second.y &&
           first.size == second.size && first.accent == second.accent &&
           first.frame % frames == second.frame % frames;
}

Rectangle Cursor::Place(const Look& look)
{
    const UI::PointerPoint hotspot = UI::PointerHotspot(look.shape, look.size);
    return {look.x - hotspot.x, look.y - hotspot.y, look.size, look.size};
}

bool Cursor::Changed() const
{
    return !Same(m_wanted, m_drawn);
}

Rectangle Cursor::Drawn() const
{
    return m_saved ? m_saved_area : Rectangle{0, 0, 0, 0};
}

Rectangle Cursor::Restore(Graphics::Surface* target)
{
    if (!m_saved)
    {
        return {0, 0, 0, 0};
    }
    m_saved = false;
    m_drawn.visible = false;
    if (!UsableTarget(target) || target->Width() != m_saved_width ||
        target->Height() != m_saved_height)
    {
        return {0, 0, 0, 0};
    }
    const Rectangle area = m_saved_area;
    uint32_t* pixels = target->Pixels();
    const auto stride = static_cast<size_t>(target->Width());
    const auto width = static_cast<size_t>(area.width);
    for (int32_t row = 0; row < area.height; ++row)
    {
        uint32_t* line =
            pixels + static_cast<size_t>(area.y + row) * stride + static_cast<size_t>(area.x);
        const uint32_t* saved = m_pixels.data() + static_cast<size_t>(row) * width;
        for (size_t column = 0; column < width; ++column)
        {
            line[column] = saved[column];
        }
    }
    return area;
}

Rectangle Cursor::Draw(Graphics::Surface* target)
{
    Rectangle restored = {0, 0, 0, 0};
    if (m_saved)
    {
        restored = Restore(target);
    }
    if (!UsableTarget(target) || !m_wanted.visible)
    {
        m_drawn = m_wanted;
        m_drawn.visible = false;
        return restored;
    }
    const Look look = m_wanted;
    const Rectangle area = Intersect(Place(look), {0, 0, target->Width(), target->Height()});
    m_drawn = look;
    if (Empty(area))
    {
        return restored;
    }
    const auto stride = static_cast<size_t>(target->Width());
    const auto width = static_cast<size_t>(area.width);
    m_pixels.resize(width * static_cast<size_t>(area.height));
    const uint32_t* pixels = target->Pixels();
    for (int32_t row = 0; row < area.height; ++row)
    {
        const uint32_t* line =
            pixels + static_cast<size_t>(area.y + row) * stride + static_cast<size_t>(area.x);
        uint32_t* saved = m_pixels.data() + static_cast<size_t>(row) * width;
        for (size_t column = 0; column < width; ++column)
        {
            saved[column] = line[column];
        }
    }
    m_saved = true;
    m_saved_area = area;
    m_saved_width = target->Width();
    m_saved_height = target->Height();

    Graphics::Canvas canvas(*target);
    canvas.ClipTo(area);
    UI::DrawPointer(canvas, look.shape, look.x, look.y, look.size, look.accent, look.frame);
    return Union(restored, area);
}

void Cursor::Forget()
{
    m_saved = false;
    m_drawn.visible = false;
}

} // namespace FeatherOS::Desktop
