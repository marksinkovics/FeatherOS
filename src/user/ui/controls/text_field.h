#ifndef FEATHEROS_USER_UI_CONTROLS_TEXT_FIELD_H
#define FEATHEROS_USER_UI_CONTROLS_TEXT_FIELD_H

#include "../text_buffer.h"
#include "../widget.h"

#include <stddef.h>
#include <stdint.h>

#include <functional>
#include <string>
#include <string_view>

namespace FeatherOS::UI
{

class Window;

// A single line of editable text (design 1.6 and 1.7). The field is ControlHeight tall; an error
// message goes below it and makes the widget taller. The text scrolls sideways to keep the caret
// in view. It needs the window that holds it for the caret's blink and the drag's scrolling; the
// timers belong to the field, so they leave with it.
//
// The callbacks run last in the handler that caused them and may remove the field. Setting the
// text from the program calls neither.
class TextField : public Widget
{
public:
    static constexpr int32_t PaddingX = 8;
    static constexpr uint32_t BlinkMs = 500;
    // How often a drag held outside the field moves the caret by one character.
    static constexpr uint32_t AutoScrollMs = 50;
    // Between the field and its error message: the prototype's gap between a gallery section's
    // rows.
    static constexpr int32_t MessageGap = 7;
    // The width asked for when the layout gives none.
    static constexpr int32_t DefaultWidth = 160;

    explicit TextField(Window& window);

    const std::string& Text() const;
    const TextBuffer& Buffer() const;
    // False, and nothing changes, when the text does not fit. The caret goes to the end.
    bool SetText(std::string_view text);
    void SelectAll();
    // A byte offset, moved back to a character boundary.
    void SetCaret(size_t offset, bool extend = false);

    const std::string& Placeholder() const;
    void SetPlaceholder(std::string_view placeholder);
    // An empty message clears the error.
    const std::string& Error() const;
    void SetError(std::string_view message);
    bool ReadOnly() const;
    void SetReadOnly(bool read_only);
    void SetPreferredWidth(int32_t width);

    void SetOnChanged(std::function<void()> callback);
    void SetOnActivated(std::function<void()> callback);

    // How far the text is scrolled to the left, in pixels.
    int32_t ScrollOffset() const;
    // The caret's rectangle in the field's coordinates, whether it is shown at the moment or not.
    Rectangle CaretRectangle() const;
    // Whether the caret is lit in its blink, for tests.
    bool CaretLit() const;
    bool Blinking() const;

    Size Measure(int32_t available_width) override;
    void Arrange(const Rectangle& bounds) override;
    void Paint(Graphics::Canvas& canvas, const PaintContext& context) override;
    Rectangle HitBounds() const override;
    bool Focusable() const override;
    bool ShowsFocusRing() const override;
    bool StateAffectsPaint() const override;
    bool OnPointer(const PointerEvent& event) override;
    bool OnKey(const KeyEvent& event) override;
    bool OnText(char32_t code_point) override;
    void OnFocus(bool focused) override;

private:
    struct Geometry
    {
        int32_t border;
        int32_t content_left;
        int32_t content_width;
        int32_t text_top;
        int32_t line_height;
    };

    static int32_t BorderFor(const Theme& theme);
    int32_t CurrentBorder() const;
    Geometry GeometryFor(int32_t border) const;
    int32_t PrefixWidth(size_t offset) const;
    size_t OffsetAt(int32_t x) const;
    bool UpdateScroll(int32_t border);
    void InvalidateInside();
    void InvalidateCaret();
    void RestartBlink();
    void CancelBlink();
    void Blink();
    void StopDrag();
    void AutoScroll();
    void Touched(bool text_changed, bool selection_moved);
    void PaintField(Graphics::Canvas& canvas, const Theme& theme);

    Window& m_window;
    TextBuffer m_buffer;
    std::string m_placeholder;
    std::string m_error;
    bool m_read_only;
    int32_t m_preferred_width;
    int32_t m_scroll;
    bool m_caret_lit;
    uint32_t m_blink_timer;
    bool m_dragging;
    int32_t m_drag_x;
    uint32_t m_drag_timer;
    std::function<void()> m_on_changed;
    std::function<void()> m_on_activated;
};

} // namespace FeatherOS::UI

#endif
