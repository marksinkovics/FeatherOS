#ifndef FEATHEROS_USER_GRAPHICS_SURFACE_H
#define FEATHEROS_USER_GRAPHICS_SURFACE_H

#include <stddef.h>
#include <stdint.h>

namespace FeatherOS::Graphics
{

class Font;

constexpr uint32_t ColorMask = 0x00FFFFFF;
constexpr int32_t MaximumDimension = 16384;

// Xrgb keeps the top byte 0. PremultipliedArgb keeps every colour channel at or below the alpha;
// draw into it through a Canvas, since the Surface text and blit helpers assume Xrgb.
enum class PixelFormat : uint8_t
{
    Xrgb,
    PremultipliedArgb,
};

class Surface
{
public:
    Surface(int32_t width, int32_t height, PixelFormat format = PixelFormat::Xrgb);
    // A surface over memory it does not own, width x height pixels with no stride; the memory must
    // outlive it and every move of it. An invalid size or null pixels give an invalid surface.
    // Copying a view makes an owning copy, moving it moves the view, and neither destroying nor
    // assigning over it frees or writes the viewed memory.
    static Surface View(uint32_t* pixels, int32_t width, int32_t height,
                        PixelFormat format = PixelFormat::Xrgb);
    Surface(const Surface& other);
    Surface(Surface&& other) noexcept;
    Surface& operator=(const Surface& other);
    Surface& operator=(Surface&& other) noexcept;
    ~Surface();

    bool Valid() const;
    int32_t Width() const;
    int32_t Height() const;
    PixelFormat Format() const;
    uint32_t* Pixels();
    const uint32_t* Pixels() const;
    uint32_t PixelAt(int32_t x, int32_t y) const;
    uint32_t Checksum() const;

    void Fill(uint32_t color);
    void FillRectangle(int32_t x, int32_t y, int32_t width, int32_t height, uint32_t color);
    void DrawRectangle(int32_t x, int32_t y, int32_t width, int32_t height, uint32_t color);
    void Blit(const Surface* source, int32_t x, int32_t y);
    void BlitKeyed(const Surface* source, int32_t x, int32_t y, uint32_t transparent);
    void BlitPart(const Surface* source, int32_t sx, int32_t sy, int32_t width, int32_t height,
                  int32_t x, int32_t y, bool keyed, uint32_t transparent);
    int32_t DrawText(const Font* font, int32_t x, int32_t y, const char* utf8, uint32_t color);
    int32_t DrawTextOn(const Font* font, int32_t x, int32_t y, const char* utf8, uint32_t color,
                       uint32_t background);

private:
    uint32_t* m_pixels;
    int32_t m_width;
    int32_t m_height;
    PixelFormat m_format;
    bool m_owns;
};

} // namespace FeatherOS::Graphics

#endif
