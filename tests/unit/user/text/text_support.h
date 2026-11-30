#ifndef FEATHEROS_TESTS_USER_TEXT_SUPPORT_H
#define FEATHEROS_TESTS_USER_TEXT_SUPPORT_H

#include "user/graphics/font.h"
#include "user/text/face.h"
#include "user/text/utf8.h"

#include <cstddef>
#include <cstdint>
#include <random>
#include <string>
#include <string_view>
#include <vector>

namespace TextTest
{

namespace Graphics = FeatherOS::Graphics;
namespace Text = FeatherOS::Text;

const Graphics::Font& Sans();
const Graphics::Font& Mono();

// What the code did before the shaper: the sum of Font::Advance over the code points.
int64_t OldWidth(const Graphics::Font& font, std::string_view text);

// TextArea's rule as it was first written, character by character on the font's advances: the
// offset each line of `text` starts at.
std::vector<size_t> NaiveLineStarts(const Graphics::Font& font, std::string_view text,
                                    int32_t width);

// A random string over `alphabet` (UTF-8, one code point per entry, chosen by the generator).
std::string RandomText(std::mt19937& random, const std::vector<std::string>& alphabet,
                       size_t length);

// Letters, spaces, a newline now and then, two accented letters, a wide code point the fonts lack.
const std::vector<std::string>& WrapAlphabet();

// Random bytes, valid or not, none of them zero.
std::string RandomBytes(std::mt19937& random, size_t length);

} // namespace TextTest

#endif
