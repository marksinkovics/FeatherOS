#include "user/desktop/shell/bar_menus.h"

#include "user/desktop/wire/glyphs.h"
#include "user/text/utf8.h"

#include <utility>

namespace FeatherOS::Desktop::Shell
{

namespace
{

constexpr char32_t Replacement = Text::ReplacementCharacter;

// The set the text layout draws as a replacement or the missing box under Policy::Untrusted.
bool Hidden(char32_t code_point)
{
    return code_point < 0x20 || (code_point >= 0x7F && code_point <= 0x9F) ||
           code_point == 0x00AD || code_point == 0x061C ||
           (code_point >= 0x200B && code_point <= 0x200F) ||
           (code_point >= 0x2028 && code_point <= 0x202E) ||
           (code_point >= 0x2060 && code_point <= 0x206F) ||
           (code_point >= 0xFE00 && code_point <= 0xFE0F) || code_point == 0xFEFF ||
           (code_point >= 0xFFF9 && code_point <= 0xFFFB) || code_point == 0xE0001 ||
           (code_point >= 0xE0020 && code_point <= 0xE007F) ||
           (code_point >= 0xE0100 && code_point <= 0xE01EF);
}

void Append(std::string* out, char32_t code_point)
{
    if (code_point < 0x80)
    {
        out->push_back(static_cast<char>(code_point));
    }
    else if (code_point < 0x800)
    {
        out->push_back(static_cast<char>(0xC0 | (code_point >> 6)));
        out->push_back(static_cast<char>(0x80 | (code_point & 0x3F)));
    }
    else if (code_point < 0x10000)
    {
        out->push_back(static_cast<char>(0xE0 | (code_point >> 12)));
        out->push_back(static_cast<char>(0x80 | ((code_point >> 6) & 0x3F)));
        out->push_back(static_cast<char>(0x80 | (code_point & 0x3F)));
    }
    else
    {
        out->push_back(static_cast<char>(0xF0 | (code_point >> 18)));
        out->push_back(static_cast<char>(0x80 | ((code_point >> 12) & 0x3F)));
        out->push_back(static_cast<char>(0x80 | ((code_point >> 6) & 0x3F)));
        out->push_back(static_cast<char>(0x80 | (code_point & 0x3F)));
    }
}

UI::GlyphId GlyphOf(uint32_t wire)
{
    // The wire numbers are the toolkit's order plus one.
    return static_cast<UI::GlyphId>(wire - 1);
}

} // namespace

std::string MenuText(const Text::Foreign& text)
{
    const std::string_view bytes = text.Bytes();
    std::string out;
    for (size_t at = 0; at < bytes.size();)
    {
        size_t used = 0;
        const char32_t code_point = Text::DecodeNext(bytes.data() + at, bytes.size() - at, &used);
        if (used == 0)
        {
            break;
        }
        at += used;
        // The decoder gives U+FFFD for each invalid part.
        Append(&out, Hidden(code_point) ? Replacement : code_point);
    }
    return out;
}

UI::MenuModel MakeBarMenu(const BarMenu& menu, const std::function<void(const BarRow&)>& choose,
                          std::function<void(bool right)> edge)
{
    UI::MenuModel model;
    for (const BarRow& row : menu.rows)
    {
        if (row.kind == BarRowKind::Separator)
        {
            model.AddSeparator();
            continue;
        }
        if (row.kind == BarRowKind::Header)
        {
            model.AddHeader(MenuText(row.label));
            continue;
        }
        std::function<void()> action;
        if (row.enabled && choose)
        {
            action = [choose, row] { choose(row); };
        }
        UI::MenuItem& item =
            row.check ? model.AddCheckItem(MenuText(row.label), row.checked, std::move(action))
                      : model.AddItem(MenuText(row.label), std::move(action));
        item.enabled = row.enabled;
        if (row.glyph != 0 && Wire::ValidGlyph(row.glyph))
        {
            item.glyph = GlyphOf(row.glyph);
        }
        item.shortcut =
            !row.enabled && !row.reason.empty() ? std::string(row.reason) : MenuText(row.keys);
    }
    model.SetOnEdge(std::move(edge));
    return model;
}

} // namespace FeatherOS::Desktop::Shell
