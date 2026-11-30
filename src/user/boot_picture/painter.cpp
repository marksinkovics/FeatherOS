#include "user/boot_picture/painter.h"

#include "user/graphics/blend.h"

namespace FeatherOS::BootPicture
{

namespace
{

using Graphics::Div255;
using Graphics::MixPixel;

// Old frame, old shadow, new frame, new shadow.
constexpr uint32_t MaximumRects = 4;
static_assert(CapWidth == 2);

int32_t Min(int32_t a, int32_t b)
{
    return a < b ? a : b;
}

int32_t Max(int32_t a, int32_t b)
{
    return a > b ? a : b;
}

uint32_t ClampSample(uint32_t sample)
{
    return sample > LastSample ? LastSample : sample;
}

uint32_t StageIndex(Stage stage)
{
    const auto index = static_cast<uint32_t>(stage);
    return index < StageCount ? index : StageCount - 1;
}

// Where a sample's picture differs from the background: its frame, when it is visible, and its
// shadow. Both are the file's, which Parse checked, but the painter keeps to its own limits.
struct Fall
{
    Sample sample{};
    Frame frame{};
    Rect frame_rect{};
    Mask shadow{};
    Rect shadow_rect{};
};

Fall FallOf(const FileView& file, const Layout& layout, uint32_t index)
{
    Fall fall;
    fall.sample = file.SampleAt(index);
    if (fall.sample.opacity != 0)
    {
        const Frame frame = file.FrameAt(fall.sample.frame);
        if (frame.data != nullptr && frame.width >= 1 && frame.width <= MaximumFrameSide &&
            frame.height >= 1 && frame.height <= MaximumFrameSide)
        {
            fall.frame = frame;
            fall.frame_rect =
                Rect{layout.x + frame.x, layout.top + frame.y, static_cast<int32_t>(frame.width),
                     static_cast<int32_t>(frame.height)};
        }
    }
    Mask shadow{};
    if (file.ShadowOf(index, &shadow) && shadow.width >= 1 && shadow.width <= MaximumMaskWidth &&
        shadow.height >= 1 && shadow.height <= ShadowHeight)
    {
        fall.shadow = shadow;
        fall.shadow_rect =
            Rect{layout.x + shadow.x, layout.top + shadow.y, static_cast<int32_t>(shadow.width),
                 static_cast<int32_t>(shadow.height)};
    }
    return fall;
}

uint32_t AddInk(const Fall& fall, Rect* rects, uint32_t count)
{
    if (fall.frame.data != nullptr)
    {
        rects[count++] = fall.frame_rect;
    }
    if (fall.shadow.data != nullptr)
    {
        rects[count++] = fall.shadow_rect;
    }
    return count;
}

struct Span
{
    int32_t from;
    int32_t to;
};

} // namespace

struct Painter::Job
{
    enum class Part : uint8_t
    {
        Fall,
        Wordmark,
        Bar,
        Stage,
    };

    explicit Job(Part which) : part(which) {}

    Part part;
    // Fall: the sample's frame and shadow, and how far the frame's rows have been read.
    Fall fall;
    size_t position = 0;
    uint32_t next_row = 0;
    uint32_t loaded_row = 0;
    bool loaded = false;
    // Wordmark and stage line: the text's mask and place. The wordmark's opacity.
    Mask mask{};
    Rect mask_rect{};
    uint32_t opacity = 0;
    // Bar: the track's place and the bar's width in it.
    Rect track_rect{};
    uint32_t bar = 0;
    // The rectangle written so far.
    int32_t left = 0;
    int32_t top = 0;
    int32_t right = 0;
    int32_t bottom = 0;
    bool written = false;
};

Painter::Painter(const FileView& file, uint32_t width, uint32_t height)
    : m_file(file), m_layout(MakeLayout(width, height)),
      m_width(static_cast<int32_t>(width > MaximumScreenSide ? MaximumScreenSide : width)),
      m_height(static_cast<int32_t>(height > MaximumScreenSide ? MaximumScreenSide : height)),
      m_row{}, m_vane{}, m_shaft{}
{
}

void Painter::PaintAll(const State& state, Target& target)
{
    if (!m_file.Valid())
    {
        return;
    }
    PaintFall(nullptr, state, target);
    if (m_file.SampleAt(ClampSample(state.sample)).wordmark != 0)
    {
        PaintWordmark(state, target);
    }
    PaintBar(state, target);
    PaintStage(nullptr, state, target);
}

void Painter::PaintChange(const State& shown, const State& next, Target& target)
{
    if (!m_file.Valid())
    {
        return;
    }
    const Sample old_sample = m_file.SampleAt(ClampSample(shown.sample));
    const Sample new_sample = m_file.SampleAt(ClampSample(next.sample));
    if (old_sample.frame != new_sample.frame || old_sample.opacity != new_sample.opacity ||
        old_sample.shadow != new_sample.shadow)
    {
        PaintFall(&shown, next, target);
    }
    if (old_sample.wordmark != new_sample.wordmark)
    {
        PaintWordmark(next, target);
    }
    const auto track = static_cast<uint32_t>(m_layout.track_width);
    const uint32_t old_bar = shown.bar > track ? track : shown.bar;
    const uint32_t new_bar = next.bar > track ? track : next.bar;
    if (old_bar != new_bar)
    {
        PaintBar(next, target);
    }
    if (StageIndex(shown.stage) != StageIndex(next.stage))
    {
        PaintStage(&shown, next, target);
    }
}

void Painter::PaintFall(const State* shown, const State& next, Target& target)
{
    Job job(Job::Part::Fall);
    job.fall = FallOf(m_file, m_layout, ClampSample(next.sample));
    Rect rects[MaximumRects];
    uint32_t count = 0;
    if (shown != nullptr)
    {
        count = AddInk(FallOf(m_file, m_layout, ClampSample(shown->sample)), rects, count);
    }
    count = AddInk(job.fall, rects, count);
    PaintRects(job, rects, count, target);
}

void Painter::PaintWordmark(const State& next, Target& target)
{
    Job job(Job::Part::Wordmark);
    const uint32_t index = ClampSample(next.sample);
    job.opacity = m_file.SampleAt(index).wordmark;
    job.mask = m_file.MaskAt(WordmarkMask);
    if (job.mask.data == nullptr || job.mask.width < 1 || job.mask.width > MaximumMaskWidth ||
        job.mask.height != WordmarkLine)
    {
        return;
    }
    const auto width = static_cast<int32_t>(job.mask.width);
    job.mask_rect = Rect{FloorHalf(m_width - width), m_layout.top + WordmarkTop, width,
                         static_cast<int32_t>(WordmarkLine)};
    PaintRects(job, &job.mask_rect, 1, target);
}

void Painter::PaintBar(const State& next, Target& target)
{
    const int32_t width = m_layout.track_width;
    if (width <= 0)
    {
        return;
    }
    Job job(Job::Part::Bar);
    job.bar = next.bar > static_cast<uint32_t>(width) ? static_cast<uint32_t>(width) : next.bar;
    job.track_rect = Rect{FloorHalf(m_width - width), m_layout.top + TrackTop, width,
                          static_cast<int32_t>(TrackHeight)};
    PaintRects(job, &job.track_rect, 1, target);
}

void Painter::PaintStage(const State* shown, const State& next, Target& target)
{
    Job job(Job::Part::Stage);
    Rect rects[2];
    uint32_t count = 0;
    const uint32_t indexes[2] = {shown != nullptr ? StageIndex(shown->stage) : StageCount,
                                 StageIndex(next.stage)};
    for (uint32_t which = 0; which < 2; ++which)
    {
        if (indexes[which] >= StageCount)
        {
            continue;
        }
        const Mask mask = m_file.MaskAt(FirstStageMask + indexes[which]);
        if (mask.data == nullptr || mask.width < 1 || mask.width > MaximumMaskWidth ||
            mask.height != StageLine)
        {
            continue;
        }
        const auto width = static_cast<int32_t>(mask.width);
        rects[count] = Rect{FloorHalf(m_width - width), m_layout.top + StageTop, width,
                            static_cast<int32_t>(StageLine)};
        if (which == 1)
        {
            job.mask = mask;
            job.mask_rect = rects[count];
        }
        ++count;
    }
    PaintRects(job, rects, count, target);
}

// Paints every row of the union of `rects` that is on the screen, each pixel once.
void Painter::PaintRects(Job& job, const Rect* rects, uint32_t count, Target& target)
{
    int32_t first = m_height;
    int32_t last = 0;
    for (uint32_t index = 0; index < count; ++index)
    {
        first = Min(first, Max(rects[index].y, 0));
        last = Max(last, Min(rects[index].y + rects[index].height, m_height));
    }
    for (int32_t y = first; y < last; ++y)
    {
        Span spans[MaximumRects];
        uint32_t spans_count = 0;
        for (uint32_t index = 0; index < count; ++index)
        {
            const Rect& rect = rects[index];
            const int32_t from = Max(rect.x, 0);
            const int32_t to = Min(rect.x + rect.width, m_width);
            if (y < rect.y || y >= rect.y + rect.height || from >= to ||
                spans_count == MaximumRects)
            {
                continue;
            }
            uint32_t at = spans_count++;
            while (at > 0 && spans[at - 1].from > from)
            {
                spans[at] = spans[at - 1];
                --at;
            }
            spans[at] = Span{from, to};
        }
        uint32_t index = 0;
        while (index < spans_count)
        {
            Span run = spans[index++];
            while (index < spans_count && spans[index].from <= run.to)
            {
                run.to = Max(run.to, spans[index].to);
                ++index;
            }
            for (int32_t x = run.from; x < run.to;)
            {
                const int32_t chunk = Min(run.to - x, static_cast<int32_t>(RowCapacity));
                Compose(job, y, x, x + chunk);
                target.PutRow(x, y, m_row, static_cast<uint32_t>(chunk));
                if (!job.written)
                {
                    job.left = x;
                    job.top = y;
                    job.right = x + chunk;
                    job.bottom = y + 1;
                    job.written = true;
                }
                job.left = Min(job.left, x);
                job.right = Max(job.right, x + chunk);
                job.bottom = y + 1;
                x += chunk;
            }
        }
    }
    if (job.written)
    {
        target.Flush(job.left, job.top, static_cast<uint32_t>(job.right - job.left),
                     static_cast<uint32_t>(job.bottom - job.top));
    }
}

void Painter::Compose(Job& job, int32_t y, int32_t from, int32_t to)
{
    switch (job.part)
    {
    case Job::Part::Fall:
        ComposeFall(job, y, from, to);
        break;
    case Job::Part::Wordmark:
        ComposeWordmark(job, y, from, to);
        break;
    case Job::Part::Bar:
        ComposeBar(job, y, from, to);
        break;
    case Job::Part::Stage:
        ComposeStage(job, y, from, to);
        break;
    }
}

// The rows of a frame are runs with no index, so a row is found by reading those before it; the
// painter asks for rows in ascending order and each is read once.
bool Painter::LoadRow(Job& job, uint32_t row)
{
    const Frame& frame = job.fall.frame;
    if (job.loaded && job.loaded_row == row)
    {
        return true;
    }
    if (row < job.next_row || row >= frame.height)
    {
        return false;
    }
    while (job.next_row <= row)
    {
        const bool wanted = job.next_row == row;
        if (wanted)
        {
            for (uint32_t x = 0; x < frame.width; ++x)
            {
                m_vane[x] = 0;
                m_shaft[x] = 0;
            }
        }
        RowReader reader(frame.data + job.position, frame.length - job.position, frame.width);
        Run run;
        while (reader.Next(&run))
        {
            if (!wanted || run.kind == RunKind::Skip)
            {
                continue;
            }
            for (uint32_t i = 0; i < run.length; ++i)
            {
                switch (run.kind)
                {
                case RunKind::Vane:
                    m_vane[run.x + i] = 255;
                    break;
                case RunKind::Shaft:
                    m_shaft[run.x + i] = 255;
                    break;
                case RunKind::Mixed:
                {
                    const uint8_t* pair = run.pairs + size_t{2} * i;
                    m_vane[run.x + i] = pair[0];
                    m_shaft[run.x + i] = pair[1];
                    break;
                }
                case RunKind::Skip:
                    break;
                }
            }
        }
        if (!reader.Done())
        {
            job.next_row = frame.height;
            job.loaded = false;
            return false;
        }
        job.position += reader.Used();
        ++job.next_row;
    }
    job.loaded = true;
    job.loaded_row = row;
    return true;
}

// Background, the frame's vane and shaft with MixPixel, the group opacity (`bfade`; `.bdrop`'s
// opacity covers the feather only: `.bshadow` is its sibling) over the background, then the
// shadow, painted over the feather because it comes later in `.bfall`.
void Painter::ComposeFall(Job& job, int32_t y, int32_t from, int32_t to)
{
    const Fall& fall = job.fall;
    const Rect& frame_rect = fall.frame_rect;
    const bool in_frame = fall.frame.data != nullptr && y >= frame_rect.y &&
                          y < frame_rect.y + frame_rect.height &&
                          LoadRow(job, static_cast<uint32_t>(y - frame_rect.y));
    const bool in_shadow = fall.shadow.data != nullptr && y >= fall.shadow_rect.y &&
                           y < fall.shadow_rect.y + fall.shadow_rect.height;
    const uint32_t opacity = fall.sample.opacity;
    for (int32_t x = from; x < to; ++x)
    {
        uint32_t pixel = BackgroundColor;
        if (in_frame && x >= frame_rect.x && x < frame_rect.x + frame_rect.width)
        {
            const auto column = static_cast<uint32_t>(x - frame_rect.x);
            const uint32_t vane = m_vane[column];
            const uint32_t shaft = m_shaft[column];
            if ((vane | shaft) != 0)
            {
                uint32_t color = BackgroundColor;
                if (vane != 0)
                {
                    color = MixPixel(color, VaneColor, vane);
                }
                if (shaft != 0)
                {
                    color = MixPixel(color, ShaftColor, shaft);
                }
                pixel = opacity == 255 ? color : MixPixel(BackgroundColor, color, opacity);
            }
        }
        if (in_shadow && x >= fall.shadow_rect.x && x < fall.shadow_rect.x + fall.shadow_rect.width)
        {
            const size_t at = static_cast<size_t>(y - fall.shadow_rect.y) * fall.shadow.width +
                              static_cast<size_t>(x - fall.shadow_rect.x);
            const uint32_t coverage = fall.shadow.data[at];
            if (coverage != 0)
            {
                pixel = MixPixel(pixel, ShadowColor, coverage);
            }
        }
        m_row[x - from] = pixel;
    }
}

// `.b-wm{opacity:0;animation:fadeIn .4s 1.9s linear}` on the text's alpha.
void Painter::ComposeWordmark(const Job& job, int32_t y, int32_t from, int32_t to)
{
    const Rect& rect = job.mask_rect;
    const uint8_t* line = job.mask.data + static_cast<size_t>(y - rect.y) * job.mask.width;
    for (int32_t x = from; x < to; ++x)
    {
        const uint32_t alpha = Div255(line[x - rect.x] * job.opacity);
        m_row[x - from] =
            alpha == 0 ? BackgroundColor : MixPixel(BackgroundColor, WordmarkColor, alpha);
    }
}

// `#bpbar{background:#2a3341;border-radius:2px;overflow:hidden}`: the radius is cut to 1.5 px, so
// the track's two ends are the caps in the file; `overflow:hidden` clips `#bpbar i` by the same
// shape, so the bar is mixed over the track with the cap's coverage again.
void Painter::ComposeBar(const Job& job, int32_t y, int32_t from, int32_t to)
{
    const Rect& rect = job.track_rect;
    const auto row = static_cast<uint32_t>(y - rect.y);
    const Mask left = m_file.MaskAt(LeftCapMask);
    const Mask right = m_file.MaskAt(RightCapMask);
    const bool caps = left.data != nullptr && right.data != nullptr && left.width == CapWidth &&
                      right.width == CapWidth && left.height == CapHeight &&
                      right.height == CapHeight;
    for (int32_t x = from; x < to; ++x)
    {
        const auto column = static_cast<uint32_t>(x - rect.x);
        const auto from_right = static_cast<uint32_t>(rect.width - 1) - column;
        uint32_t coverage = 255;
        if (caps && column < CapWidth && column <= from_right)
        {
            coverage = left.data[row * CapWidth + column];
        }
        else if (caps && from_right < CapWidth)
        {
            coverage = right.data[row * CapWidth + (CapWidth - 1 - from_right)];
        }
        uint32_t pixel = MixPixel(BackgroundColor, TrackColor, coverage);
        if (column < job.bar)
        {
            pixel = MixPixel(pixel, BarColor, coverage);
        }
        m_row[x - from] = pixel;
    }
}

void Painter::ComposeStage(const Job& job, int32_t y, int32_t from, int32_t to)
{
    const Rect& rect = job.mask_rect;
    const bool in_row = job.mask.data != nullptr && y >= rect.y && y < rect.y + rect.height;
    for (int32_t x = from; x < to; ++x)
    {
        uint32_t pixel = BackgroundColor;
        if (in_row && x >= rect.x && x < rect.x + rect.width)
        {
            const uint32_t alpha = job.mask.data[static_cast<size_t>(y - rect.y) * job.mask.width +
                                                 static_cast<size_t>(x - rect.x)];
            if (alpha != 0)
            {
                pixel = MixPixel(BackgroundColor, StageColor, alpha);
            }
        }
        m_row[x - from] = pixel;
    }
}

} // namespace FeatherOS::BootPicture
