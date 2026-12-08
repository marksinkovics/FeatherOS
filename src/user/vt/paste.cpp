#include "user/vt/paste.h"

#include "user/text/utf8.h"

#include <stdint.h>
#include <string.h>

namespace FeatherOS::Vt
{

namespace
{

constexpr char Opening[] = "\x1b[200~";
constexpr char Closing[] = "\x1b[201~";
constexpr size_t MarkerLength = sizeof(Opening) - 1;

} // namespace

size_t FilterPaste(const char* text, size_t length, bool bracketed, char* out, size_t capacity)
{
    if (bracketed && capacity < 2 * MarkerLength)
    {
        return 0;
    }
    const size_t limit = bracketed ? capacity - MarkerLength : capacity;
    size_t used = 0;
    if (bracketed)
    {
        memcpy(out, Opening, MarkerLength);
        used = MarkerLength;
    }
    Text::Utf8Decoder decoder;
    bool full = false;
    bool after_return = false;
    auto append = [&](char32_t code_point)
    {
        // A line break is one Enter whether it arrived as LF, CR or CRLF.
        const bool skip = code_point == '\n' && after_return;
        after_return = code_point == '\r';
        if (skip)
        {
            return;
        }
        if (code_point == '\n')
        {
            code_point = '\r';
        }
        else if (code_point != '\r' && code_point != '\t' &&
                 (code_point < ' ' || (code_point >= 0x7F && code_point <= 0x9F)))
        {
            return;
        }
        char bytes[4];
        const size_t count = Text::EncodeUtf8(code_point, bytes);
        full = full || used + count > limit;
        if (!full)
        {
            memcpy(out + used, bytes, count);
            used += count;
        }
    };
    char32_t decoded[2];
    for (size_t index = 0; index < length && !full; ++index)
    {
        const size_t count = decoder.Push(static_cast<uint8_t>(text[index]), decoded);
        for (size_t item = 0; item < count; ++item)
        {
            append(decoded[item]);
        }
    }
    if (decoder.Finish(decoded) > 0)
    {
        append(decoded[0]);
    }
    if (bracketed)
    {
        memcpy(out + used, Closing, MarkerLength);
        used += MarkerLength;
    }
    return used;
}

} // namespace FeatherOS::Vt
