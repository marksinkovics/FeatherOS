#ifndef FEATHEROS_USER_TEXT_STYLE_H
#define FEATHEROS_USER_TEXT_STYLE_H

#include <stdint.h>

namespace FeatherOS::Text
{

enum class Family : uint8_t
{
    Sans,
    Mono,
};

// Bold has a font only in some sans sizes; elsewhere it resolves to Regular.
enum class Weight : uint8_t
{
    Regular,
    Bold,
};

// 0 is the system's language. A number, not a tag, until a language setting exists.
using LanguageId = uint16_t;

struct Style
{
    Family family = Family::Sans;
    uint16_t line_px = 16;
    Weight weight = Weight::Regular;
    // Equal-width digits; nothing reads it before FFNT version 2 has the glyphs.
    bool tabular = false;
    LanguageId language = 0;

    bool operator==(const Style&) const = default;
};

} // namespace FeatherOS::Text

#endif
