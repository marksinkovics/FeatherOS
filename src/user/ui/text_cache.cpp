#include "text_cache.h"

#include "fonts.h"

namespace FeatherOS::UI
{

const Text::Layout& TextCache::Lay(std::string_view text, const Text::Style& style,
                                   const Text::Layout::Options& options)
{
    const Text::FontSet& fonts = FontSetOf(style);
    if (m_fonts != &fonts || !(m_style == style) || !(m_options == options) ||
        std::string_view(m_layout.Text()) != text)
    {
        m_layout.Set(text, fonts, style, options);
        m_fonts = &fonts;
        m_style = style;
        m_options = options;
    }
    return m_layout;
}

const Text::Layout& TextCache::Line(std::string_view text, const Text::Style& style, int32_t width)
{
    Text::Layout::Options options;
    options.width = width > 0 ? width : 0;
    options.overflow = Text::Overflow::EllipsisEnd;
    return Lay(text, style, options);
}

int32_t TextCache::Width(std::string_view text, const Text::Style& style)
{
    return Lay(text, style).Extent().width;
}

} // namespace FeatherOS::UI
