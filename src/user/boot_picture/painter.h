#ifndef FEATHEROS_USER_BOOT_PICTURE_PAINTER_H
#define FEATHEROS_USER_BOOT_PICTURE_PAINTER_H

#include <stdint.h>

#include "user/boot_picture/frame_file.h"
#include "user/boot_picture/layout.h"

namespace FeatherOS::BootPicture
{

// Colours are 0x00RRGGBB.
constexpr uint32_t BackgroundColor = 0x10151F;
constexpr uint32_t VaneColor = 0xF4EFE2;
constexpr uint32_t ShaftColor = 0xF0A840;
constexpr uint32_t WordmarkColor = 0xE9E4D8;
constexpr uint32_t TrackColor = 0x2A3341;
constexpr uint32_t BarColor = 0xF0A840;
constexpr uint32_t StageColor = 0x9AA6B6;
constexpr uint32_t ShadowColor = 0x000000;

struct Rect
{
    int32_t x;
    int32_t y;
    int32_t width;
    int32_t height;
};

// Where the picture goes. The painter hands it only rows inside the screen it was made for, each
// at most Painter::RowCapacity pixels, and calls Flush once for each part it changed with the
// rectangle it wrote, so a target needs no clipping of its own.
class Target
{
public:
    virtual void PutRow(int32_t x, int32_t y, const uint32_t* colors, uint32_t count) = 0;
    virtual void Flush(int32_t x, int32_t y, uint32_t width, uint32_t height) = 0;

protected:
    Target() = default;
    Target(const Target&) = default;
    Target& operator=(const Target&) = default;
    ~Target() = default;
};

// The picture of design 1.4 as a pure function of (screen size, State), over a view that passed
// FileView::Parse. It has four parts that never overlap: the fall (the feather's frame and the
// shadow), the wordmark, the progress bar and the stage line. PaintAll paints what differs from
// the background and PaintChange the parts whose inputs changed, each whole and row by row, so a
// pixel is written at most once per call and, for any pair of states, the screen after
// PaintChange(a, b) is the screen after PaintAll(b) on the background. A view that is not valid
// paints nothing.
class Painter
{
public:
    static constexpr uint32_t RowCapacity = 512;

    Painter(const FileView& file, uint32_t width, uint32_t height);

    const Layout& GetLayout() const
    {
        return m_layout;
    }

    void PaintAll(const State& state, Target& target);
    void PaintChange(const State& shown, const State& next, Target& target);

private:
    struct Job;

    void PaintFall(const State* shown, const State& next, Target& target);
    void PaintWordmark(const State& next, Target& target);
    void PaintBar(const State& next, Target& target);
    void PaintStage(const State* shown, const State& next, Target& target);
    void PaintRects(Job& job, const Rect* rects, uint32_t count, Target& target);
    void Compose(Job& job, int32_t y, int32_t from, int32_t to);
    void ComposeFall(Job& job, int32_t y, int32_t from, int32_t to);
    void ComposeWordmark(const Job& job, int32_t y, int32_t from, int32_t to);
    void ComposeBar(const Job& job, int32_t y, int32_t from, int32_t to);
    void ComposeStage(const Job& job, int32_t y, int32_t from, int32_t to);
    bool LoadRow(Job& job, uint32_t row);

    FileView m_file;
    Layout m_layout;
    int32_t m_width;
    int32_t m_height;
    // Not on the stack: the kernel's tick draws with a 16 KiB stack.
    uint32_t m_row[RowCapacity];
    uint8_t m_vane[MaximumFrameSide];
    uint8_t m_shaft[MaximumFrameSide];
};

} // namespace FeatherOS::BootPicture

#endif
