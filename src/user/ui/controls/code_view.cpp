#include "code_view.h"

#include "../../text/utf8.h"
#include "../clipboard.h"
#include "../fonts.h"
#include "../window.h"
#include "scroll_view.h"

#include <algorithm>
#include <cctype>

namespace FeatherOS::UI
{

namespace
{

constexpr uint16_t KeyEscapeCode = 1;
constexpr uint16_t KeyLeftBracket = 26;
constexpr uint16_t KeyRightBracket = 27;
constexpr uint16_t KeyBackspace = 14;
constexpr uint16_t KeyY = 21;
constexpr uint16_t KeyA = 30;
constexpr uint16_t KeyC = 46;
constexpr uint16_t KeyV = 47;
constexpr uint16_t KeyX = 45;
constexpr uint16_t KeyZ = 44;
constexpr uint16_t KeySlash = 53;
constexpr uint16_t KeypadEnter = 96;
constexpr uint16_t KeyHome = 102;
constexpr uint16_t KeyUp = 103;
constexpr uint16_t KeyPageUp = 104;
constexpr uint16_t KeyLeft = 105;
constexpr uint16_t KeyRight = 106;
constexpr uint16_t KeyEnd = 107;
constexpr uint16_t KeyDown = 108;
constexpr uint16_t KeyPageDown = 109;
constexpr uint16_t KeyDelete = 111;

constexpr size_t DescribeLimit = size_t{64} * 1024;

bool Has(uint8_t modifiers, Modifier modifier)
{
    return (modifiers & Mask(modifier)) != 0;
}

} // namespace

Tone CodeView::ToneOf(Editor::Token token)
{
    using Editor::Token;
    switch (token)
    {
    case Token::Keyword:
    case Token::Heading:
    case Token::Link:
        return Tone::Accent;
    case Token::Type:
    case Token::Variable:
    case Token::Property:
        return Tone::Info;
    case Token::String:
    case Token::Code:
        return Tone::Ok;
    case Token::Number:
    case Token::Attribute:
        return Tone::Warn;
    case Token::Comment:
        return Tone::Muted;
    case Token::Preprocessor:
        return Tone::Bad;
    default:
        return Tone::Text;
    }
}

CodeView::CodeView(Window& window) : m_window(window), m_document(&m_own)
{
    SetRole(Role::TextArea);
}

CodeView::~CodeView()
{
    CancelBlink();
    StopDrag();
    Clipboard::Cancel(this);
}

void CodeView::SetDocument(Editor::Document* document)
{
    m_document = document != nullptr ? document : &m_own;
    m_caret = 0;
    m_anchor = 0;
    m_revision = 0;
    m_diagnostics.clear();
    Resync();
    InvalidateLayout();
    Invalidate();
}

Editor::Document* CodeView::GetDocument() const
{
    return m_document;
}

void CodeView::SetLanguage(Editor::Language language)
{
    m_highlighter.SetLanguage(language);
    Invalidate();
}

Editor::Language CodeView::GetLanguage() const
{
    return m_highlighter.GetLanguage();
}

void CodeView::SetTabWidth(int width)
{
    m_tab_width = std::clamp(width, 1, 16);
    MeasureWidth();
    InvalidateLayout();
    Invalidate();
}

int CodeView::TabWidth() const
{
    return m_tab_width;
}

void CodeView::SetUseSpaces(bool use_spaces)
{
    m_use_spaces = use_spaces;
}

bool CodeView::UseSpaces() const
{
    return m_use_spaces;
}

void CodeView::SetReadOnly(bool read_only)
{
    m_read_only = read_only;
}

void CodeView::SetOnChanged(std::function<void()> callback)
{
    m_on_changed = std::move(callback);
}

void CodeView::SetOnCaretMoved(std::function<void()> callback)
{
    m_on_caret = std::move(callback);
}

void CodeView::SetOnGutterClick(std::function<void(size_t line)> callback)
{
    m_on_gutter = std::move(callback);
}

void CodeView::SetOnWordHover(std::function<void(const std::string& word)> callback)
{
    m_on_word_hover = std::move(callback);
}

void CodeView::SetOnWordClick(std::function<bool(const std::string& word)> callback)
{
    m_on_word_click = std::move(callback);
}

std::string CodeView::WordAtPoint(Point point, size_t* start) const
{
    const ScrollView* holder = Holder();
    const int32_t gutter_left = holder != nullptr ? holder->ViewportRectangle().x : 0;
    if (m_show_gutter && point.x < gutter_left + GutterWidth())
    {
        return "";
    }
    const int32_t cell = CellWidth();
    const size_t offset = OffsetAtPoint({point.x - cell / 2, point.y});
    const size_t line = m_document->LineOf(offset);
    const std::string text = m_document->LineText(line);
    const size_t byte = offset - m_document->LineStart(line);
    if (byte >= text.size())
    {
        return "";
    }
    const size_t begin = Editor::WordStart(text, byte);
    const size_t end = Editor::WordEnd(text, byte);
    if (end <= begin || byte < begin || byte >= end)
    {
        return "";
    }
    const unsigned char first = static_cast<unsigned char>(text[begin]);
    if (!std::isalpha(first) && first != '_')
    {
        return "";
    }
    *start = m_document->LineStart(line) + begin;
    return text.substr(begin, end - begin);
}

void CodeView::SetBreakpointLines(std::vector<size_t> lines)
{
    if (lines == m_breakpoint_lines)
    {
        return;
    }
    m_breakpoint_lines = std::move(lines);
    Invalidate();
}

void CodeView::SetPendingBreakpointLines(std::vector<size_t> lines)
{
    if (lines == m_pending_breakpoint_lines)
    {
        return;
    }
    m_pending_breakpoint_lines = std::move(lines);
    Invalidate();
}

const std::vector<size_t>& CodeView::BreakpointLines() const
{
    return m_breakpoint_lines;
}

void CodeView::SetExecutionLine(std::optional<size_t> line)
{
    if (line == m_execution_line)
    {
        return;
    }
    m_execution_line = line;
    Invalidate();
}

std::optional<size_t> CodeView::ExecutionLine() const
{
    return m_execution_line;
}

void CodeView::SetShowGutter(bool show)
{
    m_show_gutter = show;
    InvalidateLayout();
    Invalidate();
}

void CodeView::SetLineTone(std::function<std::optional<Tone>(size_t line)> tone)
{
    m_line_tone = std::move(tone);
    Invalidate();
}

void CodeView::SetDiagnostics(std::vector<Editor::Diagnostic> diagnostics)
{
    m_diagnostics = std::move(diagnostics);
    Invalidate();
}

void CodeView::SetBookmarkLines(std::vector<size_t> lines)
{
    if (lines == m_bookmark_lines)
    {
        return;
    }
    m_bookmark_lines = std::move(lines);
    Invalidate();
}

const std::vector<size_t>& CodeView::BookmarkLines() const
{
    return m_bookmark_lines;
}

const std::vector<Editor::Diagnostic>& CodeView::Diagnostics() const
{
    return m_diagnostics;
}

size_t CodeView::ErrorCount() const
{
    size_t count = 0;
    for (const Editor::Diagnostic& diagnostic : m_diagnostics)
    {
        count += diagnostic.severity == Editor::Severity::Error ? 1 : 0;
    }
    return count;
}

const Editor::Diagnostic* CodeView::DiagnosticOnLine(size_t line) const
{
    for (const Editor::Diagnostic& diagnostic : m_diagnostics)
    {
        if (diagnostic.line == line + 1)
        {
            return &diagnostic;
        }
    }
    return nullptr;
}

void CodeView::DropDiagnosticsFrom(size_t line)
{
    const size_t before = m_diagnostics.size();
    std::erase_if(m_diagnostics, [line](const Editor::Diagnostic& diagnostic)
                  { return diagnostic.line == 0 || diagnostic.line > line; });
    if (m_diagnostics.size() != before)
    {
        Invalidate();
    }
}

size_t CodeView::Caret() const
{
    return m_caret;
}

size_t CodeView::Anchor() const
{
    return m_anchor;
}

bool CodeView::HasSelection() const
{
    return m_caret != m_anchor;
}

std::string CodeView::Selected() const
{
    const size_t begin = std::min(m_caret, m_anchor);
    return m_document->Substr(begin, std::max(m_caret, m_anchor) - begin);
}

void CodeView::SetSelection(size_t anchor, size_t caret)
{
    const Snapshot before{m_caret, m_anchor};
    m_anchor = std::min(anchor, m_document->Size());
    m_caret = std::min(caret, m_document->Size());
    Moved(before);
}

void CodeView::SelectAll()
{
    SetSelection(0, m_document->Size());
}

size_t CodeView::CaretLine() const
{
    return m_document->LineOf(m_caret);
}

size_t CodeView::CaretColumn() const
{
    const size_t line = CaretLine();
    return Editor::Document::ColumnOf(m_document->LineText(line),
                                      m_caret - m_document->LineStart(line), m_tab_width);
}

void CodeView::GoToLine(size_t line)
{
    line = std::min(line, m_document->LineCount() - 1);
    const Snapshot before{m_caret, m_anchor};
    m_caret = m_anchor = m_document->LineStart(line);
    Moved(before);
}

void CodeView::SetMatches(std::vector<Editor::Match> matches)
{
    m_matches = std::move(matches);
    Invalidate();
}

void CodeView::SetCurrentMatch(size_t offset)
{
    if (m_current_match != offset)
    {
        m_current_match = offset;
        Invalidate();
    }
}

void CodeView::ReplaceSelection(std::string_view text)
{
    InsertText(text, false);
}

void CodeView::Undo()
{
    if (m_read_only || !m_document->CanUndo())
    {
        return;
    }
    const Snapshot before{m_caret, m_anchor};
    m_caret = m_anchor = m_document->Undo();
    DocumentChanged();
    Touched(before, true);
}

void CodeView::Redo()
{
    if (m_read_only || !m_document->CanRedo())
    {
        return;
    }
    const Snapshot before{m_caret, m_anchor};
    m_caret = m_anchor = m_document->Redo();
    DocumentChanged();
    Touched(before, true);
}

void CodeView::DocumentChanged()
{
    m_diagnostics.clear();
    m_revision = 0;
    Resync();
    InvalidateLayout();
    Invalidate();
}

void CodeView::Resync()
{
    if (m_document->Revision() == m_revision)
    {
        return;
    }
    m_revision = m_document->Revision();
    m_highlighter.Reset();
    MeasureWidth();
    m_caret = std::min(m_caret, m_document->Size());
    m_anchor = std::min(m_anchor, m_document->Size());
}

void CodeView::MeasureWidth()
{
    m_widest = 0;
    for (size_t line = 0; line < m_document->LineCount(); ++line)
    {
        const size_t length = m_document->LineEnd(line) - m_document->LineStart(line);
        if (length > m_widest)
        {
            m_widest = length;
        }
    }
}

int32_t CodeView::CellWidth() const
{
    return std::max(
        1, const_cast<TextCache&>(m_cache).Width("MMMMMMMMMM", TextStyle(TypeRole::Mono)) / 10);
}

int32_t CodeView::LineHeight() const
{
    return FontSetOf(TextStyle(TypeRole::Mono)).LineHeight();
}

int32_t CodeView::GutterWidth() const
{
    if (!m_show_gutter)
    {
        return 0;
    }
    size_t digits = 2;
    for (size_t lines = m_document->LineCount(); lines >= 100; lines /= 10)
    {
        ++digits;
    }
    return Saturate(static_cast<int64_t>(digits) * static_cast<int64_t>(CellWidth()) +
                    2 * int64_t{Px(GutterPadding)} + int64_t{Px(BreakpointRoom)});
}

int32_t CodeView::TextLeft() const
{
    return GutterWidth() + Px(4);
}

int32_t CodeView::LineTop(size_t line) const
{
    return Saturate(int64_t{Px(PaddingY)} + static_cast<int64_t>(line) * LineHeight());
}

uint64_t CodeView::PaintedLines() const
{
    return m_painted;
}

bool CodeView::CaretLit() const
{
    return m_caret_lit;
}

int32_t CodeView::ColumnX(size_t line, size_t byte) const
{
    const size_t column = Editor::Document::ColumnOf(m_document->LineText(line), byte, m_tab_width);
    return Saturate(int64_t{TextLeft()} + static_cast<int64_t>(column) * CellWidth());
}

size_t CodeView::WordOffset() const
{
    return m_word_offset;
}

Point CodeView::CaretRootPoint() const
{
    const Point origin = RootOrigin();
    const Rectangle caret = CaretRectangle();
    return {Saturate(int64_t{origin.x} + caret.x),
            Saturate(int64_t{origin.y} + caret.y + caret.height)};
}

Rectangle CodeView::CaretRectangle() const
{
    const size_t line = CaretLine();
    return {ColumnX(line, m_caret - m_document->LineStart(line)), LineTop(line), Px(2),
            LineHeight()};
}

Size CodeView::Measure(int32_t available_width)
{
    Resync();
    const int64_t content =
        int64_t{TextLeft()} + static_cast<int64_t>(m_widest + 2) * CellWidth() + Px(8);
    int32_t width = Saturate(content);
    if (available_width > 0 && available_width < (1 << 24))
    {
        width = std::max(width, available_width);
    }
    return {width, Saturate(LineTop(m_document->LineCount()) + Px(PaddingY))};
}

bool CodeView::Focusable() const
{
    return true;
}

bool CodeView::ShowsFocusRing() const
{
    return false;
}

bool CodeView::StateAffectsPaint() const
{
    return true;
}

bool CodeView::FramedContent() const
{
    return true;
}

ScrollView* CodeView::Holder() const
{
    Widget* holder = Parent();
    Widget* viewport = holder != nullptr ? holder->Parent() : nullptr;
    Widget* view = viewport != nullptr ? viewport->Parent() : nullptr;
    if (view == nullptr || view->GetRole() != Role::ScrollView)
    {
        return nullptr;
    }
    ScrollView* scroll = static_cast<ScrollView*>(view);
    return scroll->Content() == this ? scroll : nullptr;
}

Point CodeView::RootOrigin() const
{
    int64_t x = 0;
    int64_t y = 0;
    for (const Widget* widget = this; widget != nullptr; widget = widget->Parent())
    {
        const Rectangle bounds = widget->Bounds();
        x += bounds.x;
        y += bounds.y;
    }
    return {Saturate(x), Saturate(y)};
}

size_t CodeView::OffsetAtPoint(Point point) const
{
    const int64_t row = (int64_t{point.y} - Px(PaddingY)) / LineHeight();
    const size_t line = point.y < Px(PaddingY)
                            ? 0
                            : static_cast<size_t>(std::min<int64_t>(
                                  row, static_cast<int64_t>(m_document->LineCount()) - 1));
    const int64_t cell = CellWidth();
    const int64_t column = std::max<int64_t>(0, (int64_t{point.x} - TextLeft() + cell / 2) / cell);
    return m_document->LineStart(line) + Editor::Document::ByteAtColumn(m_document->LineText(line),
                                                                        static_cast<size_t>(column),
                                                                        m_tab_width);
}

void CodeView::RevealCaret()
{
    Rectangle area = CaretRectangle();
    const size_t line = CaretLine();
    if (line == 0)
    {
        area.height += area.y;
        area.y = 0;
    }
    area.x = std::max(0, area.x - TextLeft());
    area.width += TextLeft();
    Reveal(area);
}

void CodeView::Moved(const Snapshot& before, bool keep_goal)
{
    if (!keep_goal)
    {
        m_goal_column = -1;
    }
    if (m_caret == before.caret && m_anchor == before.anchor)
    {
        return;
    }
    m_document->Break();
    Invalidate();
    RevealCaret();
    RestartBlink();
    Notify(SemanticEvent::Caret);
    if (m_on_caret)
    {
        m_on_caret();
    }
}

void CodeView::Touched(const Snapshot& before, bool edited)
{
    if (!edited)
    {
        Moved(before);
        return;
    }
    m_revision = m_document->Revision();
    m_goal_column = -1;
    InvalidateLayout();
    Invalidate();
    RevealCaret();
    RestartBlink();
    Notify(SemanticEvent::Text);
    if (m_on_changed)
    {
        m_on_changed();
    }
    if (m_on_caret)
    {
        m_on_caret();
    }
}

void CodeView::RestartBlink()
{
    CancelBlink();
    m_caret_lit = true;
    if (Focused() && Active() && !ReduceMotion())
    {
        m_blink_timer = m_window.AddRepeating(BlinkMs, [this] { Blink(); }, this);
    }
}

void CodeView::CancelBlink()
{
    if (m_blink_timer != 0)
    {
        m_window.CancelTimer(m_blink_timer);
        m_blink_timer = 0;
    }
}

void CodeView::Blink()
{
    if (!Focused() || !Active() || ReduceMotion())
    {
        CancelBlink();
        m_caret_lit = true;
        Invalidate(CaretRectangle());
        return;
    }
    m_caret_lit = !m_caret_lit;
    Invalidate(CaretRectangle());
}

void CodeView::StopDrag()
{
    m_dragging = false;
    if (m_drag_timer != 0)
    {
        m_window.CancelTimer(m_drag_timer);
        m_drag_timer = 0;
    }
}

void CodeView::DragTo(Point root_point)
{
    const Point origin = RootOrigin();
    const size_t offset = OffsetAtPoint(
        {Saturate(int64_t{root_point.x} - origin.x), Saturate(int64_t{root_point.y} - origin.y)});
    if (offset == m_caret)
    {
        return;
    }
    const Snapshot before{m_caret, m_anchor};
    m_caret = offset;
    Moved(before);
}

void CodeView::OnFocus(bool focused)
{
    if (ScrollView* holder = Holder())
    {
        holder->Invalidate();
    }
    if (focused)
    {
        RestartBlink();
        RevealCaret();
    }
    else
    {
        CancelBlink();
        StopDrag();
        m_caret_lit = true;
        m_preedit.clear();
    }
    Invalidate();
}

bool CodeView::OnPointer(const PointerEvent& event)
{
    switch (event.kind)
    {
    case PointerKind::Press:
    {
        if (event.button != Button::Left)
        {
            return false;
        }
        const ScrollView* holder = Holder();
        const int32_t gutter_left = holder != nullptr ? holder->ViewportRectangle().x : 0;
        const Snapshot before{m_caret, m_anchor};
        const size_t offset = OffsetAtPoint(event.position);
        const size_t line = m_document->LineOf(offset);
        if (m_show_gutter && m_on_gutter && event.position.x < gutter_left + GutterWidth())
        {
            m_on_gutter(line);
            return true;
        }
        if (m_on_word_click &&
            (Has(event.modifiers, Modifier::Control) || Has(event.modifiers, Modifier::Super)))
        {
            size_t start = 0;
            const std::string word = WordAtPoint(event.position, &start);
            m_word_offset = start;
            if (!word.empty() && m_on_word_click(word))
            {
                return true;
            }
        }
        if (event.click_count == 3)
        {
            m_anchor = m_document->LineStart(line);
            m_caret = std::min(m_document->LineEnd(line) + 1, m_document->Size());
        }
        else if (event.click_count == 2)
        {
            const std::string text = m_document->LineText(line);
            const size_t start = m_document->LineStart(line);
            m_anchor = start + Editor::WordStart(text, offset - start);
            m_caret = start + Editor::WordEnd(text, offset - start);
        }
        else
        {
            m_caret = offset;
            if (!Has(event.modifiers, Modifier::Shift))
            {
                m_anchor = offset;
            }
        }
        const Point origin = RootOrigin();
        m_drag_root = {Saturate(int64_t{origin.x} + event.position.x),
                       Saturate(int64_t{origin.y} + event.position.y)};
        m_dragging = true;
        if (m_drag_timer == 0)
        {
            m_drag_timer = m_window.AddRepeating(
                AutoScrollMs,
                [this]
                {
                    if (m_dragging)
                    {
                        DragTo(m_drag_root);
                    }
                    else
                    {
                        StopDrag();
                    }
                },
                this);
        }
        Moved(before);
        Invalidate();
        return true;
    }
    case PointerKind::Move:
    {
        if (!m_dragging)
        {
            if (m_on_word_hover)
            {
                size_t start = SIZE_MAX;
                const std::string word = WordAtPoint(event.position, &start);
                if (start != m_hover_word)
                {
                    m_hover_word = start;
                    m_word_offset = start;
                    m_on_word_hover(word);
                    m_window.RestartTooltip();
                }
            }
            return false;
        }
        const Point origin = RootOrigin();
        m_drag_root = {Saturate(int64_t{origin.x} + event.position.x),
                       Saturate(int64_t{origin.y} + event.position.y)};
        DragTo(m_drag_root);
        return true;
    }
    case PointerKind::Release:
        if (event.button != Button::Left || !m_dragging)
        {
            return false;
        }
        StopDrag();
        return true;
    case PointerKind::Cancel:
        StopDrag();
        return false;
    default:
        return false;
    }
}

bool CodeView::Edit(size_t offset, size_t length, std::string_view text)
{
    const size_t before_lines = m_document->LineCount();
    const size_t first = m_document->LineOf(offset);
    DropDiagnosticsFrom(first);
    bool changed = false;
    if (length != 0)
    {
        changed = m_document->Erase(offset, length) || changed;
    }
    if (!text.empty())
    {
        changed = m_document->Insert(offset, text) || changed;
    }
    const size_t after_lines = m_document->LineCount();
    m_highlighter.Edited(first, after_lines < before_lines ? before_lines - after_lines : 0,
                         after_lines > before_lines ? after_lines - before_lines : 0);
    const size_t last = std::min(
        after_lines - 1, first + (after_lines > before_lines ? after_lines - before_lines : 0));
    for (size_t line = first; line <= last; ++line)
    {
        m_widest = std::max(m_widest, m_document->LineEnd(line) - m_document->LineStart(line));
    }
    return changed;
}

bool CodeView::DeleteSelection()
{
    if (!HasSelection())
    {
        return false;
    }
    const size_t begin = std::min(m_caret, m_anchor);
    const bool changed = Edit(begin, std::max(m_caret, m_anchor) - begin, {});
    m_caret = m_anchor = begin;
    return changed;
}

void CodeView::InsertText(std::string_view text, bool typing)
{
    if (m_read_only || text.empty())
    {
        return;
    }
    const Snapshot before{m_caret, m_anchor};
    const bool grouped = HasSelection() || !typing;
    if (grouped)
    {
        m_document->BeginGroup();
    }
    DeleteSelection();
    const size_t before_lines = m_document->LineCount();
    const size_t first = m_document->LineOf(m_caret);
    DropDiagnosticsFrom(first);
    m_document->Insert(m_caret, text,
                       typing ? Editor::Document::Kind::Typing : Editor::Document::Kind::Command);
    const size_t after_lines = m_document->LineCount();
    m_highlighter.Edited(first, 0, after_lines - before_lines);
    for (size_t line = first; line < after_lines && line <= first + (after_lines - before_lines);
         ++line)
    {
        m_widest = std::max(m_widest, m_document->LineEnd(line) - m_document->LineStart(line));
    }
    m_caret = m_anchor = m_caret + text.size();
    if (grouped)
    {
        m_document->EndGroup();
    }
    Touched(before, true);
}

void CodeView::Newline()
{
    if (m_read_only)
    {
        return;
    }
    const Snapshot before{m_caret, m_anchor};
    m_document->BeginGroup();
    DeleteSelection();
    const size_t line = m_document->LineOf(m_caret);
    const size_t start = m_document->LineStart(line);
    const std::string text = m_document->LineText(line);
    const std::string prefix = text.substr(0, m_caret - start);
    const std::string indent =
        Editor::NextLineIndent(prefix, m_highlighter.GetLanguage(), m_tab_width, m_use_spaces);
    std::string insert = "\n" + indent;
    size_t caret_extra = insert.size();
    const char before_char = prefix.empty() ? '\0' : prefix.back();
    const char after_char = m_caret - start < text.size() ? text[m_caret - start] : '\0';
    if ((before_char == '{' && after_char == '}') || (before_char == '(' && after_char == ')') ||
        (before_char == '[' && after_char == ']'))
    {
        insert += "\n" + prefix.substr(0, Editor::IndentLength(prefix));
    }
    Edit(m_caret, 0, insert);
    m_caret = m_anchor = m_caret + caret_extra;
    m_document->EndGroup();
    Touched(before, true);
}

void CodeView::LineCommand(bool comment, bool outdent)
{
    if (m_read_only)
    {
        return;
    }
    const Snapshot before{m_caret, m_anchor};
    const size_t first = m_document->LineOf(std::min(m_caret, m_anchor));
    size_t last = m_document->LineOf(std::max(m_caret, m_anchor));
    if (HasSelection() && last > first &&
        std::max(m_caret, m_anchor) == m_document->LineStart(last))
    {
        --last;
    }
    Editor::LineEdit edit;
    if (comment)
    {
        edit = Editor::ToggleLineComment(*m_document, first, last, m_highlighter.GetLanguage());
    }
    else if (outdent)
    {
        edit = Editor::OutdentLines(*m_document, first, last, m_tab_width);
    }
    else
    {
        edit = Editor::IndentLines(*m_document, first, last, m_tab_width, m_use_spaces);
    }
    if (!edit.changed)
    {
        return;
    }
    m_highlighter.Reset();
    MeasureWidth();
    if (first == last && !HasSelection())
    {
        const size_t start = m_document->LineStart(first);
        const int64_t moved = static_cast<int64_t>(m_caret) + edit.total_delta;
        m_caret = m_anchor =
            static_cast<size_t>(std::max<int64_t>(static_cast<int64_t>(start), moved));
    }
    else
    {
        m_anchor = m_document->LineStart(first);
        m_caret = m_document->LineEnd(last);
    }
    Touched(before, true);
}

void CodeView::TabKey(bool shift)
{
    const size_t first = m_document->LineOf(std::min(m_caret, m_anchor));
    const size_t last = m_document->LineOf(std::max(m_caret, m_anchor));
    if (shift || first != last)
    {
        LineCommand(false, shift);
        return;
    }
    if (m_use_spaces)
    {
        const size_t column = CaretColumn();
        const size_t width = static_cast<size_t>(m_tab_width);
        InsertText(std::string(width - column % width, ' '), false);
    }
    else
    {
        InsertText("\t", false);
    }
}

void CodeView::MoveTo(size_t offset, bool extend)
{
    const Snapshot before{m_caret, m_anchor};
    m_caret = std::min(offset, m_document->Size());
    if (!extend)
    {
        m_anchor = m_caret;
    }
    Moved(before);
}

void CodeView::MoveVertically(int64_t lines, bool extend)
{
    const Snapshot before{m_caret, m_anchor};
    const size_t line = CaretLine();
    if (m_goal_column < 0)
    {
        m_goal_column = static_cast<int64_t>(CaretColumn());
    }
    const int64_t target = static_cast<int64_t>(line) + lines;
    if (target < 0)
    {
        m_caret = 0;
    }
    else if (target >= static_cast<int64_t>(m_document->LineCount()))
    {
        m_caret = m_document->Size();
    }
    else
    {
        const size_t index = static_cast<size_t>(target);
        m_caret = m_document->LineStart(index) +
                  Editor::Document::ByteAtColumn(m_document->LineText(index),
                                                 static_cast<size_t>(m_goal_column), m_tab_width);
    }
    if (!extend)
    {
        m_anchor = m_caret;
    }
    Moved(before, true);
}

void CodeView::MoveLine(bool end, bool extend)
{
    const size_t line = CaretLine();
    const size_t start = m_document->LineStart(line);
    if (end)
    {
        MoveTo(m_document->LineEnd(line), extend);
        return;
    }
    const size_t indent = start + Editor::IndentLength(m_document->LineText(line));
    MoveTo(m_caret == indent ? start : indent, extend);
}

void CodeView::MoveWord(bool forward, bool extend)
{
    const size_t line = CaretLine();
    const size_t start = m_document->LineStart(line);
    const std::string text = m_document->LineText(line);
    const size_t byte = m_caret - start;
    if (forward)
    {
        MoveTo(byte >= text.size() ? std::min(m_caret + 1, m_document->Size())
                                   : start + Editor::NextWord(text, byte),
               extend);
    }
    else
    {
        MoveTo(byte == 0 ? (m_caret > 0 ? m_caret - 1 : 0)
                         : start + Editor::PreviousWord(text, byte),
               extend);
    }
}

bool CodeView::Movement(const KeyEvent& event)
{
    const bool shift = Has(event.modifiers, Modifier::Shift);
    const bool super = Has(event.modifiers, Modifier::Super);
    const bool word =
        Has(event.modifiers, Modifier::Control) || Has(event.modifiers, Modifier::Alt);
    const int64_t page = std::max<int64_t>(
        1, (Holder() != nullptr ? Holder()->ViewportRectangle().height : 200) / LineHeight() - 1);
    switch (event.code)
    {
    case KeyLeft:
    case KeyRight:
    {
        const bool right = event.code == KeyRight;
        if (super)
        {
            MoveLine(right, shift);
        }
        else if (word)
        {
            MoveWord(right, shift);
        }
        else if (HasSelection() && !shift)
        {
            MoveTo(right ? std::max(m_caret, m_anchor) : std::min(m_caret, m_anchor), false);
        }
        else
        {
            const size_t line = CaretLine();
            const size_t start = m_document->LineStart(line);
            const std::string text = m_document->LineText(line);
            const size_t byte = m_caret - start;
            if (right)
            {
                MoveTo(byte >= text.size() ? std::min(m_caret + 1, m_document->Size())
                                           : start + Editor::Document::NextBoundary(text, byte),
                       shift);
            }
            else
            {
                MoveTo(byte == 0 ? (m_caret > 0 ? m_caret - 1 : 0)
                                 : start + Editor::Document::PrevBoundary(text, byte),
                       shift);
            }
        }
        return true;
    }
    case KeyUp:
    case KeyDown:
        if (super)
        {
            MoveTo(event.code == KeyUp ? 0 : m_document->Size(), shift);
        }
        else
        {
            MoveVertically(event.code == KeyUp ? -1 : 1, shift);
        }
        return true;
    case KeyPageUp:
    case KeyPageDown:
        MoveVertically(event.code == KeyPageUp ? -page : page, shift);
        return true;
    case KeyHome:
    case KeyEnd:
        if (Has(event.modifiers, Modifier::Control) || super)
        {
            MoveTo(event.code == KeyHome ? 0 : m_document->Size(), shift);
        }
        else
        {
            MoveLine(event.code == KeyEnd, shift);
        }
        return true;
    default:
        return false;
    }
}

void CodeView::Paste(const std::string& text)
{
    InsertText(text, false);
}

bool CodeView::OnKey(const KeyEvent& event)
{
    if (event.action == KeyAction::Release)
    {
        return true;
    }
    Resync();
    m_preedit.clear();
    const bool command =
        Has(event.modifiers, Modifier::Control) || Has(event.modifiers, Modifier::Super);
    const bool shift = Has(event.modifiers, Modifier::Shift);
    const bool armed = m_escape_armed;
    m_escape_armed = false;
    if (event.code == KeyEscapeCode)
    {
        m_escape_armed = true;
        return false;
    }
    if (event.code == KeyTab && !command && !Has(event.modifiers, Modifier::Alt))
    {
        if (armed || m_read_only)
        {
            return false;
        }
        TabKey(shift);
        return true;
    }
    if (Movement(event))
    {
        return true;
    }
    if (command)
    {
        switch (event.code)
        {
        case KeyA:
            SelectAll();
            return true;
        case KeyC:
            if (HasSelection())
            {
                Clipboard::Set(Selected());
            }
            return true;
        case KeyX:
            if (m_read_only)
            {
                return false;
            }
            if (HasSelection())
            {
                Clipboard::Set(Selected());
                const Snapshot before{m_caret, m_anchor};
                m_document->BeginGroup();
                DeleteSelection();
                m_document->EndGroup();
                Touched(before, true);
            }
            return true;
        case KeyV:
            if (m_read_only)
            {
                return false;
            }
            if (const std::optional<std::string> text =
                    Clipboard::Ask(this, [this](const std::string& answer) { Paste(answer); }))
            {
                Paste(*text);
            }
            return true;
        case KeyZ:
            if (shift)
            {
                Redo();
            }
            else
            {
                Undo();
            }
            return true;
        case KeyY:
            Redo();
            return true;
        case KeySlash:
            LineCommand(true, false);
            return true;
        case KeyRightBracket:
            LineCommand(false, false);
            return true;
        case KeyLeftBracket:
            LineCommand(false, true);
            return true;
        default:
            break;
        }
    }
    if (m_read_only)
    {
        return false;
    }
    if (event.code == KeyEnter || event.code == KeypadEnter)
    {
        Newline();
        return true;
    }
    if (event.code == KeyBackspace || event.code == KeyDelete)
    {
        const bool back = event.code == KeyBackspace;
        const Snapshot before{m_caret, m_anchor};
        m_document->BeginGroup();
        if (!HasSelection())
        {
            const size_t line = CaretLine();
            const size_t start = m_document->LineStart(line);
            const std::string text = m_document->LineText(line);
            const size_t byte = m_caret - start;
            size_t target;
            if (back)
            {
                if (byte == 0)
                {
                    target = m_caret > 0 ? m_caret - 1 : 0;
                }
                else if (command || Has(event.modifiers, Modifier::Alt))
                {
                    target = start + Editor::PreviousWord(text, byte);
                }
                else
                {
                    target = start + Editor::Document::PrevBoundary(text, byte);
                }
            }
            else if (byte >= text.size())
            {
                target = std::min(m_caret + 1, m_document->Size());
            }
            else if (command || Has(event.modifiers, Modifier::Alt))
            {
                target = start + Editor::NextWord(text, byte);
            }
            else
            {
                target = start + Editor::Document::NextBoundary(text, byte);
            }
            m_anchor = target;
        }
        const size_t begin = std::min(m_caret, m_anchor);
        const size_t end = std::max(m_caret, m_anchor);
        Edit(begin, end - begin, {});
        m_caret = m_anchor = begin;
        m_document->EndGroup();
        Touched(before, end != begin);
        return true;
    }
    return false;
}

bool CodeView::OnText(char32_t code_point)
{
    if (m_read_only || code_point < 0x20 || code_point == 0x7f)
    {
        return false;
    }
    char bytes[4];
    const size_t length = Text::EncodeUtf8(code_point, bytes);
    InsertText(std::string_view(bytes, length), true);
    return true;
}

bool CodeView::OnCommit(std::string_view text)
{
    m_preedit.clear();
    if (m_read_only)
    {
        return false;
    }
    InsertText(text, false);
    return true;
}

bool CodeView::OnPreedit(const Preedit& preedit)
{
    m_preedit.assign(preedit.text);
    Invalidate();
    return !m_read_only;
}

void CodeView::OnPreeditEnd()
{
    m_preedit.clear();
    Invalidate();
}

bool CodeView::TextInput(TextInputInfo* info) const
{
    if (m_read_only)
    {
        return false;
    }
    info->purpose = PurposeNormal;
    info->caret = CaretRectangle();
    return true;
}

Point CodeView::ContextPoint() const
{
    const Rectangle caret = CaretRectangle();
    return {caret.x, caret.y + caret.height / 2};
}

bool CodeView::Describe(uint32_t sub, SemanticNode* node) const
{
    if (!Widget::Describe(sub, node))
    {
        return false;
    }
    node->states |= Mask(State::Multiline) | (m_read_only ? Mask(State::ReadOnly) : 0) |
                    (m_preedit.empty() ? 0 : Mask(State::Composing));
    if (m_document->Size() <= DescribeLimit)
    {
        // The node holds views of these strings: a move-assign would free the buffer a
        // reader still points into, so only change them when the text differs, by copy.
        const std::string text = m_document->Text();
        if (m_described != text)
        {
            m_described.assign(text);
        }
        node->value = m_described;
    }
    if (!m_diagnostics.empty())
    {
        const std::string marks = std::to_string(m_diagnostics.size()) + " marked";
        if (m_marks_text != marks)
        {
            m_marks_text.assign(marks);
        }
        node->description = m_marks_text;
        node->states |= Mask(State::Invalid);
    }
    node->text_length = static_cast<uint32_t>(m_document->Size());
    node->caret = static_cast<uint32_t>(m_caret);
    node->anchor = static_cast<uint32_t>(m_anchor);
    node->actions |= AllowedActions(Mask(Action::SetSelection) | Mask(Action::ShowMenu) |
                                    (m_read_only ? 0 : Mask(Action::SetText)));
    return true;
}

bool CodeView::Perform(uint32_t sub, Action action, int32_t value, std::string_view text)
{
    if (sub != 0)
    {
        return false;
    }
    if (action == Action::SetText)
    {
        if (m_read_only)
        {
            return false;
        }
        const Snapshot before{m_caret, m_anchor};
        m_document->BeginGroup();
        m_document->Erase(0, m_document->Size());
        m_document->Insert(0, text);
        m_document->EndGroup();
        m_caret = m_anchor = m_document->Size();
        DocumentChanged();
        Touched(before, true);
        return true;
    }
    if (action == Action::SetSelection)
    {
        if (value < 0)
        {
            return false;
        }
        uint32_t anchor = static_cast<uint32_t>(value);
        if (!text.empty() && !ParseDecimal(text, &anchor))
        {
            return false;
        }
        SetSelection(anchor, static_cast<size_t>(value));
        return true;
    }
    return Widget::Perform(sub, action, value, text);
}

void CodeView::DrawRun(Graphics::Canvas& canvas, std::string_view text, size_t from, size_t to,
                       int32_t top, Graphics::Color color)
{
    const Text::Style style = TextStyle(TypeRole::Mono);
    const int32_t cell = CellWidth();
    const size_t tab = static_cast<size_t>(m_tab_width);
    size_t column = Editor::Document::ColumnOf(text, from, m_tab_width);
    size_t index = from;
    while (index < to)
    {
        if (text[index] == '\t')
        {
            column += tab - column % tab;
            ++index;
            continue;
        }
        size_t end = index;
        while (end < to && text[end] != '\t')
        {
            ++end;
        }
        const std::string_view piece = text.substr(index, end - index);
        const int32_t x = Saturate(int64_t{TextLeft()} + static_cast<int64_t>(column) * cell);
        const Text::Layout& layout = m_cache.Lay(piece, style);
        canvas.DrawLayout(layout, {x, top, m_cache.Width(piece, style) + cell, LineHeight()},
                          color);
        column += Editor::Document::ColumnOf(piece, piece.size(), m_tab_width);
        index = end;
    }
}

void CodeView::PaintLine(Graphics::Canvas& canvas, const Theme& theme, size_t line, int32_t top)
{
    const int32_t height = LineHeight();
    const int32_t cell = CellWidth();
    const size_t start = m_document->LineStart(line);
    const size_t end = m_document->LineEnd(line);
    const std::string text = m_document->LineText(line);
    const int32_t width = Bounds().width;
    auto fill = [&](size_t from, size_t to, bool through_newline, Graphics::Color color)
    {
        const size_t a = std::max(from, start);
        const size_t b = std::min(to, end);
        if (a > b || (a == b && !(through_newline && to > end)))
        {
            return;
        }
        const int32_t x0 = ColumnX(line, a - start);
        int32_t x1 = ColumnX(line, b - start);
        if (through_newline && to > end)
        {
            x1 += cell / 2 + 1;
        }
        canvas.FillRectangle({x0, top, std::max(1, x1 - x0), height}, color);
    };
    if (line == CaretLine() && !HasSelection())
    {
        canvas.FillRectangle({0, top, width, height}, theme.raised);
    }
    if (m_execution_line == line)
    {
        canvas.FillRectangle({0, top, width, height}, Graphics::WithAlpha(theme.accent, 56));
    }
    if (!m_matches.empty())
    {
        auto it = std::lower_bound(m_matches.begin(), m_matches.end(), start,
                                   [](const Editor::Match& match, size_t value)
                                   { return match.offset + match.length < value; });
        for (; it != m_matches.end() && it->offset <= end; ++it)
        {
            fill(it->offset, it->offset + it->length, false,
                 Graphics::WithAlpha(theme.warn, it->offset == m_current_match ? 230 : 110));
        }
    }
    if (HasSelection())
    {
        fill(std::min(m_caret, m_anchor), std::max(m_caret, m_anchor), true, theme.accent_soft);
    }
    else if (const auto pair = Editor::MatchBracket(*m_document, m_caret))
    {
        for (const size_t at : {pair->near, pair->far})
        {
            if (at >= start && at < end)
            {
                fill(at, at + 1, false, Graphics::WithAlpha(theme.accent, 90));
            }
        }
    }
    m_highlighter.Spans(*m_document, line, m_spans);
    size_t cursor = 0;
    Graphics::Color plain = theme.text;
    if (m_line_tone)
    {
        if (const std::optional<Tone> tone = m_line_tone(line))
        {
            plain = ToneColor(theme, *tone);
        }
    }
    for (const Editor::Span& span : m_spans)
    {
        const size_t begin = std::min(span.begin, text.size());
        const size_t finish = std::min(span.end, text.size());
        if (begin < cursor || begin >= finish)
        {
            continue;
        }
        DrawRun(canvas, text, cursor, begin, top, plain);
        DrawRun(canvas, text, begin, finish, top, ToneColor(theme, ToneOf(span.token)));
        cursor = finish;
    }
    DrawRun(canvas, text, cursor, text.size(), top, plain);
    if (!m_diagnostics.empty())
    {
        PaintDiagnostics(canvas, theme, line, top, text);
    }
    ++m_painted;
}

void CodeView::PaintDiagnostics(Graphics::Canvas& canvas, const Theme& theme, size_t line,
                                int32_t top, const std::string& text)
{
    const Editor::Diagnostic* diagnostic = DiagnosticOnLine(line);
    if (diagnostic == nullptr)
    {
        return;
    }
    const Graphics::Color color =
        diagnostic->severity == Editor::Severity::Error ? theme.bad : theme.warn;
    const int32_t cell = CellWidth();
    size_t begin = 0;
    size_t end = text.size();
    if (diagnostic->column != 0 && diagnostic->column - 1 <= text.size())
    {
        begin = diagnostic->column - 1;
        end = begin;
        auto word = [&](size_t at)
        { return std::isalnum(static_cast<unsigned char>(text[at])) != 0 || text[at] == '_'; };
        while (end < text.size() && word(end))
        {
            ++end;
        }
        if (end == begin)
        {
            end = std::min(begin + 1, text.size());
        }
    }
    else
    {
        while (begin < text.size() && (text[begin] == ' ' || text[begin] == '\t'))
        {
            ++begin;
        }
    }
    int32_t x0 = ColumnX(line, begin);
    int32_t x1 = ColumnX(line, end);
    if (x1 <= x0)
    {
        x1 = x0 + cell;
    }
    const int32_t step = std::max(2, Px(2));
    const int32_t thickness = std::max(1, Px(1));
    const int32_t base = top + LineHeight() - 2 * thickness;
    bool low = false;
    for (int32_t x = x0; x < x1; x += step, low = !low)
    {
        canvas.FillRectangle({x, base + (low ? thickness : 0), std::min(step, x1 - x), thickness},
                             color);
    }
    const Text::Style style = TextStyle(TypeRole::Body);
    const int32_t left = ColumnX(line, text.size()) + 2 * cell;
    const int32_t room = Bounds().width - left;
    if (room > cell)
    {
        canvas.DrawLayout(m_cache.Lay(diagnostic->message, style), {left, top, room, LineHeight()},
                          color);
    }
}

void CodeView::PaintGutter(Graphics::Canvas& canvas, const Theme& theme, size_t first, size_t last)
{
    const ScrollView* holder = Holder();
    const int32_t left = holder != nullptr ? holder->ViewportRectangle().x : 0;
    const int32_t gutter = GutterWidth();
    const Rectangle clip = canvas.Clip();
    const int64_t clip_top = int64_t{clip.y} - canvas.OriginY();
    canvas.FillRectangle({left, Saturate(clip_top), gutter, clip.height}, theme.sunken);
    canvas.FillRectangle({left + gutter, Saturate(clip_top), Px(1), clip.height}, theme.line);
    const Text::Style style = TextStyle(TypeRole::Mono);
    const int32_t cell = CellWidth();
    const size_t current = CaretLine();
    for (size_t line = first; line <= last; ++line)
    {
        bool breakpoint_here = false;
        if (std::binary_search(m_breakpoint_lines.begin(), m_breakpoint_lines.end(), line))
        {
            // Xcode-style tag: a rounded body whose right side narrows to a point.
            const int32_t height = LineHeight() - Px(2);
            const int32_t point = height / 2;
            const int32_t x = left + Px(2);
            const int32_t width = gutter - Px(4);
            const int32_t top = LineTop(line) + Px(1);
            const Graphics::Color border = Graphics::Rgb(0x9a, 0x1c, 0x1c);
            const auto tag = [&](int32_t inset, Graphics::Color color)
            {
                const int32_t body = width - point;
                canvas.FillRoundedRectangle({x + inset, top + inset, body, height - 2 * inset},
                                            Px(3), color);
                for (int32_t column = 0; column < point; ++column)
                {
                    const int32_t span = height - 2 * inset - (height * column) / point;
                    if (span > 0)
                    {
                        canvas.FillRectangle({x + body - Px(3) + inset + column,
                                              top + inset + (height - 2 * inset - span) / 2, 1,
                                              span},
                                             color);
                    }
                }
            };
            tag(0, border);
            tag(Px(1), std::binary_search(m_pending_breakpoint_lines.begin(),
                                          m_pending_breakpoint_lines.end(), line)
                           ? theme.sunken
                           : theme.bad);
            breakpoint_here = true;
        }
        if (m_execution_line == line)
        {
            // A right-pointing arrow: columns that shrink to the tip.
            const int32_t unit = Px(1);
            const int32_t arrow = 9;
            const int32_t x = left + Px(11);
            const int32_t y = LineTop(line) + (LineHeight() - arrow * unit) / 2;
            for (int32_t column = 0; column < (arrow + 1) / 2; ++column)
            {
                const int32_t span = arrow - column * 2;
                canvas.FillRectangle({x + column * unit, y + column * unit, unit, span * unit},
                                     theme.accent);
            }
        }
        if (const Editor::Diagnostic* diagnostic = DiagnosticOnLine(line))
        {
            const int32_t size = Px(7);
            canvas.FillRoundedRectangle(
                {left + Px(3), LineTop(line) + (LineHeight() - size) / 2, size, size}, size / 2,
                diagnostic->severity == Editor::Severity::Error ? theme.bad : theme.warn);
        }
        if (std::binary_search(m_bookmark_lines.begin(), m_bookmark_lines.end(), line))
        {
            canvas.FillRectangle(
                {left + gutter - Px(3), LineTop(line) + Px(2), Px(3), LineHeight() - Px(4)},
                theme.accent);
        }
        const std::string number = std::to_string(line + 1);
        const int32_t x =
            left + gutter - Px(GutterPadding) - static_cast<int32_t>(number.size()) * cell;
        canvas.DrawLayout(
            m_cache.Lay(number, style),
            {x, LineTop(line), static_cast<int32_t>(number.size()) * cell + cell, LineHeight()},
            breakpoint_here   ? Graphics::Rgb(0xff, 0xff, 0xff)
            : line == current ? theme.text
                              : theme.muted);
    }
}

void CodeView::PaintView(Graphics::Canvas& canvas, const Theme& theme)
{
    Resync();
    const Rectangle bounds = Bounds();
    canvas.FillRectangle({0, 0, bounds.width, bounds.height}, theme.sunken);
    const Rectangle clip = canvas.Clip();
    const int64_t clip_top = int64_t{clip.y} - canvas.OriginY();
    const int64_t height = LineHeight();
    const int64_t count = static_cast<int64_t>(m_document->LineCount());
    const int64_t first = std::clamp<int64_t>((clip_top - Px(PaddingY)) / height, 0, count - 1);
    const int64_t last =
        std::clamp<int64_t>((clip_top + clip.height - Px(PaddingY)) / height, 0, count - 1);
    for (int64_t line = first; line <= last; ++line)
    {
        PaintLine(canvas, theme, static_cast<size_t>(line), LineTop(static_cast<size_t>(line)));
    }
    if (Focused() && (m_caret_lit || ReduceMotion()) && !HasSelection())
    {
        canvas.FillRectangle(CaretRectangle(), theme.text);
    }
    if (!m_preedit.empty())
    {
        const Rectangle caret = CaretRectangle();
        const Text::Style style = TextStyle(TypeRole::Mono);
        canvas.FillRectangle({caret.x, caret.y, m_cache.Width(m_preedit, style), caret.height},
                             theme.sunken);
        canvas.DrawLayout(m_cache.Lay(m_preedit, style),
                          {caret.x, caret.y, m_cache.Width(m_preedit, style) + 8, caret.height},
                          theme.text);
        canvas.FillRectangle(
            {caret.x, caret.y + caret.height - 1, m_cache.Width(m_preedit, style), 1}, theme.text);
    }
    if (m_show_gutter)
    {
        PaintGutter(canvas, theme, static_cast<size_t>(first), static_cast<size_t>(last));
    }
}

void CodeView::Paint(Graphics::Canvas& canvas, const PaintContext& context)
{
    PaintView(canvas, context.theme);
}

} // namespace FeatherOS::UI
