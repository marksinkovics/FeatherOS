#ifndef FEATHEROS_VT_PASTE_H
#define FEATHEROS_VT_PASTE_H

#include <stddef.h>

namespace FeatherOS::Vt
{

// Room for every result of FilterPaste: each byte can become a U+FFFD of three, plus the two
// markers of six.
constexpr size_t PasteCapacity(size_t length)
{
    return length * 3 + 12;
}

// What may be typed into a terminal from pasted text: valid UTF-8 with no control character but
// tab and carriage return (LF, CR and CRLF each give one), between ESC [ 200 ~ and ESC [ 201 ~ if
// bracketed. Returns the bytes written. Too small a capacity cuts the text at a character, never
// the closing marker; below the two markers' length a bracketed paste writes nothing.
size_t FilterPaste(const char* text, size_t length, bool bracketed, char* out, size_t capacity);

} // namespace FeatherOS::Vt

#endif
