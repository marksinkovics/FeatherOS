#ifndef FEATHEROS_USER_APPS_VIEWER_LOAD_H
#define FEATHEROS_USER_APPS_VIEWER_LOAD_H

#include "user/graphics/surface.h"
#include "user/image/image.h"
#include "user/ui/document.h"

#include <stdint.h>

#include <string>
#include <string_view>

namespace FeatherOS::ViewerApp
{

enum class Problem : uint8_t
{
    None,
    TooLarge,
    Damaged,
    Unsupported,
    Unreadable,
    OutOfMemory,
    Progressive,
    Arithmetic,
};

struct Loaded
{
    Problem problem = Problem::None;
    // The file's size, which a downscaled surface is smaller than. Known for a decoded picture and
    // for TooLarge when the header said so; else 0.
    int32_t width = 0;
    int32_t height = 0;
    Graphics::Surface surface{1, 1};
};

// Decodes the bytes; on a problem the surface stays 1 x 1.
Loaded Interpret(std::string_view bytes);

// Reads the document up to the input cap, decodes it and frees the file's bytes before it
// returns, so that the file and the picture are never held together with a window's buffers.
Loaded LoadDocument(const UI::Document& document);

// One line for a problem, shown in the window.
std::string Sentence(const Loaded& loaded);

} // namespace FeatherOS::ViewerApp

#endif
