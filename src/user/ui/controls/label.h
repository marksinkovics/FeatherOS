#ifndef FEATHEROS_USER_UI_CONTROLS_LABEL_H
#define FEATHEROS_USER_UI_CONTROLS_LABEL_H

#include "../text_cache.h"
#include "../widget.h"

#include <stddef.h>
#include <stdint.h>

#include <string>
#include <string_view>
#include <vector>

namespace FeatherOS::UI
{

// A colour of the theme by its role, so a label never holds a colour that a theme change leaves
// behind.
enum class Tone : uint8_t
{
    Text,
    Muted,
    Accent,
    OnAccent,
    Ok,
    Warn,
    Bad,
    Info,
};

Graphics::Color ToneColor(const Theme& theme, Tone tone);

// Text in a type role and a tone. One line is cut with an ellipsis when it does not fit; with
// wrapping, lines break at spaces (a word longer than the line breaks anywhere) and at newlines,
// and the label is as tall as its lines. A label takes no pointer event.
class Label : public Widget
{
public:
    explicit Label(std::string_view text = {}, TypeRole role = TypeRole::Body,
                   Tone tone = Tone::Text);

    const std::string& Text() const;
    // Also the widget's accessibility label.
    void SetText(std::string_view text);
    TypeRole GetTypeRole() const;
    void SetTypeRole(TypeRole role);
    Tone GetTone() const;
    void SetTone(Tone tone);
    bool Wrapping() const;
    void SetWrapping(bool wrap);

    Size Measure(int32_t available_width) override;
    void Paint(Graphics::Canvas& canvas, const PaintContext& context) override;
    bool StateAffectsPaint() const override;

    // The lines the label breaks into at `width` (Unbounded: only at newlines; without wrapping:
    // one), as byte ranges of its text with the spaces that end a line left out.
    struct Line
    {
        size_t begin;
        size_t end;
    };
    std::vector<Line> Lines(int32_t width) const;

private:
    const Text::Layout& Laid(int32_t width) const;

    mutable TextCache m_cache;
    std::string m_text;
    TypeRole m_type_role;
    Tone m_tone;
    bool m_wrap;
};

} // namespace FeatherOS::UI

#endif
