#include "user/desktop/client/test_pattern.h"

namespace FeatherOS::Desktop
{

namespace
{

constexpr int32_t FrameWidth = 3;
constexpr int32_t CheckSize = 16;
constexpr uint32_t RampAlpha = 0xB0;

uint32_t Premultiply(uint32_t channel, uint32_t alpha)
{
    return (channel * alpha + 127) / 255;
}

} // namespace

uint32_t TestPatternSeed(const char* title)
{
    uint32_t hash = 2166136261U;
    for (const char* at = title; *at != '\0'; ++at)
    {
        hash = (hash ^ static_cast<uint8_t>(*at)) * 16777619U;
    }
    return hash;
}

void DrawTestPattern(Graphics::Surface* surface, uint32_t seed)
{
    const int32_t width = surface->Width();
    const int32_t height = surface->Height();
    if (!surface->Valid())
    {
        return;
    }
    const bool argb = surface->Format() == Graphics::PixelFormat::PremultipliedArgb;
    const uint32_t frame = 0x404040U | (seed & 0xBFBFBFU);
    uint32_t* pixels = surface->Pixels();
    for (int32_t y = 0; y < height; ++y)
    {
        for (int32_t x = 0; x < width; ++x)
        {
            const bool edge = x < FrameWidth || y < FrameWidth || x >= width - FrameWidth ||
                              y >= height - FrameWidth;
            uint32_t color = frame;
            uint32_t alpha = 0xFF;
            if (!edge)
            {
                const uint32_t red = static_cast<uint32_t>(x) * 255U /
                                     static_cast<uint32_t>(width > 1 ? width - 1 : 1);
                const uint32_t green = static_cast<uint32_t>(y) * 255U /
                                       static_cast<uint32_t>(height > 1 ? height - 1 : 1);
                const bool odd = (((x / CheckSize) + (y / CheckSize)) & 1) != 0;
                const uint32_t blue = odd ? 0xE0U : 0x20U;
                color = (red << 16) | (green << 8) | blue;
                if (argb)
                {
                    alpha = RampAlpha;
                }
            }
            if (argb)
            {
                const uint32_t red = Premultiply((color >> 16) & 0xFF, alpha);
                const uint32_t green = Premultiply((color >> 8) & 0xFF, alpha);
                const uint32_t blue = Premultiply(color & 0xFF, alpha);
                color = (alpha << 24) | (red << 16) | (green << 8) | blue;
            }
            pixels[static_cast<size_t>(y) * static_cast<size_t>(width) + static_cast<size_t>(x)] =
                color;
        }
    }
}

} // namespace FeatherOS::Desktop
