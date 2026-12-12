#ifndef FEATHEROS_TESTS_USER_APPS_VIEWER_PICTURES_H
#define FEATHEROS_TESTS_USER_APPS_VIEWER_PICTURES_H

#include "user/image/builder.h"

#include <string>

namespace FeatherOS::TestSupport
{

// An 8-bit RGB PNG of four quadrants: red, green (top), blue, white (bottom). Sides are even.
inline std::string QuadrantPng(uint32_t width, uint32_t height)
{
    ImageBytes raw;
    for (uint32_t y = 0; y < height; ++y)
    {
        raw.push_back(0);
        for (uint32_t x = 0; x < width; ++x)
        {
            const bool right = x >= width / 2;
            const bool bottom = y >= height / 2;
            if (!bottom)
            {
                raw.insert(raw.end(), right ? std::initializer_list<uint8_t>{0, 255, 0}
                                            : std::initializer_list<uint8_t>{255, 0, 0});
            }
            else
            {
                raw.insert(raw.end(), right ? std::initializer_list<uint8_t>{255, 255, 255}
                                            : std::initializer_list<uint8_t>{0, 0, 255});
            }
        }
    }
    const ImageBytes file = PngFile(PngHeaderData(width, height, 8, 2), {}, StoredZlib(raw));
    return std::string(file.begin(), file.end());
}

} // namespace FeatherOS::TestSupport

#endif
