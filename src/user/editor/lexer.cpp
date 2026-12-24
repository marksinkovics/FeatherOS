#include "lexer.h"

#include <string.h>

#include <algorithm>
#include <string>

namespace FeatherOS::Editor
{

namespace
{

enum Kind : uint8_t
{
    KindNone = 0,
    KindBlockComment,
    KindRawString,
    KindHeredoc,
    KindTripleSingle,
    KindTripleDouble,
    KindFence,
    KindSingleQuote,
    KindDoubleQuote,
};

using Spans = std::vector<Span>;
using View = std::string_view;

bool IsDigit(char c)
{
    return c >= '0' && c <= '9';
}

bool IsAlpha(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

bool IsIdentStart(char c)
{
    return IsAlpha(c) || c == '_' || (static_cast<unsigned char>(c) & 0x80) != 0;
}

bool IsIdent(char c)
{
    return IsIdentStart(c) || IsDigit(c);
}

bool IsSpace(char c)
{
    return c == ' ' || c == '\t' || c == '\r';
}

bool IsHex(char c)
{
    return IsDigit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

template <size_t N> bool In(const View (&table)[N], View word)
{
    return std::find(std::begin(table), std::end(table), word) != std::end(table);
}

void Add(Spans& spans, size_t begin, size_t end, Token token)
{
    if (end > begin)
        spans.push_back({begin, end, token});
}

LexState State(Kind kind, uint8_t depth = 0, View delim = View())
{
    LexState state;
    state.kind = kind;
    state.depth = depth;
    state.delim_length = static_cast<uint8_t>(std::min<size_t>(delim.size(), sizeof(state.delim)));
    memcpy(state.delim, delim.data(), state.delim_length);
    return state;
}

View Delim(const LexState& state)
{
    return View(state.delim, state.delim_length);
}

size_t SkipSpace(View line, size_t i)
{
    while (i < line.size() && IsSpace(line[i]))
        ++i;
    return i;
}

size_t Word(View line, size_t i)
{
    while (i < line.size() && IsIdent(line[i]))
        ++i;
    return i;
}

// A quoted run from the quote at `i` to its closing quote, or to the end of the line.
size_t QuotedEnd(View line, size_t i, char quote)
{
    size_t j = i + 1;
    while (j < line.size())
    {
        if (line[j] == '\\')
            j += 2;
        else if (line[j] == quote)
            return j + 1;
        else
            ++j;
    }
    return line.size();
}

size_t NumberEnd(View line, size_t i, bool digit_separators)
{
    const bool hex =
        i + 1 < line.size() && line[i] == '0' && (line[i + 1] == 'x' || line[i + 1] == 'X');
    size_t j = i;
    while (j < line.size())
    {
        const char c = line[j];
        if (IsIdent(c) || c == '.')
        {
            if (c == '.' && j + 1 < line.size() && line[j + 1] == '.')
                break;
            ++j;
        }
        else if ((c == '+' || c == '-') && j > i &&
                 (hex ? (line[j - 1] == 'p' || line[j - 1] == 'P')
                      : (line[j - 1] == 'e' || line[j - 1] == 'E')))
            ++j;
        else if (digit_separators && c == '\'' && j + 1 < line.size() && IsHex(line[j + 1]))
            ++j;
        else
            break;
    }
    return j;
}

// ---- C and C++ ----

constexpr View CKeywords[] = {
    "auto",     "break",     "case",           "const",         "continue", "default",
    "do",       "else",      "enum",           "extern",        "for",      "goto",
    "if",       "inline",    "register",       "restrict",      "return",   "sizeof",
    "static",   "struct",    "switch",         "typedef",       "union",    "volatile",
    "while",    "NULL",      "true",           "false",         "_Alignas", "_Atomic",
    "_Generic", "_Noreturn", "_Static_assert", "_Thread_local",
};

constexpr View CppKeywords[] = {
    "auto",
    "alignas",
    "alignof",
    "and",
    "asm",
    "break",
    "case",
    "catch",
    "class",
    "concept",
    "const",
    "consteval",
    "constexpr",
    "constinit",
    "continue",
    "co_await",
    "co_return",
    "co_yield",
    "decltype",
    "default",
    "delete",
    "do",
    "dynamic_cast",
    "else",
    "enum",
    "explicit",
    "export",
    "extern",
    "false",
    "final",
    "for",
    "friend",
    "goto",
    "if",
    "inline",
    "mutable",
    "namespace",
    "new",
    "noexcept",
    "not",
    "nullptr",
    "operator",
    "or",
    "override",
    "private",
    "protected",
    "public",
    "register",
    "reinterpret_cast",
    "requires",
    "return",
    "sizeof",
    "static",
    "static_assert",
    "static_cast",
    "struct",
    "switch",
    "template",
    "this",
    "thread_local",
    "throw",
    "true",
    "try",
    "typedef",
    "typeid",
    "typename",
    "union",
    "using",
    "virtual",
    "volatile",
    "while",
    "const_cast",
    "xor",
};

constexpr View CTypes[] = {
    "bool",     "char",     "double",   "float",    "int",      "long",      "short",     "signed",
    "unsigned", "void",     "size_t",   "ssize_t",  "int8_t",   "int16_t",   "int32_t",   "int64_t",
    "uint8_t",  "uint16_t", "uint32_t", "uint64_t", "intptr_t", "uintptr_t", "ptrdiff_t", "char8_t",
    "char16_t", "char32_t", "wchar_t",  "_Bool",    "string",
};

bool RawPrefix(View word)
{
    return word == "R" || word == "uR" || word == "UR" || word == "LR" || word == "u8R";
}

LexState LexC(bool cpp, View line, LexState in, Spans& spans)
{
    size_t i = 0;
    const size_t n = line.size();
    if (in.kind == KindBlockComment)
    {
        const size_t end = line.find("*/");
        if (end == View::npos)
        {
            Add(spans, 0, n, Token::Comment);
            return in;
        }
        Add(spans, 0, end + 2, Token::Comment);
        i = end + 2;
    }
    else if (in.kind == KindRawString)
    {
        const std::string close = ")" + std::string(Delim(in)) + "\"";
        const size_t end = line.find(close);
        if (end == View::npos)
        {
            Add(spans, 0, n, Token::String);
            return in;
        }
        Add(spans, 0, end + close.size(), Token::String);
        i = end + close.size();
    }
    bool line_start = true;
    while (i < n)
    {
        const char c = line[i];
        if (IsSpace(c))
        {
            ++i;
            continue;
        }
        if (c == '/' && i + 1 < n && line[i + 1] == '/')
        {
            Add(spans, i, n, Token::Comment);
            return State(KindNone);
        }
        if (c == '/' && i + 1 < n && line[i + 1] == '*')
        {
            const size_t end = line.find("*/", i + 2);
            if (end == View::npos)
            {
                Add(spans, i, n, Token::Comment);
                return State(KindBlockComment);
            }
            Add(spans, i, end + 2, Token::Comment);
            i = end + 2;
            line_start = false;
            continue;
        }
        if (c == '#' && line_start)
        {
            size_t j = SkipSpace(line, i + 1);
            const size_t word_end = Word(line, j);
            Add(spans, i, word_end, Token::Preprocessor);
            const View word = line.substr(j, word_end - j);
            i = word_end;
            line_start = false;
            if (word == "include" || word == "import" || word == "include_next")
            {
                const size_t k = SkipSpace(line, i);
                if (k < n && line[k] == '<')
                {
                    const size_t close = line.find('>', k);
                    const size_t end = close == View::npos ? n : close + 1;
                    Add(spans, k, end, Token::String);
                    i = end;
                }
            }
            continue;
        }
        line_start = false;
        if (c == '"' || c == '\'')
        {
            const size_t end = QuotedEnd(line, i, c);
            Add(spans, i, end, Token::String);
            i = end;
            continue;
        }
        if (IsDigit(c) || (c == '.' && i + 1 < n && IsDigit(line[i + 1])))
        {
            const size_t end = NumberEnd(line, i, cpp);
            Add(spans, i, end, Token::Number);
            i = end;
            continue;
        }
        if (IsIdentStart(c))
        {
            const size_t end = Word(line, i);
            const View word = line.substr(i, end - i);
            if (cpp && end < n && line[end] == '"' && RawPrefix(word))
            {
                const size_t open = line.find('(', end + 1);
                if (open != View::npos && open - end - 1 <= sizeof(LexState::delim))
                {
                    const View delim = line.substr(end + 1, open - end - 1);
                    const std::string close = ")" + std::string(delim) + "\"";
                    const size_t stop = line.find(close, open + 1);
                    if (stop == View::npos)
                    {
                        Add(spans, i, n, Token::String);
                        return State(KindRawString, 0, delim);
                    }
                    Add(spans, i, stop + close.size(), Token::String);
                    i = stop + close.size();
                    continue;
                }
            }
            if (cpp ? In(CppKeywords, word) : In(CKeywords, word))
                Add(spans, i, end, Token::Keyword);
            else if (In(CTypes, word))
                Add(spans, i, end, Token::Type);
            i = end;
            continue;
        }
        ++i;
    }
    return State(KindNone);
}

// ---- Swift ----

constexpr View SwiftKeywords[] = {
    "actor",       "as",          "associatedtype",
    "async",       "await",       "break",
    "case",        "catch",       "class",
    "continue",    "default",     "defer",
    "deinit",      "do",          "else",
    "enum",        "extension",   "fallthrough",
    "false",       "fileprivate", "final",
    "for",         "func",        "guard",
    "if",          "import",      "in",
    "init",        "inout",       "internal",
    "is",          "let",         "nil",
    "open",        "operator",    "override",
    "private",     "protocol",    "public",
    "repeat",      "return",      "self",
    "Self",        "static",      "struct",
    "subscript",   "super",       "switch",
    "throw",       "throws",      "true",
    "try",         "typealias",   "var",
    "where",       "while",       "some",
    "any",         "rethrows",    "lazy",
    "weak",        "unowned",     "mutating",
    "nonmutating", "convenience", "required",
    "indirect",    "get",         "set",
    "willSet",     "didSet",
};

constexpr View SwiftTypes[] = {
    "Int",    "UInt",      "Int8",  "Int16",      "Int32", "Int64",    "UInt8",     "UInt16",
    "UInt32", "UInt64",    "Float", "Double",     "Bool",  "String",   "Character", "Void",
    "Any",    "AnyObject", "Array", "Dictionary", "Set",   "Optional",
};

LexState LexSwift(View line, LexState in, Spans& spans)
{
    size_t i = 0;
    const size_t n = line.size();
    int depth = in.kind == KindBlockComment ? in.depth : 0;
    if (in.kind == KindTripleDouble)
    {
        size_t j = 0;
        while (j < n)
        {
            if (line[j] == '\\')
                j += 2;
            else if (line.compare(j, 3, "\"\"\"") == 0)
                break;
            else
                ++j;
        }
        if (j >= n)
        {
            Add(spans, 0, n, Token::String);
            return in;
        }
        Add(spans, 0, j + 3, Token::String);
        i = j + 3;
    }
    while (i < n || depth > 0)
    {
        if (depth > 0)
        {
            const size_t start = i;
            while (i < n && depth > 0)
            {
                if (line.compare(i, 2, "*/") == 0)
                {
                    --depth;
                    i += 2;
                }
                else if (line.compare(i, 2, "/*") == 0)
                {
                    ++depth;
                    i += 2;
                }
                else
                    ++i;
            }
            Add(spans, start, std::min(i, n), Token::Comment);
            if (depth > 0)
                return State(KindBlockComment, static_cast<uint8_t>(depth));
            continue;
        }
        const char c = line[i];
        if (IsSpace(c))
        {
            ++i;
            continue;
        }
        if (line.compare(i, 2, "//") == 0)
        {
            Add(spans, i, n, Token::Comment);
            return State(KindNone);
        }
        if (line.compare(i, 2, "/*") == 0)
        {
            depth = 1;
            const size_t start = i;
            i += 2;
            while (i < n && depth > 0)
            {
                if (line.compare(i, 2, "*/") == 0)
                {
                    --depth;
                    i += 2;
                }
                else if (line.compare(i, 2, "/*") == 0)
                {
                    ++depth;
                    i += 2;
                }
                else
                    ++i;
            }
            Add(spans, start, std::min(i, n), Token::Comment);
            if (depth > 0)
                return State(KindBlockComment, static_cast<uint8_t>(depth));
            continue;
        }
        if (c == '"' || (c == '#' && line.find_first_not_of('#', i) != View::npos &&
                         line[line.find_first_not_of('#', i)] == '"'))
        {
            size_t hashes = 0;
            while (line[i + hashes] == '#')
                ++hashes;
            const size_t quote = i + hashes;
            if (hashes == 0 && line.compare(quote, 3, "\"\"\"") == 0)
            {
                size_t j = quote + 3;
                while (j < n)
                {
                    if (line[j] == '\\')
                        j += 2;
                    else if (line.compare(j, 3, "\"\"\"") == 0)
                        break;
                    else
                        ++j;
                }
                if (j >= n)
                {
                    Add(spans, i, n, Token::String);
                    return State(KindTripleDouble);
                }
                Add(spans, i, j + 3, Token::String);
                i = j + 3;
                continue;
            }
            size_t j = quote + 1;
            const std::string close = "\"" + std::string(hashes, '#');
            while (j < n)
            {
                if (hashes == 0 && line[j] == '\\')
                    j += 2;
                else if (line.compare(j, close.size(), close) == 0)
                {
                    j += close.size();
                    break;
                }
                else
                    ++j;
            }
            Add(spans, i, std::min(j, n), Token::String);
            i = std::min(j, n);
            continue;
        }
        if (IsDigit(c))
        {
            const size_t end = NumberEnd(line, i, false);
            Add(spans, i, end, Token::Number);
            i = end;
            continue;
        }
        if (c == '@' || c == '#')
        {
            const size_t end = Word(line, i + 1);
            Add(spans, i, end, c == '@' ? Token::Attribute : Token::Preprocessor);
            i = std::max(end, i + 1);
            continue;
        }
        if (IsIdentStart(c))
        {
            const size_t end = Word(line, i);
            const View word = line.substr(i, end - i);
            if (In(SwiftKeywords, word))
                Add(spans, i, end, Token::Keyword);
            else if (In(SwiftTypes, word) || (word[0] >= 'A' && word[0] <= 'Z'))
                Add(spans, i, end, Token::Type);
            i = end;
            continue;
        }
        ++i;
    }
    return State(KindNone);
}

// ---- shell ----

constexpr View ShellKeywords[] = {
    "if",     "then",  "else",   "elif",     "fi",     "for",      "while",    "until",
    "do",     "done",  "case",   "esac",     "in",     "function", "select",   "time",
    "return", "exit",  "break",  "continue", "export", "local",    "readonly", "declare",
    "unset",  "shift", "source", "eval",     "exec",   "trap",
};

bool ShellWordBreak(char c)
{
    return IsSpace(c) || c == ';' || c == '|' || c == '&' || c == '(' || c == ')';
}

LexState LexShell(View line, LexState in, Spans& spans)
{
    size_t i = 0;
    const size_t n = line.size();
    if (in.kind == KindHeredoc)
    {
        View body = line;
        if (in.depth == 1)
            body.remove_prefix(std::min(body.find_first_not_of('\t'), body.size()));
        if (body == Delim(in))
        {
            Add(spans, 0, n, Token::Keyword);
            return State(KindNone);
        }
        Add(spans, 0, n, Token::String);
        return in;
    }
    if (in.kind == KindSingleQuote || in.kind == KindDoubleQuote)
    {
        const char quote = in.kind == KindSingleQuote ? '\'' : '"';
        const size_t end = in.kind == KindSingleQuote ? line.find('\'') : [&]
        {
            for (size_t j = 0; j < n; ++j)
            {
                if (line[j] == '\\')
                    ++j;
                else if (line[j] == quote)
                    return j;
            }
            return View::npos;
        }();
        if (end == View::npos)
        {
            Add(spans, 0, n, Token::String);
            return in;
        }
        Add(spans, 0, end + 1, Token::String);
        i = end + 1;
    }
    LexState next = State(KindNone);
    bool command_start = true;
    while (i < n)
    {
        const char c = line[i];
        if (IsSpace(c))
        {
            ++i;
            continue;
        }
        if (c == '#' && (i == 0 || ShellWordBreak(line[i - 1])))
        {
            Add(spans, i, n, Token::Comment);
            break;
        }
        if (c == '\'' || c == '"')
        {
            size_t j = i + 1;
            bool closed = false;
            while (j < n)
            {
                if (c == '"' && line[j] == '\\')
                    j += 2;
                else if (line[j] == c)
                {
                    closed = true;
                    ++j;
                    break;
                }
                else
                    ++j;
            }
            Add(spans, i, std::min(j, n), Token::String);
            if (!closed)
                return State(c == '\'' ? KindSingleQuote : KindDoubleQuote);
            i = j;
            command_start = false;
            continue;
        }
        if (c == '$')
        {
            size_t j = i + 1;
            if (j < n && line[j] == '{')
            {
                const size_t close = line.find('}', j);
                j = close == View::npos ? n : close + 1;
            }
            else if (j < n && line[j] == '(')
            {
                ++i;
                continue;
            }
            else if (j < n && IsIdentStart(line[j]))
                j = Word(line, j);
            else if (j < n)
                ++j;
            Add(spans, i, j, Token::Variable);
            i = j;
            command_start = false;
            continue;
        }
        if (c == '<' && i + 1 < n && line[i + 1] == '<' && !(i + 2 < n && line[i + 2] == '<'))
        {
            size_t j = i + 2;
            const bool strip = j < n && line[j] == '-';
            if (strip)
                ++j;
            j = SkipSpace(line, j);
            char quote = 0;
            if (j < n && (line[j] == '\'' || line[j] == '"'))
                quote = line[j++];
            const size_t start = j;
            while (j < n && !ShellWordBreak(line[j]) && line[j] != quote)
                ++j;
            if (j > start)
            {
                next = State(KindHeredoc, strip ? 1 : 0, line.substr(start, j - start));
                if (quote != 0 && j < n)
                    ++j;
                i = j;
                continue;
            }
        }
        if (IsIdentStart(c))
        {
            const size_t end = Word(line, i);
            const View word = line.substr(i, end - i);
            if (command_start && end < n && line[end] == '=')
                Add(spans, i, end, Token::Variable);
            else if (In(ShellKeywords, word))
                Add(spans, i, end, Token::Keyword);
            i = end;
            command_start = word == "then" || word == "do" || word == "else" || word == "if" ||
                            word == "elif" || word == "while" || word == "until";
            continue;
        }
        if (c == ';' || c == '|' || c == '&' || c == '(' || c == '{')
            command_start = true;
        else
            command_start = false;
        ++i;
    }
    return next;
}

// ---- Make ----

constexpr View MakeDirectives[] = {
    "ifeq",     "ifneq",    "ifdef",    "ifndef",   "else",    "endif",
    "include",  "-include", "sinclude", "define",   "endef",   "export",
    "unexport", "override", "vpath",    "undefine", "private",
};

void MakeRest(View line, size_t from, Spans& spans)
{
    const size_t n = line.size();
    size_t i = from;
    while (i < n)
    {
        const char c = line[i];
        if (c == '\\')
        {
            i += 2;
            continue;
        }
        if (c == '#')
        {
            Add(spans, i, n, Token::Comment);
            return;
        }
        if (c == '$' && i + 1 < n)
        {
            size_t j = i + 2;
            if (line[i + 1] == '(' || line[i + 1] == '{')
            {
                const char open = line[i + 1];
                const char close = open == '(' ? ')' : '}';
                int depth = 1;
                while (j < n && depth > 0)
                {
                    if (line[j] == open)
                        ++depth;
                    else if (line[j] == close)
                        --depth;
                    ++j;
                }
            }
            Add(spans, i, std::min(j, n), Token::Variable);
            i = std::min(j, n);
            continue;
        }
        ++i;
    }
}

LexState LexMake(View line, Spans& spans)
{
    const size_t n = line.size();
    if (n > 0 && line[0] == '\t')
    {
        size_t i = 1;
        while (i < n && (line[i] == '@' || line[i] == '-' || line[i] == '+'))
            ++i;
        Add(spans, 1, i, Token::Operator);
        MakeRest(line, i, spans);
        // A '#' in a recipe belongs to the shell, but a comment-coloured tail reads better than a
        // plain one, so MakeRest's choice stands.
        return State(KindNone);
    }
    const size_t start = SkipSpace(line, 0);
    if (start >= n)
        return State(KindNone);
    if (line[start] == '#')
    {
        Add(spans, start, n, Token::Comment);
        return State(KindNone);
    }
    const size_t word_end = [&]
    {
        size_t j = start;
        while (j < n && !IsSpace(line[j]) && line[j] != ':' && line[j] != '=' && line[j] != '(')
            ++j;
        return j;
    }();
    if (In(MakeDirectives, line.substr(start, word_end - start)))
    {
        Add(spans, start, word_end, Token::Keyword);
        MakeRest(line, word_end, spans);
        return State(KindNone);
    }
    int depth = 0;
    for (size_t i = start; i < n; ++i)
    {
        const char c = line[i];
        if (c == '$' && i + 1 < n && (line[i + 1] == '(' || line[i + 1] == '{'))
        {
            ++depth;
            ++i;
        }
        else if (depth > 0 && (c == ')' || c == '}'))
            --depth;
        else if (depth == 0 && c == '#')
            break;
        else if (depth == 0 && (c == ':' || c == '='))
        {
            const bool assign = c == '=' || (i + 1 < n && line[i + 1] == '=') ||
                                (i + 2 < n && line[i + 1] == ':' && line[i + 2] == '=');
            size_t name_end = i;
            if (c == '=' && i > start &&
                (line[i - 1] == '?' || line[i - 1] == '+' || line[i - 1] == ':' ||
                 line[i - 1] == '!'))
                --name_end;
            while (name_end > start && IsSpace(line[name_end - 1]))
                --name_end;
            Add(spans, start, name_end, assign ? Token::Variable : Token::Function);
            MakeRest(line, i, spans);
            return State(KindNone);
        }
    }
    MakeRest(line, start, spans);
    return State(KindNone);
}

// ---- CMake ----

constexpr View CMakeControl[] = {
    "if",     "elseif",   "else",     "endif",       "foreach",  "endforeach",
    "while",  "endwhile", "function", "endfunction", "macro",    "endmacro",
    "return", "break",    "continue", "block",       "endblock",
};

size_t BracketOpen(View line, size_t i, size_t* equals)
{
    if (i >= line.size() || line[i] != '[')
        return View::npos;
    size_t j = i + 1;
    while (j < line.size() && line[j] == '=')
        ++j;
    if (j >= line.size() || line[j] != '[')
        return View::npos;
    *equals = j - i - 1;
    return j + 1;
}

LexState LexCMake(View line, LexState in, Spans& spans)
{
    const size_t n = line.size();
    size_t i = 0;
    auto close_of = [](size_t equals) { return "]" + std::string(equals, '=') + "]"; };
    if (in.kind == KindBlockComment || in.kind == KindRawString || in.kind == KindDoubleQuote)
    {
        const Token token = in.kind == KindBlockComment ? Token::Comment : Token::String;
        size_t end = View::npos;
        size_t length = 1;
        if (in.kind == KindDoubleQuote)
        {
            for (size_t j = 0; j < n; ++j)
            {
                if (line[j] == '\\')
                    ++j;
                else if (line[j] == '"')
                {
                    end = j;
                    break;
                }
            }
        }
        else
        {
            const std::string close = close_of(in.depth);
            end = line.find(close);
            length = close.size();
        }
        if (end == View::npos)
        {
            Add(spans, 0, n, token);
            return in;
        }
        Add(spans, 0, end + length, token);
        i = end + length;
    }
    while (i < n)
    {
        const char c = line[i];
        if (IsSpace(c))
        {
            ++i;
            continue;
        }
        size_t equals = 0;
        if (c == '#')
        {
            const size_t body = BracketOpen(line, i + 1, &equals);
            if (body == View::npos)
            {
                Add(spans, i, n, Token::Comment);
                return State(KindNone);
            }
            const std::string close = close_of(equals);
            const size_t end = line.find(close, body);
            if (end == View::npos)
            {
                Add(spans, i, n, Token::Comment);
                return State(KindBlockComment, static_cast<uint8_t>(equals));
            }
            Add(spans, i, end + close.size(), Token::Comment);
            i = end + close.size();
            continue;
        }
        if (c == '[')
        {
            const size_t body = BracketOpen(line, i, &equals);
            if (body != View::npos)
            {
                const std::string close = close_of(equals);
                const size_t end = line.find(close, body);
                if (end == View::npos)
                {
                    Add(spans, i, n, Token::String);
                    return State(KindRawString, static_cast<uint8_t>(equals));
                }
                Add(spans, i, end + close.size(), Token::String);
                i = end + close.size();
                continue;
            }
        }
        if (c == '"')
        {
            size_t j = i + 1;
            bool closed = false;
            while (j < n)
            {
                if (line[j] == '\\')
                    j += 2;
                else if (line[j] == '"')
                {
                    closed = true;
                    ++j;
                    break;
                }
                else
                    ++j;
            }
            Add(spans, i, std::min(j, n), Token::String);
            if (!closed)
                return State(KindDoubleQuote);
            i = j;
            continue;
        }
        if (c == '$' && i + 1 < n &&
            (line[i + 1] == '{' || line[i + 1] == '<' || IsAlpha(line[i + 1])))
        {
            size_t j = i + 1;
            if (line[j] == '{' || line[j] == '<')
            {
                const char close = line[j] == '{' ? '}' : '>';
                const size_t at = line.find(close, j);
                j = at == View::npos ? n : at + 1;
            }
            else
            {
                while (j < n && line[j] != '{')
                    ++j;
                const size_t at = line.find('}', j);
                j = at == View::npos ? n : at + 1;
            }
            Add(spans, i, j, Token::Variable);
            i = j;
            continue;
        }
        if (IsIdentStart(c))
        {
            size_t end = i;
            while (end < n &&
                   (IsIdent(line[end]) || line[end] == '.' || line[end] == '+' || line[end] == '-'))
                ++end;
            const View word = line.substr(i, end - i);
            const size_t after = SkipSpace(line, end);
            if (after < n && line[after] == '(')
            {
                Add(spans, i, end,
                    In(CMakeControl,
                       [&]
                       {
                           std::string lower(word);
                           for (char& ch : lower)
                               ch = static_cast<char>(ch | 0x20);
                           return lower;
                       }())
                        ? Token::Keyword
                        : Token::Function);
            }
            else if (word.size() > 1 &&
                     std::all_of(word.begin(), word.end(), [](char ch)
                                 { return (ch >= 'A' && ch <= 'Z') || ch == '_' || IsDigit(ch); }))
                Add(spans, i, end, Token::Type);
            i = end;
            continue;
        }
        ++i;
    }
    return State(KindNone);
}

// ---- Markdown ----

LexState LexMarkdown(View line, LexState in, Spans& spans)
{
    const size_t n = line.size();
    size_t first = 0;
    while (first < n && line[first] == ' ')
        ++first;
    const char fence_char = first < n ? line[first] : 0;
    size_t fence_run = 0;
    if (fence_char == '`' || fence_char == '~')
    {
        while (first + fence_run < n && line[first + fence_run] == fence_char)
            ++fence_run;
    }
    if (in.kind == KindFence)
    {
        const bool closes = fence_run >= in.depth && fence_char == in.delim[0] &&
                            SkipSpace(line, first + fence_run) >= n;
        Add(spans, 0, n, Token::Code);
        return closes ? State(KindNone) : in;
    }
    if (first <= 3 && fence_run >= 3)
    {
        Add(spans, 0, n, Token::Code);
        const char delim[1] = {fence_char};
        return State(KindFence, static_cast<uint8_t>(std::min<size_t>(fence_run, 255)),
                     View(delim, 1));
    }
    size_t i = first;
    if (i < n && line[i] == '#')
    {
        size_t level = 0;
        while (i + level < n && line[i + level] == '#')
            ++level;
        if (level <= 6 && (i + level >= n || line[i + level] == ' '))
        {
            Add(spans, first, n, Token::Heading);
            return State(KindNone);
        }
    }
    if (i < n && line[i] == '>')
    {
        Add(spans, i, n, Token::Comment);
        return State(KindNone);
    }
    if (i + 1 < n && (line[i] == '-' || line[i] == '*' || line[i] == '+') && line[i + 1] == ' ')
    {
        Add(spans, i, i + 1, Token::Operator);
        i += 2;
    }
    else
    {
        size_t j = i;
        while (j < n && IsDigit(line[j]))
            ++j;
        if (j > i && j + 1 < n && (line[j] == '.' || line[j] == ')') && line[j + 1] == ' ')
        {
            Add(spans, i, j + 1, Token::Operator);
            i = j + 2;
        }
    }
    while (i < n)
    {
        if (line[i] == '`')
        {
            size_t run = 0;
            while (i + run < n && line[i + run] == '`')
                ++run;
            const std::string ticks(run, '`');
            const size_t end = line.find(ticks, i + run);
            if (end != View::npos)
            {
                Add(spans, i, end + run, Token::Code);
                i = end + run;
                continue;
            }
            i += run;
            continue;
        }
        if (line[i] == '[')
        {
            const size_t close = line.find("](", i);
            const size_t end = close == View::npos ? View::npos : line.find(')', close);
            if (end != View::npos)
            {
                Add(spans, i, end + 1, Token::Link);
                i = end + 1;
                continue;
            }
        }
        ++i;
    }
    return State(KindNone);
}

// ---- JSON ----

LexState LexJson(View line, Spans& spans)
{
    const size_t n = line.size();
    size_t i = 0;
    while (i < n)
    {
        const char c = line[i];
        if (c == '"')
        {
            const size_t end = QuotedEnd(line, i, '"');
            const size_t after = SkipSpace(line, end);
            Add(spans, i, end, after < n && line[after] == ':' ? Token::Property : Token::String);
            i = end;
        }
        else if (IsDigit(c) || c == '-')
        {
            size_t j = i + 1;
            while (j < n && (IsDigit(line[j]) || line[j] == '.' || line[j] == 'e' ||
                             line[j] == 'E' || line[j] == '+' || line[j] == '-'))
                ++j;
            Add(spans, i, j, Token::Number);
            i = j;
        }
        else if (IsAlpha(c))
        {
            const size_t end = Word(line, i);
            const View word = line.substr(i, end - i);
            if (word == "true" || word == "false" || word == "null")
                Add(spans, i, end, Token::Keyword);
            i = end;
        }
        else
            ++i;
    }
    return State(KindNone);
}

bool EndsWith(View text, View suffix)
{
    return text.size() >= suffix.size() && text.substr(text.size() - suffix.size()) == suffix;
}

} // namespace

bool LexState::operator==(const LexState& other) const
{
    return kind == other.kind && depth == other.depth && delim_length == other.delim_length &&
           memcmp(delim, other.delim, delim_length) == 0;
}

LexState Lex(Language language, std::string_view line, const LexState& state,
             std::vector<Span>& spans)
{
    spans.clear();
    switch (language)
    {
    case Language::C:
        return LexC(false, line, state, spans);
    case Language::Cpp:
        return LexC(true, line, state, spans);
    case Language::Swift:
        return LexSwift(line, state, spans);
    case Language::Shell:
        return LexShell(line, state, spans);
    case Language::Make:
        return LexMake(line, spans);
    case Language::CMake:
        return LexCMake(line, state, spans);
    case Language::Markdown:
        return LexMarkdown(line, state, spans);
    case Language::Json:
        return LexJson(line, spans);
    case Language::Plain:
    case Language::Ninja:
    case Language::Python:
    case Language::Toml:
    case Language::Diff:
        break;
    }
    return State(KindNone);
}

Language LanguageForPath(std::string_view path)
{
    const size_t slash = path.rfind('/');
    const View name = slash == View::npos ? path : path.substr(slash + 1);
    if (name == "CMakeLists.txt" || EndsWith(name, ".cmake"))
        return Language::CMake;
    if (name == "Makefile" || name == "makefile" || name == "GNUmakefile" || EndsWith(name, ".mk"))
        return Language::Make;
    if (name == "build.ninja" || EndsWith(name, ".ninja"))
        return Language::Ninja;
    static const struct
    {
        View suffix;
        Language language;
    } table[] = {
        {".c", Language::C},         {".h", Language::Cpp},
        {".cc", Language::Cpp},      {".cpp", Language::Cpp},
        {".cxx", Language::Cpp},     {".hpp", Language::Cpp},
        {".hh", Language::Cpp},      {".hxx", Language::Cpp},
        {".ipp", Language::Cpp},     {".swift", Language::Swift},
        {".sh", Language::Shell},    {".bash", Language::Shell},
        {".zsh", Language::Shell},   {".py", Language::Python},
        {".md", Language::Markdown}, {".markdown", Language::Markdown},
        {".json", Language::Json},   {".toml", Language::Toml},
        {".ini", Language::Toml},    {".cfg", Language::Toml},
        {".diff", Language::Diff},   {".patch", Language::Diff},
    };
    for (const auto& entry : table)
    {
        if (EndsWith(name, entry.suffix))
            return entry.language;
    }
    return Language::Plain;
}

const char* LanguageName(Language language)
{
    switch (language)
    {
    case Language::Plain:
        return "Plain text";
    case Language::C:
        return "C";
    case Language::Cpp:
        return "C++";
    case Language::Swift:
        return "Swift";
    case Language::CMake:
        return "CMake";
    case Language::Make:
        return "Make";
    case Language::Ninja:
        return "Ninja";
    case Language::Shell:
        return "Shell";
    case Language::Python:
        return "Python";
    case Language::Markdown:
        return "Markdown";
    case Language::Json:
        return "JSON";
    case Language::Toml:
        return "TOML";
    case Language::Diff:
        return "Diff";
    }
    return "Plain text";
}

} // namespace FeatherOS::Editor
