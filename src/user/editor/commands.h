#ifndef FEATHEROS_USER_EDITOR_COMMANDS_H
#define FEATHEROS_USER_EDITOR_COMMANDS_H

#include <stddef.h>

#include <optional>
#include <string>
#include <string_view>

#include "document.h"
#include "lexer.h"

namespace FeatherOS::Editor
{

// How a command moved the text, so that the caller can keep its caret and selection where they were
// in the lines: `first_delta` is the change in the first line's length, `total_delta` the change in
// the text's.
struct LineEdit
{
    bool changed = false;
    ptrdiff_t first_delta = 0;
    ptrdiff_t total_delta = 0;
};

// The line comment of the language, or null for none.
const char* LineComment(Language language);

// One level of indent: a tab, or `tab_width` spaces.
std::string IndentUnit(int tab_width, bool use_spaces);

// The whitespace a new line after `line` starts with: the line's own, plus one level after an
// opening bracket (or a colon in Python, `then` and `do` in shell).
std::string NextLineIndent(std::string_view line, Language language, int tab_width,
                           bool use_spaces);

struct NewlineText
{
    std::string text;
    size_t caret = 0;
};

// What Enter inserts at column `column` of `line`. Between an empty bracket pair the closing
// bracket moves to its own line at the opening line's indent.
NewlineText NewlineInsert(std::string_view line, size_t column, Language language, int tab_width,
                          bool use_spaces);

// The leading blanks of a line.
size_t IndentLength(std::string_view line);

// Adds the comment marker to every line from `first` to `last`, or removes it when every
// non-blank line has it. One undo group.
LineEdit ToggleLineComment(Document& document, size_t first, size_t last, Language language);
LineEdit IndentLines(Document& document, size_t first, size_t last, int tab_width, bool use_spaces);
LineEdit OutdentLines(Document& document, size_t first, size_t last, int tab_width);

struct BracketPair
{
    // The bracket next to the caret and its partner.
    size_t near;
    size_t far;
};

// The bracket just before `offset` (a closing one) or at it (an opening one) and its partner, found
// within `limit` bytes; strings and comments are not told apart.
std::optional<BracketPair> MatchBracket(const Document& document, size_t offset,
                                        size_t limit = 65536);

// Word moves inside one line: a run of word bytes, or a run of other non-blank bytes.
size_t WordStart(std::string_view line, size_t byte);
size_t WordEnd(std::string_view line, size_t byte);
size_t PreviousWord(std::string_view line, size_t byte);
size_t NextWord(std::string_view line, size_t byte);

} // namespace FeatherOS::Editor

#endif
