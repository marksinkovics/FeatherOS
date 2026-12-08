#include "text_support.h"

#include "support/font_builder.h"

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

struct BuiltFont
{
    std::vector<uint8_t> bytes;
    Graphics::Font font;

    explicit BuiltFont(const FeatherOS::TestSupport::TestFont& source)
        : bytes(FeatherOS::TestSupport::BuildFont(source))
    {
        if (font.LoadMemory(bytes.data(), bytes.size()) != Text::FontStatus::Ok)
        {
            std::abort();
        }
    }
};

} // namespace

const Graphics::Font& Kerned()
{
    static const BuiltFont built(FeatherOS::TestSupport::KerningFont());
    return built.font;
}

const Graphics::Font& KernedPositive()
{
    static const BuiltFont built(
        []
        {
            FeatherOS::TestSupport::TestFont font = FeatherOS::TestSupport::KerningFont();
            font.kerning = {0, 0, 0, 0, 2, 0, 0, 0, 1};
            return font;
        }());
    return built.font;
}

const std::vector<std::string>& KernAlphabet()
{
    static const std::vector<std::string> alphabet = {
        "A", "A", "V", "V", "T", "a", "b", "m", " ", " ", "\n", "1", "2", "\xE4\xB8\xAD", ".", "x",
    };
    return alphabet;
}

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

namespace
{

bool IsControl(char32_t code_point)
{
    return code_point < 0x20 || code_point == 0x7F;
}

} // namespace

int32_t KerningAfter(const Graphics::Font& font, std::string_view text, size_t at)
{
    size_t used = 0;
    const char32_t code_point = Text::DecodeNext(text.data() + at, text.size() - at, &used);
    if (at + used >= text.size() || IsControl(code_point))
    {
        return 0;
    }
    size_t next_used = 0;
    const char32_t next =
        Text::DecodeNext(text.data() + at + used, text.size() - at - used, &next_used);
    const Text::FontView& view = font.View();
    uint32_t first = 0;
    uint32_t second = 0;
    view.Locate(code_point, &first);
    view.Locate(next, &second);
    return IsControl(next) || first == 0 || second == 0 ? 0 : view.Kerning(first, second);
}

int64_t OldWidth(const Graphics::Font& font, std::string_view text)
{
    int64_t width = 0;
    for (size_t offset = 0; offset < text.size();)
    {
        size_t used = 0;
        const char32_t code_point =
            Text::DecodeNext(text.data() + offset, text.size() - offset, &used);
        width += font.Advance(code_point) + KerningAfter(font, text, offset);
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
        pen += advance + KerningAfter(font, text, at);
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

std::vector<size_t> NaiveKernedLineStarts(const Graphics::Font& font, std::string_view text,
                                          int32_t width)
{
    const Text::FontView& view = font.View();
    const auto record_of = [&](char32_t code_point)
    {
        uint32_t record = 0;
        view.Locate(code_point, &record);
        return record;
    };
    std::vector<size_t> starts{0};
    size_t current = 0;
    for (;;)
    {
        int64_t pen = 0;
        size_t at = current;
        size_t after_space = SIZE_MAX;
        size_t stop = text.size();
        while (at < text.size())
        {
            if (text[at] == '\n')
            {
                stop = at + 1;
                break;
            }
            size_t used = 0;
            const char32_t code_point = Text::DecodeNext(text.data() + at, text.size() - at, &used);
            const int32_t advance =
                IsControl(code_point) ? 0 : view.GlyphAt(record_of(code_point)).advance;
            if (width >= 0 && pen + advance > width && at > current && code_point != U' ')
            {
                stop = after_space != SIZE_MAX ? after_space : at;
                break;
            }
            pen += advance + KerningAfter(font, text, at);
            at += used;
            if (code_point == U' ')
            {
                after_space = at;
            }
        }
        const bool begins =
            stop < text.size() || (stop == text.size() && stop > current && text.back() == '\n');
        if (!begins)
        {
            return starts;
        }
        starts.push_back(stop);
        current = stop;
    }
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
