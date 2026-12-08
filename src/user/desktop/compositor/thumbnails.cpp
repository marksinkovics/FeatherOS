#include "user/desktop/compositor/thumbnails.h"

#include "user/graphics/canvas.h"

#include <algorithm>
#include <utility>

namespace FeatherOS::Desktop
{

namespace
{

using Graphics::Canvas;
using Graphics::PixelFormat;
using Graphics::Rectangle;
using Graphics::Surface;

constexpr int64_t Never = INT64_MIN / 4;

int64_t HalfUp(int64_t numerator, int64_t denominator)
{
    return (2 * numerator + denominator) / (2 * denominator);
}

int64_t Larger(int64_t a, int64_t b)
{
    return a > b ? a : b;
}

int64_t Smaller(int64_t a, int64_t b)
{
    return a < b ? a : b;
}

int64_t CeilDiv(int64_t numerator, int64_t denominator)
{
    return (numerator + denominator - 1) / denominator;
}

uint64_t BytesOf(const Wm::Size& size)
{
    return static_cast<uint64_t>(size.width) * static_cast<uint64_t>(size.height) * 4;
}

// What reading `dest_rows` rows or `dest_columns` columns of a scaled draw can touch in the source
// along one axis: a destination pixel covers at most one pixel more than the ratio.
int64_t SourceSpan(int64_t dest_count, int64_t dest_size, int64_t source_size)
{
    return Smaller(source_size, CeilDiv(dest_count * source_size, dest_size) + 1);
}

int64_t TileCost(int64_t rows, int64_t columns, int64_t dest_width, int64_t dest_height,
                 int64_t source_width, int64_t source_height)
{
    return SourceSpan(rows, dest_height, source_height) *
           SourceSpan(columns, dest_width, source_width);
}

// The next piece of a scaled draw that reads at most `allowance` source pixels (one destination
// pixel at least): whole rows while a row fits, else a run of columns of one row.
struct Cursor
{
    int32_t row = 0;
    int32_t column = 0;
};

bool NextTile(Cursor* cursor, int32_t dest_width, int32_t dest_height, int32_t source_width,
              int32_t source_height, int64_t allowance, Rectangle* tile, int64_t* cost)
{
    if (cursor->row >= dest_height)
    {
        return false;
    }
    const int64_t left_rows = dest_height - cursor->row;
    if (cursor->column == 0)
    {
        const int64_t columns = SourceSpan(dest_width, dest_width, source_width);
        const int64_t allowed_rows = allowance / columns;
        int64_t rows = 1;
        if (allowed_rows >= source_height)
        {
            rows = left_rows;
        }
        else if (allowed_rows > 1)
        {
            rows = Larger(1, (allowed_rows - 1) * dest_height / source_height);
        }
        if (rows > 1 || TileCost(1, dest_width, dest_width, dest_height, source_width,
                                 source_height) <= allowance)
        {
            rows = Smaller(rows, left_rows);
            *tile = {0, cursor->row, dest_width, static_cast<int32_t>(rows)};
            *cost =
                TileCost(rows, dest_width, dest_width, dest_height, source_width, source_height);
            cursor->row += static_cast<int32_t>(rows);
            return true;
        }
    }
    const int64_t per_column_rows = SourceSpan(1, dest_height, source_height);
    const int64_t allowed_columns = allowance / per_column_rows;
    int64_t columns = 1;
    if (allowed_columns > 1)
    {
        columns = Larger(1, (allowed_columns - 1) * dest_width / source_width);
    }
    columns = Smaller(columns, dest_width - cursor->column);
    *tile = {cursor->column, cursor->row, static_cast<int32_t>(columns), 1};
    *cost = TileCost(1, columns, dest_width, dest_height, source_width, source_height);
    cursor->column += static_cast<int32_t>(columns);
    if (cursor->column >= dest_width)
    {
        cursor->column = 0;
        ++cursor->row;
    }
    return true;
}

} // namespace

ThumbnailLayout LayoutThumbnail(Wm::Size frame, Wm::Size box, const Wm::FrameStyle& style)
{
    ThumbnailLayout layout;
    if (frame.width <= 0 || frame.height <= 0 || box.width <= 0 || box.height <= 0)
    {
        return layout;
    }
    const int64_t fw = frame.width;
    const int64_t fh = frame.height;
    const int64_t mw = box.width;
    const int64_t mh = box.height;
    int64_t tw = fw;
    int64_t th = fh;
    if (fw > mw || fh > mh)
    {
        if (mw * fh <= mh * fw)
        {
            tw = mw;
            th = Larger(1, HalfUp(fh * mw, fw));
        }
        else
        {
            th = mh;
            tw = Larger(1, HalfUp(fw * mh, fh));
        }
    }
    layout.size = {static_cast<int32_t>(tw), static_cast<int32_t>(th)};
    const auto across = [&](int64_t value) { return HalfUp(value * tw, fw); };
    const auto down = [&](int64_t value) { return HalfUp(value * th, fh); };
    const Wm::Rectangle area = Wm::ContentRect(frame, style);
    layout.strip_rows = static_cast<int32_t>(Smaller(fh, Larger(0, area.y)));
    layout.strip = {0, 0, static_cast<int32_t>(tw), static_cast<int32_t>(down(layout.strip_rows))};
    if (area.width > 0 && area.height > 0)
    {
        const int64_t left = across(area.x);
        const int64_t top = down(area.y);
        layout.content = {
            static_cast<int32_t>(left), static_cast<int32_t>(top),
            static_cast<int32_t>(across(static_cast<int64_t>(area.x) + area.width) - left),
            static_cast<int32_t>(down(static_cast<int64_t>(area.y) + area.height) - top)};
    }
    return layout;
}

struct Thumbnails::Entry
{
    ThumbnailSpec spec;
    ThumbnailLayout layout;
    uint64_t strip_bytes = 0;
    bool admitted = false;
    bool dirty = true;
    // The size of the buffer the window last committed, and how many jobs a commit of that size
    // dropped since the last finished picture.
    Wm::Size buffer{0, 0};
    int commit_drops = 0;
    int64_t started = Never;
    std::unique_ptr<Surface> finished;
};

struct Thumbnails::Job
{
    enum class Phase : uint8_t
    {
        Paint,
        ScaleStrip,
        ScaleContent,
    };

    SurfaceId window = 0;
    NodeId content = 0;
    // The look is the job's own copy: the picture is the one the job began with.
    FrameLook look;
    ThumbnailLayout layout;
    std::unique_ptr<Surface> work;
    std::unique_ptr<Surface> strip;
    Phase phase = Phase::Paint;
    int32_t paint_row = 0;
    Cursor cursor;
};

Thumbnails::Thumbnails() = default;
Thumbnails::~Thumbnails() = default;

Thumbnails::Entry* Thumbnails::Find(SurfaceId window) const
{
    for (const auto& entry : m_entries)
    {
        if (entry->spec.window == window)
        {
            return entry.get();
        }
    }
    return nullptr;
}

namespace
{

bool SameSpec(const ThumbnailSpec& a, const ThumbnailSpec& b)
{
    return a.content == b.content && a.box == b.box && a.look.SameAs(b.look) &&
           a.look.theme.desk == b.look.theme.desk;
}

} // namespace

void Thumbnails::Set(const std::vector<ThumbnailSpec>& specs)
{
    if (m_job != nullptr && std::none_of(specs.begin(), specs.end(), [&](const ThumbnailSpec& spec)
                                         { return spec.window == m_job->window; }))
    {
        DropJob(false);
    }
    std::vector<std::unique_ptr<Entry>> next;
    for (const ThumbnailSpec& wanted : specs)
    {
        if (wanted.window == 0 ||
            std::any_of(next.begin(), next.end(), [&](const std::unique_ptr<Entry>& entry)
                        { return entry->spec.window == wanted.window; }))
        {
            continue;
        }
        ThumbnailSpec spec = wanted;
        spec.look.buffer = {0, 0};
        spec.look.focused = false;
        spec.look.hovered = Wm::Part::None;
        spec.look.pressed = Wm::Part::None;
        std::unique_ptr<Entry> entry;
        for (auto& old : m_entries)
        {
            if (old != nullptr && old->spec.window == spec.window)
            {
                entry = std::move(old);
                break;
            }
        }
        if (entry == nullptr)
        {
            entry = std::make_unique<Entry>();
            entry->spec = spec;
            entry->buffer = wanted.look.buffer;
        }
        else if (!SameSpec(entry->spec, spec))
        {
            if (m_job != nullptr && m_job->window == spec.window)
            {
                DropJob(true);
            }
            entry->spec = spec;
            entry->dirty = true;
        }
        next.push_back(std::move(entry));
    }
    m_entries = std::move(next);
    Admit();
}

void Thumbnails::Admit()
{
    uint64_t total = 0;
    uint64_t reserve = 0;
    size_t count = 0;
    for (auto& entry : m_entries)
    {
        entry->layout =
            LayoutThumbnail(entry->spec.look.frame, entry->spec.box, entry->spec.look.style);
        entry->strip_bytes = BytesOf({entry->spec.look.frame.width, entry->layout.strip_rows});
        bool admit = entry->layout.size.width > 0 && count < MaximumThumbnails;
        if (admit)
        {
            const uint64_t bytes = BytesOf(entry->layout.size);
            const uint64_t finished = entry->finished != nullptr
                                          ? static_cast<uint64_t>(entry->finished->Width()) *
                                                static_cast<uint64_t>(entry->finished->Height()) * 4
                                          : 0;
            const uint64_t next_total = total + std::max(bytes, finished);
            const uint64_t next_reserve = std::max(reserve, bytes + entry->strip_bytes);
            if (next_total + next_reserve <= MaximumThumbnailBytes)
            {
                total = next_total;
                reserve = next_reserve;
                ++count;
            }
            else
            {
                admit = false;
            }
        }
        if (!admit)
        {
            if (m_job != nullptr && m_job->window == entry->spec.window)
            {
                DropJob(false);
            }
            entry->finished.reset();
            entry->dirty = true;
        }
        entry->admitted = admit;
    }
}

bool Thumbnails::Admitted(SurfaceId window) const
{
    const Entry* entry = Find(window);
    return entry != nullptr && entry->admitted;
}

const Graphics::Surface* Thumbnails::Finished(SurfaceId window) const
{
    const Entry* entry = Find(window);
    return entry == nullptr ? nullptr : entry->finished.get();
}

Wm::Size Thumbnails::SizeOf(SurfaceId window) const
{
    const Entry* entry = Find(window);
    return entry != nullptr && entry->admitted ? entry->layout.size : Wm::Size{0, 0};
}

// A commit of a new size drops the job, as does the first same-size commit after a picture was
// finished; a job that was dropped once already, or has no picture to fall back on, goes on over
// the newer content so that a window that commits at every frame still gets pictures. It may then
// finish with slices of two commits, and the entry stays dirty so that the next job, which starts
// after the interval, draws one commit alone.
void Thumbnails::Touch(SurfaceId window, Wm::Size buffer)
{
    Entry* entry = Find(window);
    if (entry == nullptr)
    {
        return;
    }
    const bool resized = !(buffer == entry->buffer);
    entry->buffer = buffer;
    entry->dirty = true;
    if (m_job == nullptr || m_job->window != window)
    {
        return;
    }
    if (!resized && (entry->finished == nullptr || entry->commit_drops > 0))
    {
        return;
    }
    if (!resized)
    {
        ++entry->commit_drops;
    }
    DropJob(true);
}

void Thumbnails::Gone(SurfaceId window)
{
    if (m_job != nullptr && m_job->window == window)
    {
        DropJob(false);
    }
    m_entries.erase(std::remove_if(m_entries.begin(), m_entries.end(),
                                   [&](const std::unique_ptr<Entry>& entry)
                                   { return entry->spec.window == window; }),
                    m_entries.end());
    m_finished.erase(std::remove(m_finished.begin(), m_finished.end(), window), m_finished.end());
    Admit();
}

void Thumbnails::DropJob(bool keep_dirty)
{
    if (m_job == nullptr)
    {
        return;
    }
    ++m_dropped;
    if (!keep_dirty)
    {
        Entry* entry = Find(m_job->window);
        if (entry != nullptr)
        {
            entry->dirty = false;
        }
    }
    m_job.reset();
}

void Thumbnails::StartJob(Entry* entry, int64_t now)
{
    auto job = std::make_unique<Job>();
    job->window = entry->spec.window;
    job->content = entry->spec.content;
    job->look = entry->spec.look;
    job->layout = entry->layout;
    job->work = std::make_unique<Surface>(job->layout.size.width, job->layout.size.height,
                                          PixelFormat::Xrgb);
    job->strip =
        std::make_unique<Surface>(job->look.frame.width, job->layout.strip_rows, PixelFormat::Xrgb);
    if (!job->work->Valid() || (job->layout.strip_rows > 0 && !job->strip->Valid()))
    {
        // No memory: nothing to draw until something changes.
        entry->dirty = false;
        entry->started = now;
        return;
    }
    job->work->Fill(job->look.theme.surface & Graphics::ColorMask);
    if (job->strip->Valid())
    {
        job->strip->Fill(job->look.theme.desk & Graphics::ColorMask);
    }
    entry->dirty = false;
    entry->started = now;
    ++m_started;
    m_job = std::move(job);
}

int64_t Thumbnails::Step(const Scene& scene, int64_t allowance)
{
    Job& job = *m_job;
    switch (job.phase)
    {
    case Job::Phase::Paint:
    {
        const int32_t width = job.look.frame.width;
        const int32_t rows = job.layout.strip_rows;
        if (rows <= 0 || job.paint_row >= rows)
        {
            job.phase = Job::Phase::ScaleStrip;
            return 1;
        }
        const auto band = static_cast<int32_t>(
            std::min<int64_t>(rows - job.paint_row, Larger(1, allowance / width)));
        Canvas canvas(*job.strip);
        canvas.ClipTo({0, job.paint_row, width, band});
        FramePainter(job.look).Paint(canvas);
        job.paint_row += band;
        return static_cast<int64_t>(band) * width;
    }
    case Job::Phase::ScaleStrip:
    {
        const Rectangle& to = job.layout.strip;
        Rectangle tile{0, 0, 0, 0};
        int64_t cost = 0;
        if (to.width <= 0 || to.height <= 0 ||
            !NextTile(&job.cursor, to.width, to.height, job.look.frame.width, job.layout.strip_rows,
                      allowance, &tile, &cost))
        {
            job.phase = Job::Phase::ScaleContent;
            job.cursor = Cursor();
            job.strip.reset();
            return 1;
        }
        Canvas canvas(*job.work);
        canvas.ClipTo({to.x + tile.x, to.y + tile.y, tile.width, tile.height});
        canvas.DrawSurfaceScaled(*job.strip, to);
        return cost;
    }
    case Job::Phase::ScaleContent:
    {
        const Rectangle& to = job.layout.content;
        const Rectangle area = Wm::ContentRect(job.look.frame, job.look.style);
        Rectangle tile{0, 0, 0, 0};
        int64_t cost = 0;
        if (to.width <= 0 || to.height <= 0 ||
            !NextTile(&job.cursor, to.width, to.height, area.width, area.height, allowance, &tile,
                      &cost))
        {
            Entry* entry = Find(job.window);
            if (entry != nullptr)
            {
                entry->commit_drops = 0;
                entry->finished = std::move(job.work);
                m_finished.push_back(job.window);
            }
            m_job.reset();
            return 1;
        }
        const Rectangle clip{to.x + tile.x, to.y + tile.y, tile.width, tile.height};
        if (!scene.DrawScaled(job.content, to, clip, job.work.get()))
        {
            // The window has no buffer now: nothing is shown until it commits again.
            DropJob(false);
            return 1;
        }
        return cost;
    }
    }
    return 1;
}

void Thumbnails::Advance(const Scene& scene, int64_t now, int64_t budget)
{
    m_now = std::max(m_now, now);
    m_work = 0;
    int64_t left = budget;
    while (left > 0)
    {
        if (m_job == nullptr)
        {
            Entry* next = nullptr;
            for (const auto& entry : m_entries)
            {
                if (entry->admitted && entry->dirty &&
                    m_now - entry->started >= ThumbnailInterval &&
                    (next == nullptr || entry->started < next->started))
                {
                    next = entry.get();
                }
            }
            if (next == nullptr)
            {
                break;
            }
            StartJob(next, m_now);
            m_work += ThumbnailJobCharge;
            left -= ThumbnailJobCharge;
            continue;
        }
        const Entry* entry = Find(m_job->window);
        if (entry == nullptr || !entry->admitted)
        {
            DropJob(false);
            continue;
        }
        const int64_t charge = Step(scene, left);
        m_work += charge;
        left -= std::max<int64_t>(charge, 1);
    }
}

std::vector<SurfaceId> Thumbnails::TakeFinished()
{
    std::vector<SurfaceId> taken;
    taken.swap(m_finished);
    return taken;
}

bool Thumbnails::Working(int64_t now) const
{
    if (m_job != nullptr)
    {
        return true;
    }
    for (const auto& entry : m_entries)
    {
        if (entry->admitted && entry->dirty && now - entry->started >= ThumbnailInterval)
        {
            return true;
        }
    }
    return false;
}

int64_t Thumbnails::NextWake(int64_t now) const
{
    int64_t next = -1;
    for (const auto& entry : m_entries)
    {
        if (!entry->admitted || !entry->dirty)
        {
            continue;
        }
        const int64_t due = entry->started + ThumbnailInterval;
        if (due > now && (next < 0 || due < next))
        {
            next = due;
        }
    }
    return next;
}

bool Thumbnails::Pending() const
{
    if (m_job != nullptr)
    {
        return true;
    }
    return std::any_of(m_entries.begin(), m_entries.end(), [](const std::unique_ptr<Entry>& entry)
                       { return entry->admitted && entry->dirty; });
}

uint64_t Thumbnails::Bytes() const
{
    uint64_t total = 0;
    for (const auto& entry : m_entries)
    {
        if (entry->finished != nullptr)
        {
            total += BytesOf({entry->finished->Width(), entry->finished->Height()});
        }
    }
    if (m_job != nullptr)
    {
        total += BytesOf({m_job->work->Width(), m_job->work->Height()});
        if (m_job->strip != nullptr && m_job->strip->Valid())
        {
            total += BytesOf({m_job->strip->Width(), m_job->strip->Height()});
        }
    }
    return total;
}

int64_t Thumbnails::LastWork() const
{
    return m_work;
}

size_t Thumbnails::Count() const
{
    return static_cast<size_t>(std::count_if(m_entries.begin(), m_entries.end(),
                                             [](const std::unique_ptr<Entry>& entry)
                                             { return entry->admitted; }));
}

uint64_t Thumbnails::JobsStarted() const
{
    return m_started;
}

uint64_t Thumbnails::JobsDropped() const
{
    return m_dropped;
}

} // namespace FeatherOS::Desktop
