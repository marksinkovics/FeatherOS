#ifndef FEATHEROS_USER_UI_TEXT_BUFFER_H
#define FEATHEROS_USER_UI_TEXT_BUFFER_H

#include "../text/layout.h"
#include "text_input.h"

#include <stddef.h>
#include <stdint.h>

#include <string>
#include <string_view>

namespace FeatherOS::UI
{

// The text of a field or an area and its caret and selection: valid UTF-8 in a std::string, the
// caret and the anchor byte offsets that are always on a character boundary. The selection is
// between them. Every operation steps over the continuation bytes next to the caret, so a
// character costs O(1) wherever it is; text/utf8's boundary functions, which count from the start,
// serve only as the tests' oracle. A character is one code point.
//
// While an input method composes, the buffer also holds a preedit: display text that is not part of
// the buffer's text (design 1.11). Text(), Size(), Selected() and LastEdit() never include it; a
// control lays out DisplayText(). Every operation that edits or moves the caret ends the
// composition first by making the preedit text, so a composition that ends any other way leaves
// exactly what was shown.
//
// Input that does not fit the limit is refused whole and changes nothing. Invalid UTF-8 never gets
// in: Paste and SetText replace each maximal invalid subpart with U+FFFD, and the limit applies to
// the repaired text.
class TextBuffer
{
public:
    static constexpr size_t FieldLimit = 1024;
    static constexpr size_t AreaLimit = 256 * 1024;

    // `limit` is in bytes. Only a multiline buffer holds newlines.
    explicit TextBuffer(size_t limit = FieldLimit, bool multiline = false);

    const std::string& Text() const;
    size_t Size() const;
    size_t Limit() const;
    bool Multiline() const;
    size_t Caret() const;
    size_t Anchor() const;
    bool HasSelection() const;
    size_t SelectionBegin() const;
    size_t SelectionEnd() const;
    std::string_view Selected() const;

    // The text as Paste and SetText take it: invalid UTF-8 becomes U+FFFD; C0 controls, DEL and
    // (in a field) every newline and what follows it are dropped; "\r\n" loses its "\r". Stops once
    // the result is longer than `stop_after`.
    static std::string Sanitize(std::string_view text, bool multiline,
                                size_t stop_after = SIZE_MAX);

    // The text becomes `text` repaired, the caret at its end; false when it does not fit.
    bool SetText(std::string_view text);
    // The storage for the whole limit at once, so that the text never moves while it grows: a
    // secret is then in one place for Wipe to clear.
    void ReserveLimit();
    // Overwrites the text and the preedit with zeros, then empties both; the caret goes to 0.
    void Wipe();
    // One typed character in place of the selection. False for a code point that is not a
    // character (a control, a surrogate, past U+10FFFF), for a newline in a field, and for a full
    // buffer.
    bool Insert(char32_t code_point);
    // Repaired text in place of the selection. False, and nothing changes, when it comes to nothing
    // or does not fit.
    bool Paste(std::string_view text);

    // Each deletes the selection if there is one, else a character or a word; false when there was
    // nothing to delete.
    bool Backspace();
    bool Delete();
    bool BackspaceWord();
    bool DeleteWord();
    bool DeleteSelection();

    // A move without `extend` collapses the selection: Left and Right go to its start and end.
    // With `extend` the anchor stays.
    void MoveLeft(bool extend);
    void MoveRight(bool extend);
    // To the start of the word before the caret, or the end of the word after it; see WordLeft.
    void MoveWordLeft(bool extend);
    void MoveWordRight(bool extend);
    // The start and end of the caret's line (a newline ends a line).
    void MoveHome(bool extend);
    void MoveEnd(bool extend);
    void MoveToStart(bool extend);
    void MoveToEnd(bool extend);
    // A byte offset, clamped to the text and moved back to the start of its character.
    void MoveTo(size_t offset, bool extend);
    void SelectAll();
    // Selects the run of one kind of character (letters and digits, spaces, other marks) around
    // `offset`, as a double click does; a newline selects itself alone.
    void SelectWordAt(size_t offset);

    // Offsets of the unit boundaries, local steps. WordLeft and WordRight are Text::PreviousWord
    // and Text::NextWord of the text: letters, digits, underscore and every non-ASCII letter are
    // one kind, punctuation and symbols another, so "a.b" has three words.
    size_t PreviousBoundary(size_t offset) const;
    size_t NextBoundary(size_t offset) const;
    size_t WordLeft(size_t offset) const;
    size_t WordRight(size_t offset) const;
    size_t LineStart(size_t offset) const;
    size_t LineEnd(size_t offset) const;

    // Bytes looked at while stepping over characters, for the tests' count of work.
    uint64_t Steps() const;

    // What the last operation that changed the text did, in the old text's offsets: `removed`
    // bytes at `begin` became `inserted` bytes. A layout that keeps an index of the text patches
    // it with this. SetText reports the whole text.
    struct Edit
    {
        size_t begin = 0;
        size_t removed = 0;
        size_t inserted = 0;
    };
    const Edit& LastEdit() const;

    // The preedit goes in at the caret, a selection being deleted first (an edit of its own).
    // False, and nothing changes, for text that is not valid UTF-8 without controls, over
    // PreeditLimit bytes, with an offset that is not a boundary or out of order, or when it and the
    // text together pass the limit. An empty text is ClearPreedit.
    bool SetPreedit(const Preedit& preedit);
    // The preedit becomes text at the caret: one edit, the caret after it. False when not
    // composing.
    bool CommitPreedit();
    // Drops the preedit and leaves the text as it was.
    void ClearPreedit();
    bool Composing() const;
    // Text() with the preedit at the caret.
    std::string_view DisplayText() const;
    const std::string& DisplayString() const;
    // The offset of the text's offset in the display text: an offset after the caret moves behind
    // the preedit, and the caret itself stays before it.
    size_t ToDisplay(size_t offset) const;
    // The text's offset of a display offset; inside the preedit and just after it, the caret.
    size_t FromDisplay(size_t offset) const;
    // Where the caret is drawn in the display text: the preedit's cursor while composing.
    size_t DisplayCaret() const;
    // The preedit and its converted segment, for Text::Layout::Options; none unless composing.
    void Decorations(Text::Decoration out[2]) const;

private:
    std::string m_text;
    size_t m_limit;
    bool m_multiline;
    size_t m_caret;
    size_t m_anchor;
    mutable uint64_t m_steps;
    Edit m_edit;
    bool m_composing;
    std::string m_preedit;
    std::string m_display;
    uint32_t m_cursor_begin;
    uint32_t m_cursor_end;
    uint32_t m_segment_begin;
    uint32_t m_segment_end;

    bool Replace(size_t begin, size_t end, std::string_view piece);
    bool EraseRange(size_t begin, size_t end);
    void Move(size_t offset, bool extend);
    void EndComposition();
};

} // namespace FeatherOS::UI

#endif
