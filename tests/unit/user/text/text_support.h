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

// The builder's KerningFont: A before V is -2 px, T before A is -1 px, '1' and '2' have tabular
// forms of advance 7.
const Graphics::Font& Kerned();
// The same classes with the signs reversed: A before V is +2, T before A +1.
const Graphics::Font& KernedPositive();

// Letters that kern ("A", "V", "T"), others that do not, spaces, a newline, a box, a digit.
const std::vector<std::string>& KernAlphabet();

// The kerning between the code point at `at` and the next one: none after the last code point of
// `text`, across a control or a missing glyph.
int32_t KerningAfter(const Graphics::Font& font, std::string_view text, size_t at);

// What the code did before the shaper, plus the kerning between adjacent code points (none after
// the last, across a control or a missing glyph): the sum of Font::Advance over the code points.
int64_t OldWidth(const Graphics::Font& font, std::string_view text);

// TextArea's rule as it was first written, character by character on the font's advances and the
// kerning to the next code point: the offset each line of `text` starts at.
std::vector<size_t> NaiveLineStarts(const Graphics::Font& font, std::string_view text,
                                    int32_t width);

// The wrapping rule written out on the font's records and matrix alone, without Shape: the offset
// each line of `text` starts at, with a line's last cluster measured and drawn without kerning.
std::vector<size_t> NaiveKernedLineStarts(const Graphics::Font& font, std::string_view text,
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
