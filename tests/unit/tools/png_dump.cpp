// Writes the pictures tools/png_check.py decodes: <name>.png from Graphics::WritePng and
// <name>.raw with the width, height, format and pixels it was given, as little-endian words.
#include "user/graphics/png.h"

#include <cstdint>
#include <cstdio>
#include <fstream>
#include <string>
#include <vector>

namespace
{

using FeatherOS::Graphics::PixelFormat;

class FileSink final : public FeatherOS::Graphics::ByteSink
{
public:
    explicit FileSink(const std::string& path) : file(path, std::ios::binary) {}

    bool Write(const uint8_t* bytes, size_t count) override
    {
        file.write(reinterpret_cast<const char*>(bytes), static_cast<std::streamsize>(count));
        return file.good();
    }

    std::ofstream file;
};

enum class Kind
{
    Gradient,
    Noise,
    Premultiplied,
    Opaque,
    Patchwork,
};

struct Picture
{
    const char* name;
    int32_t width;
    int32_t height;
    Kind kind;
    PixelFormat format;
};

std::vector<uint32_t> Draw(const Picture& picture)
{
    std::vector<uint32_t> pixels;
    uint32_t state = 0x2545F491;
    for (int32_t y = 0; y < picture.height; ++y)
    {
        for (int32_t x = 0; x < picture.width; ++x)
        {
            state ^= state << 13;
            state ^= state >> 17;
            state ^= state << 5;
            uint32_t pixel = state;
            if (picture.kind == Kind::Gradient)
            {
                pixel = static_cast<uint32_t>((x / 3 & 0xFF) << 16 | (y & 0xFF) << 8 | 0x40);
            }
            else if (picture.kind == Kind::Opaque)
            {
                pixel |= 0xFF000000;
            }
            else if (picture.kind == Kind::Premultiplied)
            {
                const uint32_t alpha = x % 7 == 0 ? 0 : pixel >> 24;
                uint32_t scaled = alpha << 24;
                for (int shift = 0; shift < 24; shift += 8)
                {
                    scaled |= ((pixel >> shift & 0xFF) * alpha / 255) << shift;
                }
                pixel = scaled;
            }
            const size_t distance = static_cast<size_t>(1 + (y * 7 + x / 90) % 400);
            if (picture.kind == Kind::Patchwork && pixels.size() >= distance && state % 40 != 0)
            {
                // The odd changed channel ends a copy part way into a pixel.
                const uint32_t changed = state % 37 == 0 ? 0xFFU << 8 * (state % 3) : 0;
                pixel = pixels[pixels.size() - distance] ^ (state & changed);
            }
            pixels.push_back(pixel);
        }
    }
    return pixels;
}

void PutWord(std::ofstream& file, uint32_t word)
{
    const char bytes[4] = {static_cast<char>(word), static_cast<char>(word >> 8),
                           static_cast<char>(word >> 16), static_cast<char>(word >> 24)};
    file.write(bytes, sizeof(bytes));
}

} // namespace

int main(int argc, char** argv)
{
    if (argc != 2)
    {
        std::fputs("usage: png_dump DIRECTORY\n", stderr);
        return 2;
    }
    const Picture pictures[] = {
        {"gradient", 1366, 768, Kind::Gradient, PixelFormat::Xrgb},
        {"patchwork", 2000, 77, Kind::Patchwork, PixelFormat::Xrgb},
        {"alpha", 257, 190, Kind::Premultiplied, PixelFormat::PremultipliedArgb},
        {"opaque", 64, 48, Kind::Opaque, PixelFormat::PremultipliedArgb},
        {"wide", 16384, 3, Kind::Premultiplied, PixelFormat::PremultipliedArgb},
        {"tall", 1, 16384, Kind::Noise, PixelFormat::Xrgb},
    };
    for (const Picture& picture : pictures)
    {
        const std::vector<uint32_t> pixels = Draw(picture);
        const std::string stem = std::string(argv[1]) + "/" + picture.name;
        FileSink png(stem + ".png");
        const FeatherOS::Graphics::PngImage image{pixels.data(), picture.width, picture.height,
                                                  picture.width, picture.format};
        std::ofstream raw(stem + ".raw", std::ios::binary);
        PutWord(raw, static_cast<uint32_t>(picture.width));
        PutWord(raw, static_cast<uint32_t>(picture.height));
        PutWord(raw, picture.format == PixelFormat::Xrgb ? 0 : 1);
        for (const uint32_t pixel : pixels)
        {
            PutWord(raw, pixel);
        }
        if (FeatherOS::Graphics::WritePng(image, &png) != FeatherOS::Graphics::PngResult::Ok ||
            !raw.good())
        {
            std::fprintf(stderr, "png_dump: cannot write %s\n", stem.c_str());
            return 1;
        }
    }
    return 0;
}
