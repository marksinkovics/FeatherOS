#ifndef FEATHEROS_USER_UI_CONTROLS_CODE_VIEW_H
#define FEATHEROS_USER_UI_CONTROLS_CODE_VIEW_H

#include "../../editor/commands.h"
#include "../../editor/diagnostics.h"
#include "../../editor/document.h"
#include "../../editor/highlight.h"
#include "../../editor/lexer.h"
#include "../../editor/search.h"
#include "../widget.h"
#include "../text_cache.h"
#include "label.h"

#include <stddef.h>
#include <stdint.h>

#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace FeatherOS::UI
{

class ScrollView;
class Window;

// The editing surface of the code editor over an Editor::Document (design d3-editor): monospace,
// line numbers, token colours from the Editor::Lexer, and its own keys. The document belongs to the
// caller and must outlive the view or be replaced by SetDocument.
class CodeView : public Widget
{
public:
    static constexpr int32_t PaddingY = 4;
    static constexpr int32_t GutterPadding = 6;
    // Extra gutter width so a breakpoint tag fits around the line number.
    static constexpr int32_t BreakpointRoom = 14;
    static constexpr uint32_t BlinkMs = 500;
    static constexpr uint32_t AutoScrollMs = 50;

    explicit CodeView(Window& window);
    ~CodeView() override;

    static Tone ToneOf(Editor::Token token);

    void SetDocument(Editor::Document* document);
    Editor::Document* GetDocument() const;
    void SetLanguage(Editor::Language language);
    Editor::Language GetLanguage() const;
    void SetTabWidth(int width);
    int TabWidth() const;
    void SetUseSpaces(bool use_spaces);
    bool UseSpaces() const;
    void SetReadOnly(bool read_only);
    void SetOnChanged(std::function<void()> callback);
    void SetOnCaretMoved(std::function<void()> callback);
    // A left press in the gutter (0-based line); the caret does not move.
    void SetOnGutterClick(std::function<void(size_t line)> callback);
    // Called with the identifier under the pointer, empty when it left one.
    void SetOnWordHover(std::function<void(const std::string& word)> callback);
    // A click with Control or Super on an identifier; true when it was used and the caret stays.
    void SetOnWordClick(std::function<bool(const std::string& word)> callback);
    // Output panes show no line numbers.
    void SetShowGutter(bool show);
    // Colours a whole line, ahead of the highlighter's; for an output pane.
    void SetLineTone(std::function<std::optional<Tone>(size_t line)> tone);
    // The build's messages for this file: a dot in the gutter, the first message of a line at its
    // end and a wavy line under the token. An edit drops those at and after its line.
    void SetDiagnostics(std::vector<Editor::Diagnostic> diagnostics);
    const std::vector<Editor::Diagnostic>& Diagnostics() const;
    size_t ErrorCount() const;
    // Lines (0-based, sorted) that carry a bookmark: an accent bar at the gutter's right edge.
    void SetBookmarkLines(std::vector<size_t> lines);
    const std::vector<size_t>& BookmarkLines() const;
    // Lines (0-based, sorted) that carry a breakpoint: an arrow-shaped red tag around the line
    // number.
    void SetBreakpointLines(std::vector<size_t> lines);
    const std::vector<size_t>& BreakpointLines() const;
    // Breakpoint lines (a subset of the ones above, sorted) whose change the program has not seen
    // yet: drawn hollow.
    void SetPendingBreakpointLines(std::vector<size_t> lines);
    // The line a debugged program is stopped on (0-based): an arrow in the gutter and a tinted
    // line; nullopt for none.
    void SetExecutionLine(std::optional<size_t> line);
    std::optional<size_t> ExecutionLine() const;

    size_t Caret() const;
    size_t Anchor() const;
    bool HasSelection() const;
    std::string Selected() const;
    void SetSelection(size_t anchor, size_t caret);
    void SelectAll();
    void ReplaceSelection(std::string_view text);
    size_t CaretLine() const;
    size_t CaretColumn() const;
    void GoToLine(size_t line);
    size_t WordOffset() const;
    Point CaretRootPoint() const;

    // The matches the find bar highlights, sorted; they are the caller's to keep current.
    void SetMatches(std::vector<Editor::Match> matches);
    // The match the find bar is on, drawn stronger; SIZE_MAX for none.
    void SetCurrentMatch(size_t offset);

    void Undo();
    void Redo();
    // The document changed behind the view's back (a replace all, a reload).
    void DocumentChanged();

    int32_t CellWidth() const;
    int32_t LineHeight() const;
    int32_t GutterWidth() const;
    uint64_t PaintedLines() const;
    bool CaretLit() const;
    Rectangle CaretRectangle() const;

    Size Measure(int32_t available_width) override;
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
    bool Describe(uint32_t sub, SemanticNode* node) const override;
    bool Perform(uint32_t sub, Action action, int32_t value, std::string_view text) override;
    Point ContextPoint() const override;

private:
    struct Snapshot
    {
        size_t caret;
        size_t anchor;
    };

    ScrollView* Holder() const;
    Point RootOrigin() const;
    int32_t TextLeft() const;
    int32_t LineTop(size_t line) const;
    // The identifier at the point, empty when there is none; `start` is its offset.
    std::string WordAtPoint(Point point, size_t* start) const;
    size_t OffsetAtPoint(Point point) const;
    int32_t ColumnX(size_t line, size_t byte) const;
    void MeasureWidth();
    void Moved(const Snapshot& before, bool keep_goal = false);
    void RevealCaret();
    void Touched(const Snapshot& before, bool edited);
    void RestartBlink();
    void CancelBlink();
    void Blink();
    void StopDrag();
    void DragTo(Point root_point);
    void PaintView(Graphics::Canvas& canvas, const Theme& theme);
    void PaintLine(Graphics::Canvas& canvas, const Theme& theme, size_t line, int32_t top);
    void DrawRun(Graphics::Canvas& canvas, std::string_view text, size_t from, size_t to,
                 int32_t top, Graphics::Color color);
    void PaintGutter(Graphics::Canvas& canvas, const Theme& theme, size_t first, size_t last);
    void PaintDiagnostics(Graphics::Canvas& canvas, const Theme& theme, size_t line, int32_t top,
                          const std::string& text);
    const Editor::Diagnostic* DiagnosticOnLine(size_t line) const;
    void DropDiagnosticsFrom(size_t line);

    bool Edit(size_t offset, size_t length, std::string_view text);
    void NoteEdit(size_t first_line, size_t lines_before);
    bool DeleteSelection();
    void InsertText(std::string_view text, bool typing);
    void Newline();
    void TabKey(bool shift);
    void LineCommand(bool comment, bool outdent);
    void MoveTo(size_t offset, bool extend);
    void MoveVertically(int64_t lines, bool extend);
    void MoveLine(bool end, bool extend);
    void MoveWord(bool forward, bool extend);
    bool Movement(const KeyEvent& event);
    void Paste(const std::string& text);
    void Resync();

    Window& m_window;
    Editor::Document* m_document = nullptr;
    Editor::Document m_own;
    Editor::Highlighter m_highlighter;
    uint64_t m_revision = 0;
    size_t m_caret = 0;
    size_t m_anchor = 0;
    int64_t m_goal_column = -1;
    int m_tab_width = 4;
    bool m_use_spaces = true;
    bool m_read_only = false;
    bool m_escape_armed = false;
    bool m_caret_lit = true;
    bool m_dragging = false;
    uint32_t m_blink_timer = 0;
    uint32_t m_drag_timer = 0;
    Point m_drag_root{0, 0};
    size_t m_widest = 0;
    uint64_t m_painted = 0;
    TextCache m_cache;
    std::string m_preedit;
    mutable std::string m_described;
    mutable std::string m_marks_text;
    std::vector<Editor::Match> m_matches;
    size_t m_current_match = SIZE_MAX;
    std::vector<Editor::Span> m_spans;
    bool m_show_gutter = true;
    std::function<std::optional<Tone>(size_t)> m_line_tone;
    std::vector<Editor::Diagnostic> m_diagnostics;
    std::vector<size_t> m_bookmark_lines;
    std::vector<size_t> m_breakpoint_lines;
    std::vector<size_t> m_pending_breakpoint_lines;
    std::optional<size_t> m_execution_line;
    std::function<void(size_t)> m_on_gutter;
    std::function<void(const std::string&)> m_on_word_hover;
    std::function<bool(const std::string&)> m_on_word_click;
    size_t m_hover_word = SIZE_MAX;
    size_t m_word_offset = SIZE_MAX;
    std::function<void()> m_on_changed;
    std::function<void()> m_on_caret;
};

} // namespace FeatherOS::UI

#endif
