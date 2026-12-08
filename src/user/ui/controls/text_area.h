#ifndef FEATHEROS_USER_UI_CONTROLS_TEXT_AREA_H
#define FEATHEROS_USER_UI_CONTROLS_TEXT_AREA_H

#include "../../text/flow.h"
#include "../text_buffer.h"
#include "../text_cache.h"
#include "../widget.h"

#include <stddef.h>
#include <stdint.h>

#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace FeatherOS::UI
{

class ScrollView;
class Window;

// Several lines of editable text, wrapped to the width (design 1.6 and 1.7): a TextField's look in
// a type role, with the text inset 1 + 8 px from the left and 1 + 3 px from the top in every theme
// (a high-contrast theme's 2 px border draws inside that), so that the wrapping does not depend
// on the theme. The widget is as tall as its lines (at least SetRows of them); it does not scroll
// itself, a ScrollView around it does, and a caret that moves is revealed through
// Widget::Reveal.
//
// Wrapping breaks after a space; spaces hang past the edge instead of wrapping, and a word wider
// than the line breaks between characters. A newline ends a line. Every line holds at least one
// character, so a width of 0 gives one character to a line.
//
// The line index (the offset each visual line starts at) is built when first needed and then
// patched by each edit: it starts again two lines before the edit and stops at the first line
// start that is the old index's shifted by the edit, so a key press costs the lines it changes
// (LayoutWork counts the glyphs measured). A new width or a SetText builds it again.
//
// Keys: arrows (Up and Down keep the column), Home and End to the visual line's start and end,
// Control with Home and End to the text's, Control with Left and Right by word, Backspace, Delete,
// Control+A, X, C, V, and Enter, which inserts a newline. Tab and Page Up and Down are not taken:
// the first moves the focus, the second scrolls the enclosing ScrollView. Click, drag, double
// click (a word) and triple click (a line) select; a drag held outside the viewport scrolls it.
//
// The callbacks run last in the handler that caused them and may remove the area. Setting the
// text from the program calls none.
class TextArea : public Widget
{
public:
    static constexpr int32_t PaddingX = 8;
    static constexpr int32_t PaddingY = 3;
    // The border's width in every theme but high contrast, which draws 2 px within the padding.
    static constexpr int32_t BorderInset = 1;
    static constexpr uint32_t BlinkMs = 500;
    // How often a drag held still re-reads the pointer, which scrolling may have moved the text
    // under.
    static constexpr uint32_t AutoScrollMs = 50;
    static constexpr int32_t DefaultWidth = 240;
    static constexpr int32_t DefaultRows = 4;

    explicit TextArea(Window& window);
    ~TextArea() override;

    const std::string& Text() const;
    const TextBuffer& Buffer() const;
    // False, and nothing changes, when the text does not fit. The caret goes to the end.
    bool SetText(std::string_view text);
    void SelectAll();
    // A byte offset, moved back to a character boundary.
    void SetCaret(size_t offset, bool extend = false);

    const std::string& Placeholder() const;
    void SetPlaceholder(std::string_view placeholder);
    bool ReadOnly() const;
    void SetReadOnly(bool read_only);
    TypeRole GetTypeRole() const;
    void SetTypeRole(TypeRole role);
    // The fewest lines the widget is as tall as.
    void SetRows(int32_t rows);
    void SetPreferredWidth(int32_t width);

    void SetOnChanged(std::function<void()> callback);

    // The visual lines at the current width: the offset each starts at (the first is 0). A line
    // ends where the next starts; a hard line's newline belongs to it. A text that ends with a
    // newline has an empty last line.
    const std::vector<size_t>& LineStarts() const;
    size_t LineCount() const;
    // The line holding `offset` (a wrapped line's end offset belongs to the next line).
    size_t LineOf(size_t offset) const;
    // Glyphs measured to wrap since the widget was made.
    uint64_t LayoutWork() const;
    // Lines drawn so far, for tests of what a frame costs.
    uint64_t PaintedLines() const;
    // The width of the text column, as of the last Measure or Arrange.
    int32_t WrapWidth() const;
    // The line the caret is drawn on: after End on a wrapped line it is the one that ends there
    // although the caret's offset is the next one's start.
    size_t CaretLine() const;
    // The caret's rectangle in the widget's coordinates, lit or not.
    Rectangle CaretRectangle() const;
    bool CaretLit() const;
    bool Blinking() const;
    int32_t LineHeight() const;

    Size Measure(int32_t available_width) override;
    void Arrange(const Rectangle& bounds) override;
    void Paint(Graphics::Canvas& canvas, const PaintContext& context) override;
    bool Focusable() const override;
    bool ShowsFocusRing() const override;
    bool StateAffectsPaint() const override;
    bool FramedContent() const override;
    bool OnPointer(const PointerEvent& event) override;
    bool OnKey(const KeyEvent& event) override;
    bool OnText(char32_t code_point) override;
    bool OnCommit(std::string_view text) override;
    bool OnPreedit(const Preedit& preedit) override;
    void OnPreeditEnd() override;
    bool TextInput(TextInputInfo* info) const override;
    void OnFocus(bool focused) override;
    // As TextField's, with the Multiline state.
    bool Describe(uint32_t sub, SemanticNode* node) const override;
    bool Perform(uint32_t sub, Action action, int32_t value, std::string_view text) override;
    Point ContextPoint() const override;

private:
    // The ScrollView around the area, whose viewport carries the frame; null when there is none.
    ScrollView* Holder() const;

    struct Snapshot
    {
        size_t caret;
        size_t anchor;
        bool upstream;
    };

    // The index for the width the widget is arranged at.
    struct Wrap
    {
        int32_t width = -1;
        bool valid = false;
        Text::Flow flow;
    };

    int32_t TextInsetX() const;
    int32_t TextInsetY() const;
    int32_t WrapWidthFor(int32_t widget_width) const;
    int32_t NaturalHeight() const;
    int32_t HeightFor(int32_t widget_width) const;
    int32_t HeightOf(const Wrap& wrap) const;

    Wrap& CurrentWrap() const;
    // The index at `width`: one of the two kept, else the one that is not the current, reset.
    Wrap& WrapAt(int32_t width) const;
    void BuildWrap(Wrap& wrap) const;
    void EnsureLayout() const;
    // Offsets in the layout are those of the buffer's display text.
    size_t LineContentEnd(size_t line) const;
    bool LineEndsHard(size_t line) const;
    // The boundary on `line` nearest to x (relative to the text column's left edge).
    size_t OffsetAtX(size_t line, int64_t x, bool* upstream) const;
    size_t OffsetAtPoint(Point point, bool* upstream) const;
    size_t DisplayLine(size_t offset, bool upstream) const;
    int32_t CaretX() const;
    Snapshot Capture() const;

    void InvalidateLines(size_t first, size_t last);
    void InvalidateOffsets(size_t first_offset, size_t last_offset);
    void InvalidateAround(const Snapshot& before);
    void InvalidateCaret();
    void RevealCaret();
    void RestartBlink();
    void CancelBlink();
    void Blink();
    void StopDrag();
    Point RootOrigin() const;
    void DragTo(Point root_point);
    // `committed`: a preedit became text, which the line index already shows.
    void Touched(bool text_changed, const Snapshot& before, bool committed = false);
    void PasteAnswer(const std::string& text);
    bool HandleKey(const KeyEvent& event, bool committed);
    bool ReplaceText(std::string_view text);
    void PreeditChanged();
    void NoteComposing();
    void TextEdited();
    bool MoveVertically(bool down, bool extend);
    void PaintArea(Graphics::Canvas& canvas, const Theme& theme);

    Window& m_window;
    TextBuffer m_buffer;
    std::string m_placeholder;
    bool m_read_only;
    bool m_notified_composing = false;
    TypeRole m_role;
    int32_t m_rows;
    int32_t m_preferred_width;
    std::function<void()> m_on_changed;

    // The index of line starts is derived from the text, the role and the width, so it is built
    // from const queries. Two widths are kept, since a ScrollView measures its content at the width
    // with its bar and at the one without before it arranges it, and each edit patches both.
    mutable Wrap m_wraps[2];
    mutable size_t m_current;
    mutable TextCache m_notes;
    uint64_t m_painted;
    int32_t m_natural_height;
    bool m_reveal_after_layout;

    bool m_upstream;
    int64_t m_goal_x;
    bool m_caret_lit;
    uint32_t m_blink_timer;
    bool m_dragging;
    Point m_drag_root;
    uint32_t m_drag_timer;
};

} // namespace FeatherOS::UI

#endif
