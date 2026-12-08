#include "boot_frames.h"

#include "user/boot_picture/frame_file.h"
#include "user/graphics/blend.h"
#include "user/graphics/canvas.h"
#include "user/graphics/font.h"
#include "user/graphics/outline_renderer.h"
#include "user/graphics/outlines.h"
#include "user/graphics/surface.h"

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <sstream>

namespace Graphics = FeatherOS::Graphics;
namespace Picture = FeatherOS::BootPicture;

namespace FeatherOS::BootFrames
{

namespace
{

// The drawings' view box, whose (128, 160) is the feather box's corner (tools/gui/boot.py).
constexpr int32_t ViewWidth = 320;
constexpr int32_t ViewHeight = 288;
constexpr int32_t CornerX = 128;
constexpr int32_t CornerY = 160;
// The shadow's element box in the feather box (tools/gui/art/boot.json, "shadow").
constexpr int32_t ShadowLeft = Picture::ShadowX;
constexpr int32_t ShadowTop = Picture::ShadowY;
constexpr int32_t ShadowWidth = Picture::ShadowWidth;
constexpr int32_t ShadowHeight = Picture::ShadowHeight;
// The fonts of the type roles Display (the wordmark) and Body (a stage line) and their line boxes.
constexpr const char* WordmarkFont = "sans-32";
constexpr const char* StageFont = "sans-16";
constexpr int32_t WordmarkLine = Picture::WordmarkLine;
constexpr int32_t StageLine = Picture::StageLine;
// Room around a line box in which no ink may fall.
constexpr int32_t TextPad = 8;
constexpr uint32_t OpacityOne = 65536;

struct SampleRow
{
    uint32_t index;
    int64_t x;
    int64_t y;
    int64_t angle;
    uint32_t fade;
    uint32_t shadow_opacity;
    uint32_t shadow_scale;
    uint32_t wordmark;
};

struct Plane
{
    int32_t x = 0;
    int32_t y = 0;
    int32_t width = 0;
    int32_t height = 0;
    std::vector<uint8_t> vane;
    std::vector<uint8_t> shaft;
};

struct MaskData
{
    int32_t x = 0;
    int32_t y = 0;
    int32_t width = 0;
    int32_t height = 0;
    std::vector<uint8_t> bytes;
};

void Put16(std::vector<uint8_t>& out, size_t at, uint32_t value)
{
    out[at] = static_cast<uint8_t>(value);
    out[at + 1] = static_cast<uint8_t>(value >> 8);
}

void Put32(std::vector<uint8_t>& out, size_t at, uint32_t value)
{
    Put16(out, at, value & 0xFFFF);
    Put16(out, at + 2, value >> 16);
}

std::string Name(const char* prefix, int32_t index, int digits)
{
    char text[32];
    std::snprintf(text, sizeof(text), "%s%0*d", prefix, digits, index);
    return text;
}

std::string ReadSamples(const std::string& path, std::vector<SampleRow>* rows)
{
    std::ifstream file(path);
    if (!file.good())
    {
        return "cannot read --samples";
    }
    std::string line;
    while (std::getline(file, line))
    {
        if (line.empty() || line[0] == '#')
        {
            continue;
        }
        std::istringstream fields(line);
        SampleRow row{};
        int64_t ms = 0;
        if (!(fields >> row.index >> ms >> row.x >> row.y >> row.angle >> row.fade >>
              row.shadow_opacity >> row.shadow_scale >> row.wordmark) ||
            row.index != rows->size() || row.fade > 255 || row.wordmark > 255 ||
            row.shadow_opacity > OpacityOne)
        {
            return "a bad line in --samples";
        }
        rows->push_back(row);
    }
    return rows->empty() ? "--samples has no sample" : "";
}

bool SameRest(const SampleRow& a, const SampleRow& b)
{
    return a.x == b.x && a.y == b.y && a.angle == b.angle && a.fade == b.fade &&
           a.shadow_opacity == b.shadow_opacity && a.shadow_scale == b.shadow_scale;
}

Graphics::Mask Render(const Graphics::Outlines& outlines, const std::string& name)
{
    const int32_t index = outlines.Find(name.c_str());
    const Graphics::OutlineSize box = outlines.ViewBox(index);
    if (index < 0 || box.width != ViewWidth || box.height != ViewHeight)
    {
        return Graphics::Mask(0, 0);
    }
    return Graphics::RenderOutlineMask(outlines, index, ViewWidth, ViewHeight);
}

// vane = Div255(vane * (255 - barb)): the barbs are the background's colour over the vane.
std::string FramePlane(const Graphics::Outlines& outlines, int32_t frame, Plane* plane)
{
    const Graphics::Mask vane = Render(outlines, Name("vane.", frame, 3));
    const Graphics::Mask barb = Render(outlines, Name("barb.", frame, 3));
    const Graphics::Mask shaft = Render(outlines, Name("shaft.", frame, 3));
    if (!vane.Valid() || !barb.Valid() || !shaft.Valid())
    {
        return "a frame's drawing is missing or not 320x288";
    }
    int32_t left = ViewWidth;
    int32_t top = ViewHeight;
    int32_t right = 0;
    int32_t bottom = 0;
    std::vector<uint8_t> vane_bytes(static_cast<size_t>(ViewWidth) * ViewHeight);
    for (int32_t y = 0; y < ViewHeight; ++y)
    {
        for (int32_t x = 0; x < ViewWidth; ++x)
        {
            const uint32_t v = Graphics::Div255(vane.CoverageAt(x, y) *
                                                (255U - barb.CoverageAt(x, y)));
            vane_bytes[static_cast<size_t>(y) * ViewWidth + x] = static_cast<uint8_t>(v);
            if (v != 0 || shaft.CoverageAt(x, y) != 0)
            {
                left = std::min(left, x);
                top = std::min(top, y);
                right = std::max(right, x + 1);
                bottom = std::max(bottom, y + 1);
            }
        }
    }
    if (right <= left)
    {
        return "a frame is empty";
    }
    plane->x = left - CornerX;
    plane->y = top - CornerY;
    plane->width = right - left;
    plane->height = bottom - top;
    for (int32_t y = top; y < bottom; ++y)
    {
        for (int32_t x = left; x < right; ++x)
        {
            plane->vane.push_back(vane_bytes[static_cast<size_t>(y) * ViewWidth + x]);
            plane->shaft.push_back(shaft.CoverageAt(x, y));
        }
    }
    return "";
}

void Flush(std::vector<uint8_t>& out, Picture::RunKind kind, const std::vector<uint8_t>& pairs,
           uint32_t length)
{
    out.push_back(static_cast<uint8_t>((static_cast<uint32_t>(kind) << 6) | (length - 1)));
    if (kind == Picture::RunKind::Mixed)
    {
        out.insert(out.end(), pairs.begin(), pairs.end());
    }
}

Picture::RunKind KindOf(uint8_t vane, uint8_t shaft)
{
    if (shaft == 255)
    {
        return Picture::RunKind::Shaft;
    }
    if (vane == 0 && shaft == 0)
    {
        return Picture::RunKind::Skip;
    }
    return vane == 255 && shaft == 0 ? Picture::RunKind::Vane : Picture::RunKind::Mixed;
}

std::vector<uint8_t> EncodeRows(const Plane& plane)
{
    std::vector<uint8_t> out;
    for (int32_t y = 0; y < plane.height; ++y)
    {
        int32_t x = 0;
        while (x < plane.width)
        {
            const size_t at = static_cast<size_t>(y) * plane.width + x;
            const Picture::RunKind kind = KindOf(plane.vane[at], plane.shaft[at]);
            std::vector<uint8_t> pairs;
            uint32_t length = 0;
            while (x + static_cast<int32_t>(length) < plane.width &&
                   length < Picture::MaximumRunLength)
            {
                const size_t next = at + length;
                if (KindOf(plane.vane[next], plane.shaft[next]) != kind)
                {
                    break;
                }
                // A Shaft run reads its vane as 0.
                pairs.push_back(kind == Picture::RunKind::Shaft ? 0 : plane.vane[next]);
                pairs.push_back(plane.shaft[next]);
                ++length;
            }
            Flush(out, kind, pairs, length);
            x += static_cast<int32_t>(length);
        }
    }
    return out;
}

std::string TextMask(const Graphics::Font& font, int32_t line, const std::string& text,
                     MaskData* mask)
{
    if (!font.Valid() || font.LineHeight() != line)
    {
        return "a font is missing or its line is not the design's";
    }
    const int32_t width = font.MeasureText(text.c_str());
    if (width < 1 || width > static_cast<int32_t>(Picture::MaximumMaskWidth))
    {
        return "a text is empty or too wide";
    }
    Graphics::Surface surface(width + 2 * TextPad, line + 2 * TextPad,
                              Graphics::PixelFormat::PremultipliedArgb);
    surface.Fill(0);
    Graphics::Canvas canvas(surface);
    canvas.DrawText(font, TextPad, TextPad, text.c_str(), 0xFFFFFFFFU);
    mask->width = width;
    mask->height = line;
    for (int32_t y = 0; y < surface.Height(); ++y)
    {
        for (int32_t x = 0; x < surface.Width(); ++x)
        {
            const bool inside = x >= TextPad && x < TextPad + width && y >= TextPad &&
                                y < TextPad + line;
            const auto alpha = static_cast<uint8_t>(surface.PixelAt(x, y) >> 24);
            if (!inside && alpha != 0)
            {
                return "a text's ink leaves its line box";
            }
            if (inside)
            {
                mask->bytes.push_back(alpha);
            }
        }
    }
    return "";
}

// The left end of a pill 3 px high (radius 1.5): the half disc about (1.5, 1.5) for x < 1.5,
// the full height after, on an 8x8 sample grid with the outline renderer's rounding. In 1/16 px.
MaskData CapMask(bool left)
{
    constexpr int32_t Centre = 24;
    constexpr int32_t Radius = 24;
    MaskData mask;
    mask.width = Picture::CapWidth;
    mask.height = Picture::CapHeight;
    for (int32_t y = 0; y < mask.height; ++y)
    {
        for (int32_t x = 0; x < mask.width; ++x)
        {
            int32_t count = 0;
            for (int32_t sy = 0; sy < 8; ++sy)
            {
                for (int32_t sx = 0; sx < 8; ++sx)
                {
                    const int32_t px = (left ? x : mask.width - 1 - x) * 16 + sx * 2 + 1;
                    const int32_t py = y * 16 + sy * 2 + 1;
                    const int32_t dx = px - Centre;
                    const int32_t dy = py - Centre;
                    count += px >= Centre || dx * dx + dy * dy <= Radius * Radius ? 1 : 0;
                }
            }
            mask.bytes.push_back(static_cast<uint8_t>((count * 255 + 32) / 64));
        }
    }
    return mask;
}

std::string ShadowMask(const Graphics::Outlines& outlines, int32_t index, uint32_t opacity,
                       MaskData* mask)
{
    const Graphics::Mask drawing = Render(outlines, Name("shadow.", index, 2));
    if (!drawing.Valid())
    {
        return "a shadow's drawing is missing or not 320x288";
    }
    const uint32_t alpha =
        static_cast<uint32_t>((static_cast<uint64_t>(opacity) * 255 + OpacityOne / 2) / OpacityOne);
    mask->x = ShadowLeft;
    mask->y = ShadowTop;
    mask->width = ShadowWidth;
    mask->height = ShadowHeight;
    for (int32_t y = 0; y < ViewHeight; ++y)
    {
        for (int32_t x = 0; x < ViewWidth; ++x)
        {
            const int32_t wx = x - CornerX - ShadowLeft;
            const int32_t wy = y - CornerY - ShadowTop;
            const bool inside = wx >= 0 && wx < ShadowWidth && wy >= 0 && wy < ShadowHeight;
            const uint8_t coverage = drawing.CoverageAt(x, y);
            if (!inside && coverage != 0)
            {
                return "a shadow leaves its element box";
            }
            if (inside)
            {
                mask->bytes.push_back(static_cast<uint8_t>(Graphics::Div255(coverage * alpha)));
            }
        }
    }
    return "";
}

} // namespace

std::string Build(const Options& options, std::vector<uint8_t>* file)
{
    if (options.lines.size() != 1 + Picture::StageLineCount)
    {
        return "five --line options are needed: the wordmark and four stage lines";
    }
    std::vector<SampleRow> samples;
    if (std::string error = ReadSamples(options.samples, &samples); !error.empty())
    {
        return error;
    }
    Graphics::Outlines outlines;
    if (outlines.Load(options.outlines.c_str()) != Graphics::OutlineStatus::Ok)
    {
        return "cannot load --outlines";
    }
    Graphics::Font wordmark_font;
    Graphics::Font stage_font;
    if (wordmark_font.Load((options.system + "/fonts/" + WordmarkFont + ".ffnt").c_str()) !=
            Text::FontStatus::Ok ||
        stage_font.Load((options.system + "/fonts/" + StageFont + ".ffnt").c_str()) !=
            Text::FontStatus::Ok)
    {
        return "cannot load the fonts under --system";
    }

    if (samples.size() != Picture::SampleCount)
    {
        return "the samples are not the file's sample count";
    }
    const uint32_t frames = Picture::FrameCount;
    uint32_t first_shadow = 0;
    while (first_shadow < samples.size() && samples[first_shadow].shadow_opacity == 0)
    {
        ++first_shadow;
    }
    if (first_shadow >= frames || frames - first_shadow != Picture::ShadowCount)
    {
        return "the shadow's samples are not the file's shadow count";
    }
    for (uint32_t index = frames; index < samples.size(); ++index)
    {
        if (!SameRest(samples[index], samples[frames - 1]))
        {
            return "the feather still moves after the last frame";
        }
    }

    std::vector<Plane> planes(frames);
    for (uint32_t frame = 0; frame < frames; ++frame)
    {
        if (std::string error = FramePlane(outlines, static_cast<int32_t>(frame), &planes[frame]);
            !error.empty())
        {
            return error;
        }
    }
    std::vector<MaskData> masks(Picture::MaskCount);
    for (uint32_t line = 0; line <= Picture::StageLineCount; ++line)
    {
        const bool word = line == 0;
        if (std::string error = TextMask(word ? wordmark_font : stage_font,
                                         word ? WordmarkLine : StageLine, options.lines[line],
                                         &masks[line]);
            !error.empty())
        {
            return error;
        }
    }
    masks[Picture::LeftCapMask] = CapMask(true);
    masks[Picture::RightCapMask] = CapMask(false);
    for (uint32_t shadow = 0; shadow < Picture::ShadowCount; ++shadow)
    {
        if (std::string error =
                ShadowMask(outlines, static_cast<int32_t>(shadow),
                           samples[first_shadow + shadow].shadow_opacity,
                           &masks[Picture::FirstShadowMask + shadow]);
            !error.empty())
        {
            return error;
        }
    }

    std::vector<uint8_t> out(Picture::DataOffset, 0);
    out[0] = 'F';
    out[1] = 'F';
    out[2] = 'B';
    out[3] = 'P';
    Put16(out, 4, Picture::FileVersion);
    Put16(out, 6, Picture::HeaderSize);
    Put16(out, 20, Picture::SampleMs);
    Put16(out, 22, Picture::BoxSize);
    Put32(out, 24, Picture::SampleCount);
    Put32(out, 28, Picture::FrameCount);
    Put32(out, 32, Picture::MaskCount);
    Put32(out, 36, Picture::SamplesOffset);
    Put32(out, 40, Picture::FramesOffset);
    Put32(out, 44, Picture::MasksOffset);
    Put32(out, 48, Picture::DataOffset);
    for (uint32_t index = 0; index < samples.size(); ++index)
    {
        const SampleRow& row = samples[index];
        const uint32_t frame = std::min(index, frames - 1);
        const size_t at = Picture::SamplesOffset + index * Picture::SampleRecordSize;
        out[at] = static_cast<uint8_t>(frame);
        out[at + 1] = static_cast<uint8_t>(row.fade);
        out[at + 2] = static_cast<uint8_t>(row.wordmark);
        out[at + 3] = index < first_shadow
                          ? Picture::NoShadow
                          : static_cast<uint8_t>(Picture::FirstShadowMask + frame - first_shadow);
    }
    for (uint32_t frame = 0; frame < frames; ++frame)
    {
        const std::vector<uint8_t> rows = EncodeRows(planes[frame]);
        const size_t at = Picture::FramesOffset + frame * Picture::FrameRecordSize;
        Put16(out, at, static_cast<uint16_t>(planes[frame].x));
        Put16(out, at + 2, static_cast<uint16_t>(planes[frame].y));
        Put16(out, at + 4, static_cast<uint32_t>(planes[frame].width));
        Put16(out, at + 6, static_cast<uint32_t>(planes[frame].height));
        Put32(out, at + 8, static_cast<uint32_t>(out.size()));
        Put32(out, at + 12, static_cast<uint32_t>(rows.size()));
        out.insert(out.end(), rows.begin(), rows.end());
    }
    for (uint32_t index = 0; index < Picture::MaskCount; ++index)
    {
        const MaskData& mask = masks[index];
        const size_t at = Picture::MasksOffset + index * Picture::MaskRecordSize;
        Put16(out, at, static_cast<uint16_t>(mask.x));
        Put16(out, at + 2, static_cast<uint16_t>(mask.y));
        Put16(out, at + 4, static_cast<uint32_t>(mask.width));
        Put16(out, at + 6, static_cast<uint32_t>(mask.height));
        Put32(out, at + 8, static_cast<uint32_t>(out.size()));
        out.insert(out.end(), mask.bytes.begin(), mask.bytes.end());
    }
    if (out.size() > Picture::MaximumFileSize)
    {
        return "the frame file is over 256 KiB: " + std::to_string(out.size()) + " bytes";
    }
    Put32(out, 16, static_cast<uint32_t>(out.size()));
    const uint64_t checksum = Picture::FileChecksum(out.data(), out.size());
    Put32(out, 8, static_cast<uint32_t>(checksum));
    Put32(out, 12, static_cast<uint32_t>(checksum >> 32));

    Picture::FileView view;
    const Picture::FileStatus status = Picture::FileView::Parse(out.data(), out.size(), &view);
    if (status != Picture::FileStatus::Ok)
    {
        return std::string("the parser refuses the file it was given: ") +
               Picture::FileStatusName(status);
    }
    *file = std::move(out);
    return "";
}

} // namespace FeatherOS::BootFrames
