#include "layout.h"

#include <algorithm>

namespace FeatherOS::Text
{

namespace
{

constexpr size_t BatchSize = 32;
constexpr size_t KeptAtEnd = 8;
constexpr char32_t Bullet = 0x2022;
constexpr char32_t HorizontalEllipsis = 0x2026;

int32_t Saturate(int64_t value)
{
    return value > INT32_MAX ? INT32_MAX
                             : (value < INT32_MIN ? INT32_MIN : static_cast<int32_t>(value));
}

} // namespace

size_t NextLineStart(std::string_view text, size_t start, int32_t width, bool hard_breaks,
                     const FontSet& fonts, const Style& style, Policy policy,
                     std::vector<Cluster>* collect, uint64_t* work, bool leading_spaces_stay)
{
    const bool limited = width != Unbounded;
    const int64_t limit = width < 0 ? 0 : width;
    const size_t base = collect != nullptr ? collect->size() : 0;
    Cluster batch[BatchSize];
    int64_t pen = 0;
    size_t after_space = SIZE_MAX;
    bool word_seen = false;
    size_t stop = text.size();
    size_t at = start;
    bool done = false;
    while (!done && at < text.size())
    {
        const size_t count = Shape(text, at, fonts, style, batch, BatchSize, policy);
        for (size_t index = 0; index < count && !done; ++index)
        {
            const Cluster& cluster = batch[index];
            ++*work;
            if (hard_breaks && text[cluster.offset] == '\n')
            {
                stop = size_t{cluster.offset} + 1;
                done = true;
                break;
            }
            const bool space = (cluster.flags & ClusterFlag::Space) != 0;
            if (limited && pen + cluster.advance - KerningOf(fonts, cluster) > limit &&
                cluster.offset > start && !space)
            {
                stop = after_space != SIZE_MAX ? after_space : size_t{cluster.offset};
                done = true;
                break;
            }
            if (collect != nullptr)
            {
                collect->push_back(cluster);
            }
            pen += cluster.advance;
            if (space)
            {
                if (word_seen || !leading_spaces_stay)
                {
                    after_space = size_t{cluster.offset} + cluster.length;
                }
            }
            else
            {
                word_seen = true;
            }
        }
        if (count == 0)
        {
            break;
        }
        at = size_t{batch[count - 1].offset} + batch[count - 1].length;
    }
    if (collect != nullptr)
    {
        while (collect->size() > base && collect->back().offset >= stop)
        {
            collect->pop_back();
        }
        if (collect->size() > base)
        {
            Cluster& last = collect->back();
            last.advance = static_cast<int16_t>(last.advance - KerningOf(fonts, last));
        }
    }
    return stop;
}

bool LineBeginsAt(std::string_view text, size_t next, size_t current, bool hard_breaks)
{
    return next < text.size() ||
           (next == text.size() && next > current && hard_breaks && text.back() == '\n');
}

void Layout::Set(std::string_view text, const FontSet& fonts, const Style& style,
                 const Options& options)
{
    m_text.assign(text.data(), text.size());
    m_options = options;
    m_fonts = fonts;
    m_style = style;
    Build();
}

void Layout::Set(const Foreign& text, const FontSet& fonts, const Style& style, Options options)
{
    options.policy = Policy::Untrusted;
    Set(text.Bytes(), fonts, style, options);
}

bool Layout::HardBreaks() const
{
    return m_options.wrap && m_options.policy != Policy::Untrusted && !m_options.protect;
}

void Layout::Build()
{
    m_clusters.clear();
    m_lines.clear();
    m_work = 0;
    m_hidden_begin = 0;
    m_hidden_end = 0;
    m_line_height = m_fonts.LineHeight();
    m_space = 0;
    uint32_t record = 0;
    if (m_fonts.Count() != 0 && m_fonts.Primary().Locate(U' ', &record))
    {
        m_space = m_fonts.Primary().View().GlyphAt(record).advance;
    }
    const bool wrapping = m_options.wrap && !m_options.protect;
    const bool hard = HardBreaks();
    const std::string_view text = m_text;
    size_t start = 0;
    for (;;)
    {
        Line line{static_cast<uint32_t>(m_clusters.size()), 0, static_cast<uint32_t>(start), 0};
        const size_t stop = NextLineStart(text, start, wrapping ? m_options.width : Unbounded, hard,
                                          m_fonts, m_style, m_options.policy, &m_clusters, &m_work,
                                          m_options.leading_spaces_stay);
        line.count = static_cast<uint32_t>(m_clusters.size() - line.first);
        line.stop = static_cast<uint32_t>(stop);
        m_lines.push_back(line);
        if (!wrapping || !LineBeginsAt(text, stop, start, hard))
        {
            break;
        }
        start = stop;
    }
    if (m_options.protect && m_fonts.Count() != 0)
    {
        uint32_t bullet = 0;
        const bool found = m_fonts.Primary().Locate(Bullet, &bullet);
        const Glyph glyph = m_fonts.Primary().View().GlyphAt(found ? bullet : 0);
        for (Cluster& cluster : m_clusters)
        {
            cluster.glyph = found ? static_cast<uint16_t>(bullet) : 0;
            cluster.advance = static_cast<int16_t>(glyph.advance);
            cluster.flags = static_cast<uint8_t>(cluster.flags & ~ClusterFlag::FontMask);
        }
    }
    if (!m_options.wrap && !m_options.protect && m_options.width != Unbounded &&
        m_options.overflow != Overflow::Clip &&
        TotalAdvance(m_clusters.data(), m_clusters.size()) > m_options.width)
    {
        if (m_options.overflow == Overflow::EllipsisEnd)
        {
            CutEnd(m_options.width);
        }
        else
        {
            CutMiddle(m_options.width);
        }
    }
}

std::vector<Cluster> Layout::Dots() const
{
    uint32_t record = 0;
    const bool has_ellipsis =
        m_fonts.Count() != 0 && m_fonts.Primary().Locate(HorizontalEllipsis, &record);
    const std::string_view dots = has_ellipsis ? std::string_view("\xE2\x80\xA6") : "...";
    std::vector<Cluster> clusters(dots.size());
    clusters.resize(Shape(dots, 0, m_fonts, m_style, clusters.data(), clusters.size()));
    for (Cluster& cluster : clusters)
    {
        cluster.flags |= ClusterFlag::Synthetic;
        cluster.length = 0;
    }
    return clusters;
}

void Layout::Splice(size_t prefix, size_t suffix, const std::vector<Cluster>& dots)
{
    std::vector<Cluster> result(m_clusters.begin(),
                                m_clusters.begin() + static_cast<std::ptrdiff_t>(prefix));
    const size_t hidden_begin =
        prefix < m_clusters.size() ? m_clusters[prefix].offset : m_text.size();
    const size_t suffix_begin = m_clusters.size() - suffix;
    const size_t hidden_end = suffix == 0 ? m_text.size() : m_clusters[suffix_begin].offset;
    if (prefix > 0)
    {
        Cluster& last = result.back();
        last.advance = static_cast<int16_t>(last.advance - KerningOf(m_fonts, last));
    }
    for (Cluster cluster : dots)
    {
        cluster.offset = static_cast<uint32_t>(hidden_begin);
        result.push_back(cluster);
    }
    result.insert(result.end(), m_clusters.begin() + static_cast<std::ptrdiff_t>(suffix_begin),
                  m_clusters.end());
    m_clusters = std::move(result);
    m_hidden_begin = static_cast<uint32_t>(hidden_begin);
    m_hidden_end = static_cast<uint32_t>(hidden_end);
    m_lines[0].count = static_cast<uint32_t>(m_clusters.size());
}

// A cut text keeps the clusters that leave room for the ellipsis; when not even the ellipsis fits,
// nothing is drawn.
void Layout::CutEnd(int32_t width)
{
    const std::vector<Cluster> dots = Dots();
    const int64_t dots_width = TotalAdvance(dots.data(), dots.size());
    int64_t used = 0;
    bool found = false;
    size_t prefix = 0;
    for (size_t index = 0; index < m_clusters.size(); ++index)
    {
        const int64_t kept =
            index > 0 ? used - KerningOf(m_fonts, m_clusters[index - 1]) : int64_t{0};
        if (kept + dots_width <= width)
        {
            prefix = index;
            found = true;
        }
        used += m_clusters[index].advance;
    }
    if (!found)
    {
        m_hidden_begin = 0;
        m_hidden_end = static_cast<uint32_t>(m_text.size());
        m_clusters.clear();
        m_lines[0].count = 0;
        return;
    }
    Splice(prefix, 0, dots);
}

// The last eight clusters stay (a file name's extension), fewer when the ellipsis would not fit
// with them.
void Layout::CutMiddle(int32_t width)
{
    const std::vector<Cluster> dots = Dots();
    const int64_t dots_width = TotalAdvance(dots.data(), dots.size());
    const size_t count = m_clusters.size();
    size_t suffix = std::min(KeptAtEnd, count);
    int64_t suffix_width = 0;
    for (size_t index = count - suffix; index < count; ++index)
    {
        suffix_width += m_clusters[index].advance;
    }
    while (suffix > 0 && dots_width + suffix_width > width)
    {
        suffix_width -= m_clusters[count - suffix].advance;
        --suffix;
    }
    if (dots_width + suffix_width > width)
    {
        m_hidden_begin = 0;
        m_hidden_end = static_cast<uint32_t>(m_text.size());
        m_clusters.clear();
        m_lines[0].count = 0;
        return;
    }
    size_t prefix = 0;
    int64_t used = 0;
    while (prefix + suffix < count && used + m_clusters[prefix].advance -
                                              KerningOf(m_fonts, m_clusters[prefix]) + dots_width +
                                              suffix_width <=
                                          width)
    {
        used += m_clusters[prefix].advance;
        ++prefix;
    }
    Splice(prefix, suffix, dots);
}

const std::string& Layout::Text() const
{
    return m_text;
}

const Layout::Options& Layout::GetOptions() const
{
    return m_options;
}

Size Layout::Extent() const
{
    const bool hang = m_options.wrap && m_options.width != Unbounded;
    int32_t widest = 0;
    for (size_t line = 0; line < m_lines.size(); ++line)
    {
        widest = std::max(widest, LineWidth(line, !hang));
    }
    return {widest, Saturate(static_cast<int64_t>(m_lines.size()) * m_line_height)};
}

uint64_t Layout::Work() const
{
    return m_work;
}

std::string_view Layout::Content() const
{
    return m_text;
}

size_t Layout::LineCount() const
{
    return m_lines.size();
}

size_t Layout::LineBegin(size_t line) const
{
    return m_lines[line].begin;
}

size_t Layout::LineStop(size_t line) const
{
    return m_lines[line].stop;
}

int32_t Layout::LineHeight() const
{
    return m_line_height;
}

int32_t Layout::SpaceWidth() const
{
    return m_space;
}

const Cluster* Layout::LineClusters(size_t line, size_t* count) const
{
    *count = m_lines[line].count;
    return m_clusters.data() + m_lines[line].first;
}

const FontSet& Layout::Fonts() const
{
    return m_fonts;
}

void Layout::Hidden(uint32_t* begin, uint32_t* end) const
{
    *begin = m_hidden_begin;
    *end = m_hidden_end;
}

} // namespace FeatherOS::Text
