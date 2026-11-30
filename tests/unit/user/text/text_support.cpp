#include "text_support.h"

#include <cstdlib>

namespace TextTest
{

namespace
{

Graphics::Font Load(const char* name)
{
    Graphics::Font font;
    const std::string path = std::string(FEATHEROS_FONT_DIRECTORY) + "/" + name + ".ffnt";
    if (font.Load(path.c_str()) != Text::FontStatus::Ok)
    {
        std::abort();
    }
    return font;
}

} // namespace

const Graphics::Font& Sans()
{
    static const Graphics::Font font = Load("sans-16");
    return font;
}

const Graphics::Font& Mono()
{
    static const Graphics::Font font = Load("mono-16");
    return font;
}

int64_t OldWidth(const Graphics::Font& font, std::string_view text)
{
    int64_t width = 0;
    for (size_t offset = 0; offset < text.size();)
    {
        size_t used = 0;
        width += font.Advance(Text::DecodeNext(text.data() + offset, text.size() - offset, &used));
        offset += used;
    }
    return width;
}

namespace
{

size_t NaiveNext(const Graphics::Font& font, std::string_view text, size_t start, int32_t width)
{
    int64_t pen = 0;
    size_t at = start;
    size_t after_space = SIZE_MAX;
    while (at < text.size())
    {
        if (text[at] == '\n')
        {
            return at + 1;
        }
        size_t used = 0;
        const char32_t code_point = Text::DecodeNext(text.data() + at, text.size() - at, &used);
        const int32_t advance = font.Advance(code_point);
        if (width >= 0 && pen + advance > width && at > start && code_point != U' ')
        {
            return after_space != SIZE_MAX ? after_space : at;
        }
        pen += advance;
        at += used;
        if (code_point == U' ')
        {
            after_space = at;
        }
    }
    return text.size();
}

} // namespace

std::vector<size_t> NaiveLineStarts(const Graphics::Font& font, std::string_view text,
                                    int32_t width)
{
    std::vector<size_t> starts{0};
    size_t current = 0;
    for (;;)
    {
        const size_t next = NaiveNext(font, text, current, width);
        const bool begins =
            next < text.size() || (next == text.size() && next > current && text.back() == '\n');
        if (!begins)
        {
            break;
        }
        starts.push_back(next);
        current = next;
    }
    return starts;
}

std::string RandomText(std::mt19937& random, const std::vector<std::string>& alphabet,
                       size_t length)
{
    std::string text;
    for (size_t index = 0; index < length; ++index)
    {
        text += alphabet[random() % alphabet.size()];
    }
    return text;
}

const std::vector<std::string>& WrapAlphabet()
{
    static const std::vector<std::string> alphabet = {
        "a", "b", "c", "d", "e", "f",  "g",        "W",        "i",
        "l", "m", " ", " ", " ", "\n", "\xC3\xA9", "\xC5\x91", "\xE4\xB8\xAD",
        ".", "T",
    };
    return alphabet;
}

std::string RandomBytes(std::mt19937& random, size_t length)
{
    std::string bytes;
    for (size_t index = 0; index < length; ++index)
    {
        const uint32_t pick = random() % 8;
        if (pick < 3)
        {
            bytes += static_cast<char>(0x20 + random() % 0x5F);
        }
        else if (pick < 5)
        {
            bytes += static_cast<char>(0x80 + random() % 0x40);
        }
        else if (pick < 7)
        {
            bytes += static_cast<char>(0xC2 + random() % 0x33);
        }
        else
        {
            bytes += static_cast<char>(1 + random() % 0x1F);
        }
    }
    return bytes;
}

} // namespace TextTest
