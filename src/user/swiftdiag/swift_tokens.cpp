#include "swift_tokens.h"

#include <algorithm>

namespace FeatherOS::SwiftDiag
{

namespace
{

constexpr int MaximumInterpolationDepth = 32;

// Only the reserved words; contextual ones (actor, async, some, open, ...) stay identifiers and
// the declaration scanner reads them by text.
constexpr std::string_view Keywords[] = {
    "Any",         "Self",     "as",       "associatedtype", "break",       "case",
    "catch",       "class",    "continue", "default",        "defer",       "deinit",
    "do",          "else",     "enum",     "extension",      "fallthrough", "false",
    "fileprivate", "for",      "func",     "guard",          "if",          "import",
    "in",          "init",     "inout",    "internal",       "is",          "let",
    "nil",         "operator", "private",  "protocol",       "public",      "repeat",
    "rethrows",    "return",   "self",     "static",         "struct",      "subscript",
    "super",       "switch",   "throw",    "throws",         "true",        "try",
    "typealias",   "var",      "where",    "while",
};

bool IsIdentifierStart(unsigned char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c >= 0x80;
}

bool IsIdentifierBody(unsigned char c)
{
    return IsIdentifierStart(c) || (c >= '0' && c <= '9');
}

bool IsDigit(unsigned char c)
{
    return c >= '0' && c <= '9';
}

bool IsOperatorCharacter(char c)
{
    switch (c)
    {
    case '/':
    case '=':
    case '-':
    case '+':
    case '!':
    case '*':
    case '%':
    case '<':
    case '>':
    case '&':
    case '|':
    case '^':
    case '~':
    case '?':
    case '.':
        return true;
    default:
        return false;
    }
}

class Lexer
{
public:
    explicit Lexer(std::string_view source) : m_source(source) {}

    std::vector<Token> Run()
    {
        Code(0, false);
        return std::move(m_tokens);
    }

private:
    char At(size_t index) const
    {
        return index < m_source.size() ? m_source[index] : '\0';
    }

    void Newline()
    {
        m_line++;
        m_lineStart = m_position + 1;
        m_newline = true;
    }

    void Emit(TokenKind kind, size_t begin, size_t end)
    {
        Token token;
        token.kind = kind;
        token.text = m_source.substr(begin, end - begin);
        token.offset = static_cast<uint32_t>(begin);
        token.line = m_tokenLine;
        token.column = static_cast<uint32_t>(begin - m_tokenLineStart + 1);
        token.newlineBefore = m_newlineBefore;
        m_tokens.push_back(token);
    }

    void Mark()
    {
        m_tokenLine = m_line;
        m_tokenLineStart = m_lineStart;
        m_newlineBefore = m_newline;
        m_newline = false;
    }

    // Advances over one byte, tracking lines.
    void Step()
    {
        if (At(m_position) == '\n')
        {
            Newline();
        }
        m_position++;
    }

    void BlockComment()
    {
        int depth = 0;
        while (m_position < m_source.size())
        {
            if (At(m_position) == '/' && At(m_position + 1) == '*')
            {
                depth++;
                m_position += 2;
            }
            else if (At(m_position) == '*' && At(m_position + 1) == '/')
            {
                depth--;
                m_position += 2;
                if (depth == 0)
                {
                    return;
                }
            }
            else
            {
                Step();
            }
        }
    }

    // m_position is at the first '#' or the opening quote; leaves it after the closing delimiter.
    void StringLiteral(int depth)
    {
        Mark();
        const size_t begin = m_position;
        size_t hashes = 0;
        while (At(m_position) == '#')
        {
            hashes++;
            m_position++;
        }
        bool multiline = false;
        if (At(m_position) == '"' && At(m_position + 1) == '"' && At(m_position + 2) == '"')
        {
            multiline = true;
            m_position += 3;
        }
        else
        {
            m_position++;
        }
        // Tokens of interpolations are collected after the string token, which keeps its place.
        const size_t slot = m_tokens.size();
        Emit(TokenKind::String, begin, begin);
        std::vector<Token> inner;
        while (m_position < m_source.size())
        {
            const char c = At(m_position);
            if (c == '\\' && MatchesHashes(m_position + 1, hashes))
            {
                const size_t after = m_position + 1 + hashes;
                if (At(after) == '(')
                {
                    m_position = after + 1;
                    if (depth < MaximumInterpolationDepth)
                    {
                        std::vector<Token> saved;
                        saved.swap(m_tokens);
                        Code(depth + 1, true);
                        for (const Token& token : m_tokens)
                        {
                            inner.push_back(token);
                        }
                        m_tokens.swap(saved);
                    }
                    continue;
                }
                m_position = after;
                if (m_position < m_source.size())
                {
                    Step();
                }
                continue;
            }
            if (c == '"')
            {
                if (!multiline && MatchesHashes(m_position + 1, hashes))
                {
                    m_position += 1 + hashes;
                    break;
                }
                if (multiline && At(m_position + 1) == '"' && At(m_position + 2) == '"' &&
                    MatchesHashes(m_position + 3, hashes))
                {
                    m_position += 3 + hashes;
                    break;
                }
            }
            if (c == '\n' && !multiline)
            {
                break;
            }
            Step();
        }
        Token& token = m_tokens[slot];
        token.text = m_source.substr(begin, m_position - begin);
        for (const Token& item : inner)
        {
            m_tokens.push_back(item);
        }
    }

    bool MatchesHashes(size_t index, size_t count) const
    {
        for (size_t i = 0; i < count; i++)
        {
            if (At(index + i) != '#')
            {
                return false;
            }
        }
        return true;
    }

    void Number()
    {
        Mark();
        const size_t begin = m_position;
        m_position++;
        while (m_position < m_source.size())
        {
            const char c = At(m_position);
            if (IsIdentifierBody(static_cast<unsigned char>(c)))
            {
                m_position++;
            }
            else if ((c == '+' || c == '-') &&
                     (At(m_position - 1) == 'e' || At(m_position - 1) == 'E' ||
                      At(m_position - 1) == 'p' || At(m_position - 1) == 'P') &&
                     At(begin + 1) != 'x' &&
                     IsDigit(static_cast<unsigned char>(At(m_position + 1))))
            {
                m_position++;
            }
            else if (c == '.' && IsDigit(static_cast<unsigned char>(At(m_position + 1))))
            {
                m_position++;
            }
            else
            {
                break;
            }
        }
        Emit(TokenKind::Number, begin, m_position);
    }

    // Runs until the end of the source or, for an interpolation, the matching ')'.
    void Code(int depth, bool interpolation)
    {
        int parentheses = 0;
        while (m_position < m_source.size())
        {
            const char c = At(m_position);
            if (c == '\n' || c == ' ' || c == '\t' || c == '\r' || c == '\f' || c == '\v')
            {
                Step();
                continue;
            }
            if (c == '/' && At(m_position + 1) == '/')
            {
                while (m_position < m_source.size() && At(m_position) != '\n')
                {
                    m_position++;
                }
                continue;
            }
            if (c == '/' && At(m_position + 1) == '*')
            {
                BlockComment();
                continue;
            }
            if (c == '"' || (c == '#' && IsRawStringStart(m_position)))
            {
                StringLiteral(depth);
                continue;
            }
            if (IsIdentifierStart(static_cast<unsigned char>(c)))
            {
                Mark();
                const size_t begin = m_position;
                while (IsIdentifierBody(static_cast<unsigned char>(At(m_position))))
                {
                    m_position++;
                }
                const std::string_view word = m_source.substr(begin, m_position - begin);
                Emit(IsSwiftKeyword(word) ? TokenKind::Keyword : TokenKind::Identifier, begin,
                     m_position);
                continue;
            }
            if (c == '`')
            {
                size_t end = m_position + 1;
                while (end < m_source.size() && At(end) != '`' && At(end) != '\n')
                {
                    end++;
                }
                if (At(end) == '`')
                {
                    Mark();
                    const size_t begin = m_position;
                    m_position = end + 1;
                    Emit(TokenKind::Identifier, begin, m_position);
                    continue;
                }
            }
            if (c == '$' && IsIdentifierBody(static_cast<unsigned char>(At(m_position + 1))))
            {
                Mark();
                const size_t begin = m_position++;
                while (IsIdentifierBody(static_cast<unsigned char>(At(m_position))))
                {
                    m_position++;
                }
                Emit(TokenKind::Identifier, begin, m_position);
                continue;
            }
            if (c == '@' && IsIdentifierStart(static_cast<unsigned char>(At(m_position + 1))))
            {
                Mark();
                const size_t begin = m_position++;
                while (IsIdentifierBody(static_cast<unsigned char>(At(m_position))))
                {
                    m_position++;
                }
                Emit(TokenKind::Attribute, begin, m_position);
                continue;
            }
            if (c == '#' && IsIdentifierStart(static_cast<unsigned char>(At(m_position + 1))))
            {
                Mark();
                const size_t begin = m_position++;
                while (IsIdentifierBody(static_cast<unsigned char>(At(m_position))))
                {
                    m_position++;
                }
                Emit(TokenKind::Directive, begin, m_position);
                continue;
            }
            if (IsDigit(static_cast<unsigned char>(c)))
            {
                Number();
                continue;
            }
            if (IsOperatorCharacter(c))
            {
                Mark();
                const size_t begin = m_position;
                while (IsOperatorCharacter(At(m_position)) &&
                       !(m_position > begin && At(m_position) == '/' &&
                         (At(m_position + 1) == '/' || At(m_position + 1) == '*')))
                {
                    m_position++;
                }
                Emit(TokenKind::Operator, begin, m_position);
                continue;
            }
            if (interpolation)
            {
                if (c == '(')
                {
                    parentheses++;
                }
                else if (c == ')')
                {
                    if (parentheses == 0)
                    {
                        m_position++;
                        return;
                    }
                    parentheses--;
                }
            }
            Mark();
            const size_t begin = m_position++;
            Emit(TokenKind::Punctuation, begin, m_position);
        }
    }

    bool IsRawStringStart(size_t index) const
    {
        while (At(index) == '#')
        {
            index++;
        }
        return At(index) == '"';
    }

    std::string_view m_source;
    std::vector<Token> m_tokens;
    size_t m_position = 0;
    uint32_t m_line = 1;
    size_t m_lineStart = 0;
    uint32_t m_tokenLine = 1;
    size_t m_tokenLineStart = 0;
    bool m_newline = false;
    bool m_newlineBefore = false;
};

} // namespace

bool IsSwiftKeyword(std::string_view word)
{
    return std::find(std::begin(Keywords), std::end(Keywords), word) != std::end(Keywords);
}

std::vector<Token> Tokenize(std::string_view source)
{
    return Lexer(source).Run();
}

std::string_view IdentifierName(const Token& token)
{
    std::string_view text = token.text;
    if (text.size() >= 2 && text.front() == '`' && text.back() == '`')
    {
        text = text.substr(1, text.size() - 2);
    }
    return text;
}

} // namespace FeatherOS::SwiftDiag
