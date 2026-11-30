#include "frame_file.h"

namespace FeatherOS::BootPicture
{

namespace
{

constexpr size_t ChecksumField = 8;
constexpr size_t ChecksumStart = 16;
constexpr size_t FileSizeField = 16;
constexpr size_t SampleMsField = 20;
constexpr size_t BoxField = 22;
constexpr size_t SampleCountField = 24;
constexpr size_t FrameCountField = 28;
constexpr size_t MaskCountField = 32;
constexpr size_t SamplesOffsetField = 36;
constexpr size_t FramesOffsetField = 40;
constexpr size_t MasksOffsetField = 44;
constexpr size_t DataOffsetField = 48;
constexpr size_t ReservedField = 52;
static_assert(ReservedField + 12 == HeaderSize);
static_assert(ChecksumField + 8 == ChecksumStart);

// A frame record is i16 x, y, u16 width, height, u32 offset, length; a mask record the same without
// the length.
constexpr size_t RecordYField = 2;
constexpr size_t RecordWidthField = 4;
constexpr size_t RecordHeightField = 6;
constexpr size_t RecordOffsetField = 8;
constexpr size_t FrameLengthField = 12;
static_assert(FrameLengthField + 4 == FrameRecordSize);
static_assert(RecordOffsetField + 4 == MaskRecordSize);

constexpr uint8_t RunKindShift = 6;
constexpr uint8_t RunLengthMask = 0x3F;
static_assert(MaximumRunLength == RunLengthMask + 1U);

uint16_t Le16(const uint8_t* bytes)
{
    return static_cast<uint16_t>(bytes[0] | (bytes[1] << 8));
}

int32_t LeSigned16(const uint8_t* bytes)
{
    return static_cast<int16_t>(Le16(bytes));
}

uint32_t Le32(const uint8_t* bytes)
{
    return static_cast<uint32_t>(bytes[0]) | (static_cast<uint32_t>(bytes[1]) << 8) |
           (static_cast<uint32_t>(bytes[2]) << 16) | (static_cast<uint32_t>(bytes[3]) << 24);
}

uint64_t Le64(const uint8_t* bytes)
{
    return static_cast<uint64_t>(Le32(bytes)) | (static_cast<uint64_t>(Le32(bytes + 4)) << 32);
}

const uint8_t* FrameRecord(const uint8_t* bytes, uint32_t index)
{
    return bytes + FramesOffset + static_cast<size_t>(index) * FrameRecordSize;
}

const uint8_t* MaskRecord(const uint8_t* bytes, uint32_t index)
{
    return bytes + MasksOffset + static_cast<size_t>(index) * MaskRecordSize;
}

// The sample and the table offsets are checked before any of these is called.
FileStatus CheckSamples(const uint8_t* bytes)
{
    for (uint32_t index = 0; index < SampleCount; ++index)
    {
        const uint8_t* record = bytes + SamplesOffset + index * SampleRecordSize;
        const uint32_t frame = record[0];
        const uint32_t shadow = record[3];
        if (frame >= FrameCount)
        {
            return FileStatus::Sample;
        }
        if (shadow != NoShadow && (shadow < FirstShadowMask || shadow >= MaskCount))
        {
            return FileStatus::Sample;
        }
    }
    return FileStatus::Ok;
}

// The blocks of the data, in table order, tile it: each starts where the one before ends and the
// last ends at `size`. `cursor` is the next block's offset, in 64 bits, so a block that wraps 32
// bits is a bounds error and not a short one.
FileStatus CheckBlock(uint64_t offset, uint64_t length, size_t size, uint64_t* cursor)
{
    if (offset > size || length > size - offset)
    {
        return FileStatus::Offset;
    }
    if (offset != *cursor)
    {
        return FileStatus::Layout;
    }
    *cursor = offset + length;
    return FileStatus::Ok;
}

FileStatus CheckRows(const uint8_t* data, uint32_t length, uint32_t width, uint32_t height)
{
    size_t position = 0;
    for (uint32_t row = 0; row < height; ++row)
    {
        RowReader reader(data + position, length - position, width);
        Run run;
        while (reader.Next(&run))
        {
        }
        if (!reader.Done())
        {
            return FileStatus::Rows;
        }
        position += reader.Used();
    }
    return position == length ? FileStatus::Ok : FileStatus::Rows;
}

FileStatus CheckFrames(const uint8_t* bytes, size_t size, uint64_t* cursor)
{
    for (uint32_t index = 0; index < FrameCount; ++index)
    {
        const uint8_t* record = FrameRecord(bytes, index);
        const int32_t x = LeSigned16(record);
        const int32_t y = LeSigned16(record + RecordYField);
        const uint32_t width = Le16(record + RecordWidthField);
        const uint32_t height = Le16(record + RecordHeightField);
        if (width < 1 || width > MaximumFrameSide || height < 1 || height > MaximumFrameSide ||
            x < FrameLeft || x + static_cast<int32_t>(width) > FrameRight || y < FrameTop ||
            y + static_cast<int32_t>(height) > FrameBottom)
        {
            return FileStatus::Frame;
        }
        const uint32_t offset = Le32(record + RecordOffsetField);
        const uint32_t length = Le32(record + FrameLengthField);
        FileStatus status = CheckBlock(offset, length, size, cursor);
        if (status != FileStatus::Ok)
        {
            return status;
        }
        status = CheckRows(bytes + offset, length, width, height);
        if (status != FileStatus::Ok)
        {
            return status;
        }
    }
    return FileStatus::Ok;
}

// Each mask has the one place and size its part has in the column (frame_file.h).
bool MaskFits(uint32_t index, int32_t x, int32_t y, uint32_t width, uint32_t height)
{
    if (index >= FirstShadowMask)
    {
        return x == ShadowX && y == ShadowY && width == ShadowWidth && height == ShadowHeight;
    }
    if (x != 0 || y != 0)
    {
        return false;
    }
    if (index == LeftCapMask || index == RightCapMask)
    {
        return width == CapWidth && height == CapHeight;
    }
    const uint32_t line = index == WordmarkMask ? WordmarkLine : StageLine;
    return width >= 1 && width <= MaximumMaskWidth && height == line;
}

FileStatus CheckMasks(const uint8_t* bytes, size_t size, uint64_t* cursor)
{
    for (uint32_t index = 0; index < MaskCount; ++index)
    {
        const uint8_t* record = MaskRecord(bytes, index);
        const int32_t x = LeSigned16(record);
        const int32_t y = LeSigned16(record + RecordYField);
        const uint32_t width = Le16(record + RecordWidthField);
        const uint32_t height = Le16(record + RecordHeightField);
        if (!MaskFits(index, x, y, width, height))
        {
            return FileStatus::Mask;
        }
        const FileStatus status = CheckBlock(Le32(record + RecordOffsetField),
                                             static_cast<uint64_t>(width) * height, size, cursor);
        if (status != FileStatus::Ok)
        {
            return status;
        }
    }
    return FileStatus::Ok;
}

} // namespace

const char* FileStatusName(FileStatus status)
{
    switch (status)
    {
    case FileStatus::Ok:
        return "ok";
    case FileStatus::Size:
        return "size";
    case FileStatus::Short:
        return "short";
    case FileStatus::Magic:
        return "magic";
    case FileStatus::Version:
        return "version";
    case FileStatus::Header:
        return "header";
    case FileStatus::Length:
        return "length";
    case FileStatus::Checksum:
        return "checksum";
    case FileStatus::Counts:
        return "counts";
    case FileStatus::Layout:
        return "layout";
    case FileStatus::Reserved:
        return "reserved";
    case FileStatus::Sample:
        return "sample";
    case FileStatus::Frame:
        return "frame";
    case FileStatus::Mask:
        return "mask";
    case FileStatus::Offset:
        return "offset";
    case FileStatus::Rows:
        return "rows";
    }
    return "unknown";
}

uint64_t FileChecksum(const uint8_t* bytes, size_t size)
{
    uint64_t hash = 0xCBF29CE484222325ULL;
    for (size_t index = ChecksumStart; index < size; ++index)
    {
        hash = (hash ^ bytes[index]) * 0x100000001B3ULL;
    }
    return hash;
}

RowReader::RowReader(const uint8_t* data, size_t size, uint32_t width)
    : m_data(data), m_size(size), m_width(width)
{
}

bool RowReader::Next(Run* run)
{
    if (m_failed || m_x == m_width)
    {
        return false;
    }
    if (m_position >= m_size)
    {
        m_failed = true;
        return false;
    }
    const uint8_t head = m_data[m_position];
    const auto kind = static_cast<RunKind>(head >> RunKindShift);
    const uint32_t length = (head & RunLengthMask) + 1U;
    const size_t payload = kind == RunKind::Mixed ? size_t{2} * length : 0;
    if (length > m_width - m_x || payload > m_size - m_position - 1)
    {
        m_failed = true;
        return false;
    }
    run->kind = kind;
    run->x = m_x;
    run->length = length;
    run->pairs = kind == RunKind::Mixed ? m_data + m_position + 1 : nullptr;
    m_position += 1 + payload;
    m_x += length;
    return true;
}

FileStatus FileView::Parse(const uint8_t* bytes, size_t size, FileView* view)
{
    *view = FileView();
    if (size > MaximumFileSize)
    {
        return FileStatus::Size;
    }
    if (bytes == nullptr || size < HeaderSize)
    {
        return FileStatus::Short;
    }
    if (bytes[0] != 'F' || bytes[1] != 'F' || bytes[2] != 'B' || bytes[3] != 'P')
    {
        return FileStatus::Magic;
    }
    if (Le16(bytes + 4) != FileVersion)
    {
        return FileStatus::Version;
    }
    if (Le16(bytes + 6) != HeaderSize || Le16(bytes + SampleMsField) != SampleMs ||
        Le16(bytes + BoxField) != BoxSize)
    {
        return FileStatus::Header;
    }
    if (Le32(bytes + FileSizeField) != size)
    {
        return FileStatus::Length;
    }
    if (Le64(bytes + ChecksumField) != FileChecksum(bytes, size))
    {
        return FileStatus::Checksum;
    }
    if (Le32(bytes + SampleCountField) != SampleCount ||
        Le32(bytes + FrameCountField) != FrameCount || Le32(bytes + MaskCountField) != MaskCount)
    {
        return FileStatus::Counts;
    }
    if (Le32(bytes + SamplesOffsetField) != SamplesOffset ||
        Le32(bytes + FramesOffsetField) != FramesOffset ||
        Le32(bytes + MasksOffsetField) != MasksOffset ||
        Le32(bytes + DataOffsetField) != DataOffset || size < DataOffset)
    {
        return FileStatus::Layout;
    }
    for (size_t index = ReservedField; index < HeaderSize; ++index)
    {
        if (bytes[index] != 0)
        {
            return FileStatus::Reserved;
        }
    }
    FileStatus status = CheckSamples(bytes);
    if (status != FileStatus::Ok)
    {
        return status;
    }
    uint64_t cursor = DataOffset;
    status = CheckFrames(bytes, size, &cursor);
    if (status == FileStatus::Ok)
    {
        status = CheckMasks(bytes, size, &cursor);
    }
    if (status == FileStatus::Ok && cursor != size)
    {
        status = FileStatus::Layout;
    }
    if (status == FileStatus::Ok)
    {
        view->m_bytes = bytes;
    }
    return status;
}

Sample FileView::SampleAt(uint32_t index) const
{
    if (m_bytes == nullptr || index >= SampleCount)
    {
        return {0, 0, 0, NoShadow};
    }
    const uint8_t* record = m_bytes + SamplesOffset + static_cast<size_t>(index) * SampleRecordSize;
    return {record[0], record[1], record[2], record[3]};
}

Frame FileView::FrameAt(uint32_t index) const
{
    if (m_bytes == nullptr || index >= FrameCount)
    {
        return {0, 0, 0, 0, nullptr, 0};
    }
    const uint8_t* record = FrameRecord(m_bytes, index);
    return {LeSigned16(record),
            LeSigned16(record + RecordYField),
            Le16(record + RecordWidthField),
            Le16(record + RecordHeightField),
            m_bytes + Le32(record + RecordOffsetField),
            Le32(record + FrameLengthField)};
}

Mask FileView::MaskAt(uint32_t index) const
{
    if (m_bytes == nullptr || index >= MaskCount)
    {
        return {0, 0, 0, 0, nullptr};
    }
    const uint8_t* record = MaskRecord(m_bytes, index);
    return {LeSigned16(record), LeSigned16(record + RecordYField), Le16(record + RecordWidthField),
            Le16(record + RecordHeightField), m_bytes + Le32(record + RecordOffsetField)};
}

bool FileView::ShadowOf(uint32_t sample, Mask* mask) const
{
    const Sample record = SampleAt(sample);
    if (record.shadow == NoShadow)
    {
        return false;
    }
    *mask = MaskAt(record.shadow);
    return mask->data != nullptr;
}

} // namespace FeatherOS::BootPicture
