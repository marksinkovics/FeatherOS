#ifndef FEATHEROS_USER_UI_CONTROLS_TEXT_FIELD_H
#define FEATHEROS_USER_UI_CONTROLS_TEXT_FIELD_H

#include "../text_buffer.h"
#include "../text_cache.h"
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
// A protected field (SetProtected, for passwords) draws one bullet, U+2022, for every character and
// keeps its text from everything that reads it: Copy and Cut do nothing, a word move goes to the
// start or the end, a double click selects all, an input method is not offered the field
// (TextInput is false) and a reader sees an empty value, the Protected state and counts in
// characters instead of bytes. Paste and typing work as in any field.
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
    ~TextField() override;

    const std::string& Text() const;
    const TextBuffer& Buffer() const;
    // False, and nothing changes, when the text does not fit. The caret goes to the end.
    bool SetText(std::string_view text);
    // Overwrites the text in memory and empties the field, as SetText("") but without the copies
    // a replacement leaves: a protected field keeps its text in one buffer for this. No callback
    // runs.
    void Wipe();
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
    bool Protected() const;
    void SetProtected(bool protect);
    void SetPreferredWidth(int32_t width);
    // The field without its box, border and focus ring, in a type role and a height of its own:
    // an input that a panel draws around (Quill's).
    void SetBare(TypeRole role, int32_t height);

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
    bool OnCommit(std::string_view text) override;
    bool OnPreedit(const Preedit& preedit) override;
    void OnPreeditEnd() override;
    bool TextInput(TextInputInfo* info) const override;
    void OnFocus(bool focused) override;
    // A reader sees the label, else the placeholder, as the name, and the error as the description.
    bool Describe(uint32_t sub, SemanticNode* node) const override;
    // SetText replaces the text and SetSelection takes the caret in `value` and the anchor, when
    // not the caret, as decimal digits in `text`; both count characters in a protected field.
    bool Perform(uint32_t sub, Action action, int32_t value, std::string_view text) override;
    Point ContextPoint() const override;

private:
    struct Geometry
    {
        int32_t border;
        int32_t content_left;
        int32_t content_width;
        int32_t text_top;
        int32_t line_height;
    };

    int32_t CurrentBorder() const;
    Geometry GeometryFor(int32_t border) const;
    // The text the layout shows: the display text, or its bullets.
    const std::string& Shown() const;
    // Offsets of the display text and of Shown() for each other.
    size_t ToShown(size_t display_offset) const;
    size_t FromShown(size_t shown_offset) const;
    bool ReplaceText(std::string_view text);
    void NoteComposing();
    // The display text laid out with the buffer's decorations.
    const Text::Layout& Laid() const;
    // The pen at an offset of the display text.
    int32_t PenAt(size_t display_offset) const;
    // The display offset nearest to x, in the text's own coordinates.
    size_t OffsetAt(int32_t x) const;
    bool HandleKey(const KeyEvent& event, bool committed);
    bool UpdateScroll(int32_t border);
    void InvalidateInside();
    void InvalidateCaret();
    void RestartBlink();
    void CancelBlink();
    void Blink();
    void StopDrag();
    void AutoScroll();
    void Touched(bool text_changed, bool selection_moved);
    void PasteAnswer(const std::string& text);
    void PaintField(Graphics::Canvas& canvas, const Theme& theme);

    Window& m_window;
    TextBuffer m_buffer;
    mutable TextCache m_cache;
    mutable TextCache m_notes;
    std::string m_placeholder;
    std::string m_error;
    bool m_read_only;
    bool m_protected = false;
    bool m_notified_composing = false;
    mutable std::string m_bullets;
    int32_t m_preferred_width;
    TypeRole m_role = TypeRole::Body;
    int32_t m_height = ControlHeight;
    bool m_bare = false;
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
