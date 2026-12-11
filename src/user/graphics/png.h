#ifndef FEATHEROS_USER_GRAPHICS_PNG_H
#define FEATHEROS_USER_GRAPHICS_PNG_H

#include "deflate.h"
#include "surface.h"

namespace FeatherOS::Graphics
{

// PNG's CRC (IEEE, reflected).
uint32_t Crc32(const uint8_t* bytes, size_t count, uint32_t crc = 0);

enum class PngResult : uint8_t
{
    Ok,
    More,
    BadImage,
    // The sink failed, or the encoder's fixed memory could not be allocated.
    WriteFailed,
};

// `stride` is in pixels.
struct PngImage
{
    const uint32_t* pixels;
    int32_t width;
    int32_t height;
    int32_t stride;
    PixelFormat format;
};

// The image and the sink must stay until the last Step.
class PngWriter
{
public:
    PngWriter() = default;
    ~PngWriter();
    PngWriter(const PngWriter&) = delete;
    PngWriter& operator=(const PngWriter&) = delete;

    PngResult Begin(const PngImage& image, ByteSink* sink);
    // More until the last row is written, then Ok. Without a successful Begin: its result, or
    // BadImage.
    PngResult Step(int32_t rows);

private:
    struct State;

    State* m_state = nullptr;
    PngResult m_result = PngResult::BadImage;
};

PngResult WritePng(const PngImage& image, ByteSink* sink);

} // namespace FeatherOS::Graphics

#endif
