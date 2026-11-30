#ifndef FEATHEROS_USER_UI_TEXT_CACHE_H
#define FEATHEROS_USER_UI_TEXT_CACHE_H

#include "../graphics/canvas.h"
#include "../text/face.h"
#include "../text/layout.h"
#include "../text/style.h"

#include <stdint.h>

#include <string_view>

namespace FeatherOS::UI
{

// One text a control keeps laid out: the layout is made again only when the text, the style, the
// font set or the options differ from the last call, so a control that paints often does not
// allocate. A control that lays several strings out in turn (the rows of a list) keeps one cache
// for all of them and only saves the allocations.
class TextCache
{
public:
    const Text::Layout& Lay(std::string_view text, const Text::Style& style,
                            const Text::Layout::Options& options = {});
    // One line, cut with an ellipsis at `width` (below 0 is 0).
    const Text::Layout& Line(std::string_view text, const Text::Style& style, int32_t width);
    // The pen travel of the text on one line.
    int32_t Width(std::string_view text, const Text::Style& style);

private:
    Text::Layout m_layout;
    Text::Style m_style;
    Text::Layout::Options m_options;
    const Text::FontSet* m_fonts = nullptr;
};

} // namespace FeatherOS::UI

#endif
