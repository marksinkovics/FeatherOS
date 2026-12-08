#include "user/graphics/surface.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <system_error>
#include <unistd.h>
#include <vector>

// With FEATHEROS_PICTURE_DUMP set, every Surface::Checksum() writes its picture as
// <dir>/<checksum, 8 hex digits>.ppm, for tools/text/repin.py. Pictures with one checksum are one
// file; concurrent test processes write a temporary file and rename it.
namespace FeatherOS::Graphics
{

void OnChecksum(const Surface& surface, uint32_t checksum)
{
    const char* directory = std::getenv("FEATHEROS_PICTURE_DUMP");
    if (directory == nullptr || directory[0] == '\0' || surface.Width() <= 0 ||
        surface.Height() <= 0)
    {
        return;
    }
    char name[32];
    std::snprintf(name, sizeof(name), "%08x.ppm", checksum);
    const std::filesystem::path target = std::filesystem::path(directory) / name;
    std::error_code error;
    std::filesystem::create_directories(directory, error);
    if (std::filesystem::exists(target, error))
    {
        return;
    }
    const std::filesystem::path temporary =
        std::filesystem::path(directory) / (std::string(name) + "." + std::to_string(getpid()));
    std::FILE* file = std::fopen(temporary.c_str(), "wb");
    if (file == nullptr)
    {
        return;
    }
    const size_t count = static_cast<size_t>(surface.Width()) * static_cast<size_t>(surface.Height());
    std::vector<uint8_t> rgb(count * 3);
    const uint32_t* pixels = surface.Pixels();
    for (size_t index = 0; index < count; ++index)
    {
        rgb[index * 3] = static_cast<uint8_t>(pixels[index] >> 16);
        rgb[index * 3 + 1] = static_cast<uint8_t>(pixels[index] >> 8);
        rgb[index * 3 + 2] = static_cast<uint8_t>(pixels[index]);
    }
    std::fprintf(file, "P6\n%d %d\n255\n", surface.Width(), surface.Height());
    const bool written = std::fwrite(rgb.data(), 1, rgb.size(), file) == rgb.size();
    std::fclose(file);
    if (written)
    {
        std::filesystem::rename(temporary, target, error);
    }
    if (!written || error)
    {
        std::filesystem::remove(temporary, error);
    }
}

} // namespace FeatherOS::Graphics
