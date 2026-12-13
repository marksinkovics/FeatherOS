#include "load.h"

#include <sys/stat.h>

namespace FeatherOS::ViewerApp
{

namespace
{

Problem ProblemOf(Image::DecodeError error)
{
    switch (error)
    {
    case Image::DecodeError::None:
        return Problem::None;
    case Image::DecodeError::TooLarge:
        return Problem::TooLarge;
    case Image::DecodeError::UnknownFormat:
    case Image::DecodeError::Unsupported:
        return Problem::Unsupported;
    case Image::DecodeError::OutOfMemory:
        return Problem::OutOfMemory;
    case Image::DecodeError::Progressive:
        return Problem::Progressive;
    case Image::DecodeError::Arithmetic:
        return Problem::Arithmetic;
    default:
        return Problem::Damaged;
    }
}

Problem ProblemOf(UI::Document::Error error)
{
    switch (error)
    {
    case UI::Document::Error::TooLarge:
        return Problem::TooLarge;
    case UI::Document::Error::Damaged:
        return Problem::Damaged;
    default:
        return Problem::Unreadable;
    }
}

} // namespace

Loaded Interpret(std::string_view bytes)
{
    Loaded loaded;
    const Image::Limits limits;
    Image::Info info;
    Graphics::Surface surface(1, 1);
    const Image::DecodeError error = Image::Decode(reinterpret_cast<const uint8_t*>(bytes.data()),
                                                   bytes.size(), limits, &surface, &info);
    loaded.width = info.file_width > 0 ? info.file_width : info.width;
    loaded.height = info.file_height > 0 ? info.file_height : info.height;
    loaded.problem = ProblemOf(error);
    if (loaded.problem == Problem::None)
    {
        loaded.surface = std::move(surface);
    }
    return loaded;
}

Loaded LoadDocument(const UI::Document& document)
{
    Loaded loaded;
    std::string bytes;
    std::string path;
    struct stat status;
    // Read appends in chunks, which would grow the string by doubling; room for the whole file
    // first keeps the peak at the file's size.
    if (UI::RawPath::Of(document, &path) && stat(path.c_str(), &status) == 0 &&
        S_ISREG(status.st_mode) && status.st_size > 0 &&
        static_cast<uint64_t>(status.st_size) <= Image::Limits{}.max_input_bytes)
    {
        bytes.reserve(static_cast<size_t>(status.st_size) + 1);
    }
    const UI::Document::Error error = document.Read(&bytes, Image::Limits{}.max_input_bytes);
    if (error != UI::Document::Error::None)
    {
        loaded.problem = ProblemOf(error);
        return loaded;
    }
    loaded = Interpret(bytes);
    std::string().swap(bytes);
    return loaded;
}

std::string Sentence(const Loaded& loaded)
{
    switch (loaded.problem)
    {
    case Problem::None:
        return "";
    case Problem::TooLarge:
        if (loaded.width > 0 && loaded.height > 0)
        {
            return "This picture is too large to show (" + std::to_string(loaded.width) + " x " +
                   std::to_string(loaded.height) + ")";
        }
        return "This picture is too large to show";
    case Problem::Damaged:
        return "This file is damaged";
    case Problem::Unsupported:
        return "This kind of picture is not supported";
    case Problem::OutOfMemory:
        return "There is not enough memory to show this picture";
    case Problem::Progressive:
        return "Progressive JPEG pictures are not supported";
    case Problem::Arithmetic:
        return "Arithmetic coded JPEG pictures are not supported";
    case Problem::Unreadable:
        break;
    }
    return "This file cannot be read";
}

} // namespace FeatherOS::ViewerApp
