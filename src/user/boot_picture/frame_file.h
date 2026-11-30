#ifndef FEATHEROS_USER_BOOT_PICTURE_FRAME_FILE_H
#define FEATHEROS_USER_BOOT_PICTURE_FRAME_FILE_H

#include <stddef.h>
#include <stdint.h>

namespace FeatherOS::BootPicture
{

// The boot splash's frame file, /system/gui/boot.ffbp (docs/design/M38.md 1.3). Everything is
// little-endian and the file may start at any address, so every field is read byte by byte. No
// byte is used as a size, offset, index or count before Parse has checked it; Parse reads the
// file once and the view only hands out pointers into bytes it has checked. This header is the
// one description of the layout; tools/gui/boot.py and `guirender boot-frames` write it.
//
//   header, 64 bytes:
//      0 "FFBP"                     4 u16 version 1             6 u16 header size 64
//      8 u64 FNV-1a of bytes 16 up to the end of the file (the first 16 are checked exactly)
//     16 u32 file size, at most 256 KiB, equal to the bytes given
//     20 u16 sample ms 20          22 u16 box 104 (the feather's box, in pixels)
//     24 u32 sample count 116      28 u32 frame count 106       32 u32 mask count 55
//     36 u32 samples offset        40 u32 frames offset         44 u32 masks offset
//     48 u32 data offset           52 twelve zero bytes
//   The tables follow the header in this order with no gap, so their offsets are fixed by the
//   counts and are stored only to be compared; the data follows the masks table.
//   sample table, 4 bytes each: u8 frame, u8 feather opacity, u8 wordmark opacity, u8 shadow
//     mask (index into the mask table, or 255 for none). A frame index is below the frame
//     count; a shadow index names one of the shadow masks.
//   frame table, 16 bytes each: i16 x, i16 y (of the frame's top-left, from the feather box's
//     top-left), u16 width, u16 height (1 to 160, the frame inside x -128..192, y -160..118),
//     u32 offset, u32 length (both of the frame's rows from the start of the file).
//   mask table, 12 bytes each: i16 x, i16 y, u16 width, u16 height, u32 offset; the mask's data
//     is width * height bytes of coverage, row by row. Mask 0 is the wordmark, 1 to 4 the four
//     stage lines, 5 and 6 the left and right end of the progress track, 7 to 54 the shadows.
//     Each has the one place and size its part has in the column of docs/design/M38.md 1.1:
//       wordmark: x = y = 0, 32 high, 1 to 512 wide (the text's advance; the painter centres
//         the line box on the screen, WordmarkTop below the feather box);
//       stage line: x = y = 0, 16 high, 1 to 512 wide, StageTop below the box;
//       track end: x = y = 0, 2 x 3;
//       shadow: exactly 22 x 5 at (1, 95) of the feather box.
//     So the four parts of the picture (the fall, the wordmark, the bar, the stage line) never
//     overlap: the fall, frames and shadows alike, ends above WordmarkTop, the wordmark's box
//     is above the track's, and that above the stage line's.
//   data: the frames' rows, then the masks' bytes, each block exactly where the one before it
//     ends (the first where the data offset says), the last ending at the end of the file. So
//     blocks neither overlap each other nor the tables, and no byte of the file is unused.
//
// A frame's rows are `height` rows of runs that fill `width` exactly. A run is one byte, the
// kind in its top two bits and length - 1 in the low six (a run is 1 to 64 pixels), then for
// the Mixed kind `length` pairs of (vane, shaft) coverage bytes. Skip is (0, 0), Vane (255, 0),
// Shaft (any, 255): a pixel whose shaft is 255 does not need its vane, which reads as 0. A
// Mixed pair with shaft 255 may hold any vane too: a painter must give the pixel the same
// colour whatever the vane is, which painting the vane and then the shaft with MixPixel does
// (a shaft of 255 replaces the colour exactly). A frame ends exactly at its length. A frame is
// drawn on its own, so it needs no other frame.
constexpr size_t MaximumFileSize = size_t{256} << 10;
constexpr size_t HeaderSize = 64;
constexpr size_t SampleRecordSize = 4;
constexpr size_t FrameRecordSize = 16;
constexpr size_t MaskRecordSize = 12;

constexpr uint16_t FileVersion = 1;
constexpr uint32_t SampleMs = 20;
constexpr uint32_t BoxSize = 104;
constexpr uint32_t SampleCount = 116;
constexpr uint32_t FrameCount = 106;

constexpr uint32_t WordmarkMask = 0;
constexpr uint32_t StageLineCount = 4;
constexpr uint32_t FirstStageMask = 1;
constexpr uint32_t LeftCapMask = 5;
constexpr uint32_t RightCapMask = 6;
constexpr uint32_t FirstShadowMask = 7;
constexpr uint32_t ShadowCount = 48;
constexpr uint32_t MaskCount = FirstShadowMask + ShadowCount;
constexpr uint8_t NoShadow = 255;

// The column of 1.1, from the top of the feather box: the feather box, a gap, the wordmark's line,
// a gap, the track, a gap, the stage line. tools/gui/check_art.py compares these numbers with
// tools/gui/art/boot.json.
constexpr uint32_t ColumnGap = 14;
constexpr uint32_t WordmarkLine = 32;
constexpr uint32_t TrackHeight = 3;
constexpr uint32_t StageLine = 16;
constexpr int32_t WordmarkTop = BoxSize + ColumnGap;
constexpr int32_t TrackTop = WordmarkTop + WordmarkLine + ColumnGap;
constexpr int32_t StageTop = TrackTop + TrackHeight + ColumnGap;
static_assert(WordmarkTop == 118 && TrackTop == 164 && StageTop == 181);

constexpr int32_t ShadowX = 1;
constexpr int32_t ShadowY = 95;
constexpr uint32_t ShadowWidth = 22;
constexpr uint32_t ShadowHeight = 5;
constexpr uint32_t CapWidth = 2;
constexpr uint32_t CapHeight = 3;
constexpr uint32_t MaximumFrameSide = 160;
constexpr int32_t FrameLeft = -128;
constexpr int32_t FrameRight = 192;
constexpr int32_t FrameTop = -160;
constexpr int32_t FrameBottom = WordmarkTop;
constexpr uint32_t MaximumMaskWidth = 512;
// The painter's row buffer holds 512 pixels: the fall's widest row and the widest text line.
static_assert(FrameRight - FrameLeft <= 512);
static_assert(ShadowY + ShadowHeight <= WordmarkTop);

constexpr size_t SamplesOffset = HeaderSize;
constexpr size_t FramesOffset = SamplesOffset + SampleCount * SampleRecordSize;
constexpr size_t MasksOffset = FramesOffset + FrameCount * FrameRecordSize;
constexpr size_t DataOffset = MasksOffset + MaskCount * MaskRecordSize;
static_assert(DataOffset < MaximumFileSize);

constexpr uint32_t MaximumRunLength = 64;

enum class FileStatus : int32_t
{
    Ok = 0,
    Size,
    Short,
    Magic,
    Version,
    Header,
    Length,
    Checksum,
    Counts,
    Layout,
    Reserved,
    Sample,
    Frame,
    Mask,
    Offset,
    Rows,
};

const char* FileStatusName(FileStatus status);

// The checksum field's value for a file of `size` bytes: FNV-1a (64 bit) of bytes 16 on. Needs
// size >= 16.
uint64_t FileChecksum(const uint8_t* bytes, size_t size);

enum class RunKind : uint8_t
{
    Skip,
    Vane,
    Shaft,
    Mixed,
};

struct Run
{
    RunKind kind;
    uint32_t x;
    uint32_t length;
    // Mixed only: `length` pairs of (vane, shaft); null for the other kinds.
    const uint8_t* pairs;
};

// Reads the runs of one row from bytes it does not trust: every run's byte, length and payload is
// checked against what is left of `size` and of `width` when it is read, so it stays in bounds
// for any data, whether or not Parse saw it.
class RowReader
{
public:
    RowReader(const uint8_t* data, size_t size, uint32_t width);

    // False once the row is complete or when the bytes are bad; Failed tells which.
    bool Next(Run* run);
    bool Failed() const
    {
        return m_failed;
    }
    // The row was read to its end.
    bool Done() const
    {
        return !m_failed && m_x == m_width;
    }
    // The bytes of the runs returned so far: where the next row starts.
    size_t Used() const
    {
        return m_position;
    }

private:
    const uint8_t* m_data;
    size_t m_size;
    uint32_t m_width;
    uint32_t m_x = 0;
    size_t m_position = 0;
    bool m_failed = false;
};

struct Sample
{
    uint8_t frame;
    uint8_t opacity;
    uint8_t wordmark;
    uint8_t shadow;
};

struct Frame
{
    int32_t x;
    int32_t y;
    uint32_t width;
    uint32_t height;
    const uint8_t* data;
    uint32_t length;
};

struct Mask
{
    int32_t x;
    int32_t y;
    uint32_t width;
    uint32_t height;
    // width * height bytes.
    const uint8_t* data;
};

class FileView
{
public:
    // Borrows `bytes`, which must outlive the view and stay unchanged. `view` is left invalid
    // unless the status is Ok.
    static FileStatus Parse(const uint8_t* bytes, size_t size, FileView* view);

    bool Valid() const
    {
        return m_bytes != nullptr;
    }
    // Index out of range, or no file: zeros, with null data.
    Sample SampleAt(uint32_t index) const;
    Frame FrameAt(uint32_t index) const;
    Mask MaskAt(uint32_t index) const;
    // The mask of a sample's shadow, or false when it has none.
    bool ShadowOf(uint32_t sample, Mask* mask) const;

private:
    const uint8_t* m_bytes = nullptr;
};

} // namespace FeatherOS::BootPicture

#endif
