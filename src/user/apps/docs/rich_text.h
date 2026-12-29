#ifndef FEATHEROS_USER_APPS_DOCS_RICH_TEXT_H
#define FEATHEROS_USER_APPS_DOCS_RICH_TEXT_H

#include "book.h"

#include "user/ui/controls/label.h"
#include "user/ui/text_cache.h"
#include "user/ui/widget.h"

#include <functional>
#include <string>
#include <vector>

namespace FeatherOS::DocsApp
{

// Spans of one paragraph wrapped at spaces: bold in the bold face, code in the mono face over a
// sunken pill, a topic link in the accent colour and clickable. A list item has a marker hung in
// an indent.
class RichText : public UI::Widget
{
public:
    static constexpr int32_t MarkerIndent = 22;

    explicit RichText(std::vector<Span> spans, UI::TypeRole role = UI::TypeRole::Body,
                      bool bold = false, UI::Tone tone = UI::Tone::Text);

    void SetMarker(std::string marker);
    void SetOnLink(std::function<void(const std::string& target)> callback);
    const std::vector<Span>& Spans() const;

    UI::Size Measure(int32_t available_width) override;
    void Paint(Graphics::Canvas& canvas, const UI::PaintContext& context) override;
    bool OnPointer(const UI::PointerEvent& event) override;
    bool StateAffectsPaint() const override;

private:
    struct Word
    {
        std::string text;
        size_t span;
        bool space_before;
    };
    struct Placed
    {
        size_t word;
        int32_t x;
        int32_t y;
        int32_t width;
    };

    Text::Style StyleOf(const Span& span) const;
    void Flow(int32_t width);
    size_t WordAt(UI::Point point) const;
    bool Clickable(const Span& span) const;

    mutable UI::TextCache m_cache;
    std::vector<Span> m_spans;
    std::vector<Word> m_words;
    UI::TypeRole m_role;
    bool m_bold;
    UI::Tone m_tone;
    std::string m_marker;
    std::function<void(const std::string&)> m_on_link;
    std::vector<Placed> m_placed;
    int32_t m_flow_width = -2;
    int32_t m_flow_scale = 0;
    int32_t m_height = 0;
    int32_t m_widest = 0;
    int32_t m_line = 0;
    size_t m_pressed = SIZE_MAX;
};

} // namespace FeatherOS::DocsApp

#endif
