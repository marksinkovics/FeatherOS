#ifndef FEATHEROS_DISPLAY_SCREEN_H
#define FEATHEROS_DISPLAY_SCREEN_H

#include <stdint.h>

struct PixelFormat
{
    uint32_t bytes_per_pixel;
    uint8_t red_size;
    uint8_t red_shift;
    uint8_t green_size;
    uint8_t green_shift;
    uint8_t blue_size;
    uint8_t blue_shift;
};

namespace FeatherOS::Display
{

struct Size
{
    uint32_t width;
    uint32_t height;
};

struct Screen
{
    uint8_t* pixels;
    uint32_t width;
    uint32_t height;
    uint32_t pitch;
    PixelFormat format;
};

} // namespace FeatherOS::Display

#endif
