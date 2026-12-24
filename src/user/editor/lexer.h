#ifndef FEATHEROS_USER_EDITOR_LEXER_H
#define FEATHEROS_USER_EDITOR_LEXER_H

#include <stddef.h>
#include <stdint.h>

#include <string_view>
#include <vector>

namespace FeatherOS::Editor
{

enum class Language : uint8_t
{
    Plain,
    C,
    Cpp,
    Swift,
    CMake,
    Make,
    Ninja,
    Shell,
    Python,
    Markdown,
    Json,
    Toml,
    Diff,
};

enum class Token : uint8_t
{
    Plain,
    Keyword,
    Type,
    Function,
    String,
    Number,
    Comment,
    Preprocessor,
    Variable,
    Attribute,
    Heading,
    Code,
    Operator,
    Property,
    Link,
};

// Byte offsets into the line; spans are sorted, do not overlap, and leave plain text out.
struct Span
{
    size_t begin;
    size_t end;
    Token token;

    bool operator==(const Span& other) const = default;
};

// What a line hands to the next: an open block comment, raw string, heredoc, triple-quoted string
// or code fence. `kind` 0 is the start state of a file.
struct LexState
{
    uint8_t kind = 0;
    uint8_t depth = 0;
    uint8_t delim_length = 0;
    char delim[16] = {};

    bool operator==(const LexState& other) const;
};

// Spans of one line (appended to `spans`, which is cleared first) and the state the next line
// starts in. A caller that edits line N re-lexes from N until a line's new state equals the one it
// had stored.
LexState Lex(Language language, std::string_view line, const LexState& state,
             std::vector<Span>& spans);

// By file name: the extension, or a whole name such as CMakeLists.txt and Makefile.
Language LanguageForPath(std::string_view path);
const char* LanguageName(Language language);

} // namespace FeatherOS::Editor

#endif
