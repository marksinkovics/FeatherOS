// Decodes every file of a directory with FeatherOS::Image::Decode, for tools/image_corpus.py:
// <name>.raw holds width, height and the pixels as little-endian words, <name>.error the error
// name. Files named sweep_* are also decoded at every proper prefix, and <name>.sweep says "ok"
// or names the first prefix that did not fail.
#include "user/image/image.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace
{

using FeatherOS::Graphics::Surface;
using FeatherOS::Image::Decode;
using FeatherOS::Image::DecodeError;
using FeatherOS::Image::Info;
using FeatherOS::Image::Limits;
using FeatherOS::Image::Probe;

const char* Name(DecodeError error)
{
    switch (error)
    {
    case DecodeError::None:
        return "None";
    case DecodeError::UnknownFormat:
        return "UnknownFormat";
    case DecodeError::Truncated:
        return "Truncated";
    case DecodeError::TooLarge:
        return "TooLarge";
    case DecodeError::BadHeader:
        return "BadHeader";
    case DecodeError::BadChunk:
        return "BadChunk";
    case DecodeError::BadCrc:
        return "BadCrc";
    case DecodeError::BadZlib:
        return "BadZlib";
    case DecodeError::BadDeflate:
        return "BadDeflate";
    case DecodeError::BadFilter:
        return "BadFilter";
    case DecodeError::DataSize:
        return "DataSize";
    case DecodeError::BadPalette:
        return "BadPalette";
    case DecodeError::Unsupported:
        return "Unsupported";
    case DecodeError::OutOfMemory:
        return "OutOfMemory";
    case DecodeError::BadData:
        return "BadData";
    case DecodeError::Progressive:
        return "Progressive";
    case DecodeError::Arithmetic:
        return "Arithmetic";
    }
    return "?";
}

void PutWord(std::ofstream& file, uint32_t word)
{
    const char bytes[4] = {static_cast<char>(word), static_cast<char>(word >> 8),
                           static_cast<char>(word >> 16), static_cast<char>(word >> 24)};
    file.write(bytes, 4);
}

struct Outcome
{
    DecodeError error = DecodeError::None;
    Surface surface{0, 0};
    Info info;
    Info probed;
    DecodeError probeError = DecodeError::None;
};

Outcome Run(const std::vector<uint8_t>& bytes)
{
    Outcome outcome;
    const Limits limits;
    // An exact-size copy, so a read past the end is an ASan report.
    const std::vector<uint8_t> exact(bytes);
    outcome.error =
        Decode(exact.data(), exact.size(), limits, &outcome.surface, &outcome.info);
    outcome.probeError = Probe(exact.data(), exact.size(), limits, &outcome.probed);
    return outcome;
}

bool SameSurface(const Surface& a, const Surface& b)
{
    if (a.Valid() != b.Valid())
    {
        return false;
    }
    if (!a.Valid())
    {
        return true;
    }
    return a.Width() == b.Width() && a.Height() == b.Height() &&
           std::equal(a.Pixels(), a.Pixels() + static_cast<size_t>(a.Width()) * a.Height(),
                      b.Pixels());
}

std::string Sweep(const std::vector<uint8_t>& bytes)
{
    for (size_t length = 0; length < bytes.size(); ++length)
    {
        const std::vector<uint8_t> prefix(bytes.begin(),
                                          bytes.begin() + static_cast<std::ptrdiff_t>(length));
        const Outcome outcome = Run(prefix);
        if (outcome.error == DecodeError::None || outcome.surface.Valid())
        {
            return "prefix " + std::to_string(length) + " decoded";
        }
    }
    return "ok";
}

int Handle(const std::filesystem::path& path)
{
    std::ifstream in(path, std::ios::binary);
    const std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(in)),
                                     std::istreambuf_iterator<char>());
    const Outcome first = Run(bytes);
    const Outcome second = Run(bytes);
    std::string stem = path.string();
    stem.resize(stem.size() - path.extension().string().size());

    // Probe reports the same size as Decode, and a second run gives the same bytes.
    const bool stable = first.error == second.error && SameSurface(first.surface, second.surface) &&
                        first.probed.width == first.info.width &&
                        first.probed.height == first.info.height &&
                        first.probed.alpha == first.info.alpha;
    if (!stable)
    {
        std::ofstream(stem + ".error") << "unstable";
        return 0;
    }
    if (first.error != DecodeError::None)
    {
        std::ofstream(stem + ".error") << Name(first.error);
    }
    else
    {
        std::ofstream raw(stem + ".raw", std::ios::binary);
        PutWord(raw, static_cast<uint32_t>(first.surface.Width()));
        PutWord(raw, static_cast<uint32_t>(first.surface.Height()));
        const size_t count = static_cast<size_t>(first.surface.Width()) * first.surface.Height();
        for (size_t i = 0; i < count; ++i)
        {
            PutWord(raw, first.surface.Pixels()[i]);
        }
    }
    if (path.filename().string().rfind("sweep_", 0) == 0)
    {
        std::ofstream(stem + ".sweep") << Sweep(bytes);
    }
    return 0;
}

} // namespace

int main(int argc, char** argv)
{
    if (argc != 2)
    {
        std::fputs("usage: image_decode DIRECTORY\n", stderr);
        return 2;
    }
    std::vector<std::filesystem::path> files;
    for (const auto& entry : std::filesystem::directory_iterator(argv[1]))
    {
        if (entry.path().extension() == ".png" || entry.path().extension() == ".bmp" ||
            entry.path().extension() == ".jpg")
        {
            files.push_back(entry.path());
        }
    }
    std::sort(files.begin(), files.end());
    for (const auto& file : files)
    {
        Handle(file);
    }
    return 0;
}
