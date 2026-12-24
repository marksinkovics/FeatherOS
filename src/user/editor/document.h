#ifndef FEATHEROS_USER_EDITOR_DOCUMENT_H
#define FEATHEROS_USER_EDITOR_DOCUMENT_H

#include <stddef.h>
#include <stdint.h>

#include <string>
#include <string_view>
#include <vector>

namespace FeatherOS::Editor
{

// The editor's text model: a piece table over the loaded bytes and an append-only add buffer,
// with a line index and an undo history kept as text edits, so the pieces can be flattened at any
// time. Inside the model a line ends at '\n' only; a file that is mostly CRLF is loaded with its
// CRLF turned into LF and written back with CRLF (Serialize). A lone '\r' stays text.
//
// Offsets are bytes of the internal text. Edits clamp their offsets to the text; keeping them on
// UTF-8 boundaries is the caller's job (PrevBoundary and NextBoundary).
class Document
{
public:
    enum class Eol : uint8_t
    {
        Lf,
        Crlf,
    };

    // A run of typed characters or deleted characters at one place joins the previous edit's undo
    // group; Command edits and everything inside BeginGroup/EndGroup form groups of their own.
    enum class Kind : uint8_t
    {
        Typing,
        Command,
    };

    // Past this many pieces the table is flattened into one piece.
    static constexpr size_t MaxPieces = 1024;

    Document();

    void Load(std::string_view bytes);
    size_t Size() const;
    std::string Text() const;
    std::string Substr(size_t offset, size_t length) const;
    // The text as written to disk, with the document's line ending.
    std::string Serialize() const;
    Eol LineEnding() const;
    void SetLineEnding(Eol eol);
    // True when a loaded file had both endings.
    bool MixedLineEndings() const;

    // The number of lines: one more than the newlines; a text that ends with a newline has an
    // empty last line.
    size_t LineCount() const;
    // The line's first byte, and the byte its text ends at (before the newline).
    size_t LineStart(size_t line) const;
    size_t LineEnd(size_t line) const;
    std::string LineText(size_t line) const;
    // The line holding `offset`; an offset after a newline belongs to the next line.
    size_t LineOf(size_t offset) const;
    // `count` lines from `first`, clipped at the end, without their newlines.
    std::vector<std::string> Lines(size_t first, size_t count) const;

    // Returns false when nothing changed (empty text, nothing to erase).
    bool Insert(size_t offset, std::string_view text, Kind kind = Kind::Command);
    bool Erase(size_t offset, size_t length, Kind kind = Kind::Command);
    bool Replace(size_t offset, size_t length, std::string_view text);

    void BeginGroup();
    void EndGroup();
    // Ends coalescing: the next typed character starts a new undo step.
    void Break();

    bool CanUndo() const;
    bool CanRedo() const;
    // Each returns the offset the caret belongs at afterwards.
    size_t Undo();
    size_t Redo();

    bool Dirty() const;
    void MarkSaved();
    // Bumps on every change, undo and load, for caches keyed to the text.
    uint64_t Revision() const;

    // Code point columns (a tab advances to the next multiple of `tab_width`).
    static size_t NextBoundary(std::string_view text, size_t offset);
    static size_t PrevBoundary(std::string_view text, size_t offset);
    static size_t ColumnOf(std::string_view line, size_t byte, int tab_width);
    // The byte at `column`, or the line's end; a column inside a tab lands before it.
    static size_t ByteAtColumn(std::string_view line, size_t column, int tab_width);

private:
    struct Piece
    {
        bool added;
        size_t start;
        size_t length;
    };

    struct Edit
    {
        size_t offset;
        std::string removed;
        std::string inserted;
        uint64_t group;
    };

    void Reset(std::string&& text);
    void RebuildLines();
    void Flatten();
    size_t PieceAt(size_t offset) const;
    void EnsurePrefix() const;
    void RawInsert(size_t offset, std::string_view text);
    void RawErase(size_t offset, size_t length);
    void Record(size_t offset, std::string removed, std::string inserted, Kind kind);
    void Touch();

    std::string m_original;
    std::string m_added;
    std::vector<Piece> m_pieces;
    mutable std::vector<size_t> m_prefix;
    mutable bool m_prefix_valid = false;
    size_t m_size = 0;
    std::vector<size_t> m_lines;

    Eol m_eol = Eol::Lf;
    bool m_mixed = false;

    std::vector<Edit> m_history;
    size_t m_cursor = 0;
    uint64_t m_next_group = 1;
    int m_group_depth = 0;
    uint64_t m_open_group = 0;
    bool m_coalesce = false;
    size_t m_saved_cursor = 0;
    bool m_saved_valid = true;
    uint64_t m_revision = 0;
};

} // namespace FeatherOS::Editor

#endif
