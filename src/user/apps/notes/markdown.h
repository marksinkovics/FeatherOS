#ifndef FEATHEROS_USER_APPS_NOTES_MARKDOWN_H
#define FEATHEROS_USER_APPS_NOTES_MARKDOWN_H

#include "user/ui/controls/text_area.h"

#include <stddef.h>
#include <stdint.h>

#include <string>
#include <string_view>
#include <vector>

namespace FeatherOS::NotesApp
{

enum class MarkdownKind : uint8_t
{
    Heading,
    // The `*` or `_` delimiters of bold and italic text.
    Marker,
    Code,
    Bullet,
    Link,
    Quote,
};

struct MarkdownSpan
{
    size_t begin;
    size_t end;
    MarkdownKind kind;

    bool operator==(const MarkdownSpan&) const = default;
};

// For the name of a document: ends in .md or .markdown, in any case.
bool IsMarkdownName(std::string_view name);

// A line that opens or closes a fenced code block: up to three spaces, then three backticks or
// three tildes.
bool IsMarkdownFence(std::string_view line);

// The spans of one line (no newline), sorted and not overlapping; offsets are into `line`.
// `in_fence`: the line is inside a fenced block, which colours it whole. A fence line itself is
// code too; the caller toggles its state after every line.
void TokenizeMarkdownLine(std::string_view line, bool in_fence, std::vector<MarkdownSpan>& out);

// The styler for a text area: finds each visible line's hard line, tokenizes it, and keeps the
// fence state as the offsets of the fence lines, scanned once for a text and again when it
// changes.
class MarkdownStyler
{
public:
    // Forget what was learnt about the text; the next query scans again.
    void Reset();
    void Style(const std::string& text, size_t begin, size_t end,
               std::vector<UI::TextArea::StyleSpan>& out);

    // The longest hard line tokenized as a whole; a longer one is tokenized from the visual
    // line's start.
    static constexpr size_t MaxContext = 4096;

private:
    bool InFence(const std::string& text, size_t line_begin);

    std::vector<size_t> m_fences;
    size_t m_scanned_size = 0;
    bool m_scanned = false;
};

} // namespace FeatherOS::NotesApp

#endif
