#include "commands.h"

#include "search.h"

#include <algorithm>

namespace FeatherOS::Editor
{

namespace
{

bool IsBlank(char byte)
{
    return byte == ' ' || byte == '\t';
}

bool Word(std::string_view line, size_t index)
{
    return IsWordByte(static_cast<unsigned char>(line[index]));
}

std::string_view Trimmed(std::string_view line)
{
    while (!line.empty() && (IsBlank(line.back()) || line.back() == '\r'))
    {
        line.remove_suffix(1);
    }
    return line;
}

bool EndsWord(std::string_view text, std::string_view word)
{
    if (text.size() < word.size() || text.substr(text.size() - word.size()) != word)
    {
        return false;
    }
    return text.size() == word.size() ||
           !IsWordByte(static_cast<unsigned char>(text[text.size() - word.size() - 1]));
}

bool Opens(char byte)
{
    return byte == '{' || byte == '(' || byte == '[';
}

bool Closes(char byte)
{
    return byte == '}' || byte == ')' || byte == ']';
}

char Partner(char byte)
{
    switch (byte)
    {
    case '{':
        return '}';
    case '(':
        return ')';
    case '[':
        return ']';
    case '}':
        return '{';
    case ')':
        return '(';
    default:
        return '[';
    }
}

} // namespace

const char* LineComment(Language language)
{
    switch (language)
    {
    case Language::C:
    case Language::Cpp:
    case Language::Swift:
        return "//";
    case Language::CMake:
    case Language::Make:
    case Language::Ninja:
    case Language::Shell:
    case Language::Python:
    case Language::Toml:
        return "#";
    default:
        return nullptr;
    }
}

std::string IndentUnit(int tab_width, bool use_spaces)
{
    return use_spaces ? std::string(static_cast<size_t>(std::max(1, tab_width)), ' ')
                      : std::string("\t");
}

size_t IndentLength(std::string_view line)
{
    size_t length = 0;
    while (length < line.size() && IsBlank(line[length]))
    {
        ++length;
    }
    return length;
}

std::string NextLineIndent(std::string_view line, Language language, int tab_width, bool use_spaces)
{
    std::string indent(line.substr(0, IndentLength(line)));
    const std::string_view code = Trimmed(line);
    bool more = false;
    if (!code.empty())
    {
        more = Opens(code.back());
        if (language == Language::Python && code.back() == ':')
        {
            more = true;
        }
        if (language == Language::Shell &&
            (EndsWord(code, "then") || EndsWord(code, "do") || EndsWord(code, "else")))
        {
            more = true;
        }
        if (language == Language::Make && code.back() == ':')
        {
            more = false;
        }
    }
    if (more)
    {
        indent += IndentUnit(tab_width, use_spaces);
    }
    return indent;
}

NewlineText NewlineInsert(std::string_view line, size_t column, Language language, int tab_width,
                          bool use_spaces)
{
    column = std::min(column, line.size());
    const std::string_view prefix = line.substr(0, column);
    NewlineText result;
    result.text = "\n" + NextLineIndent(prefix, language, tab_width, use_spaces);
    result.caret = result.text.size();
    const char open = prefix.empty() ? '\0' : prefix.back();
    const char close = column < line.size() ? line[column] : '\0';
    if ((open == '{' && close == '}') || (open == '(' && close == ')') ||
        (open == '[' && close == ']'))
    {
        result.text += '\n';
        result.text += prefix.substr(0, IndentLength(prefix));
    }
    return result;
}

LineEdit ToggleLineComment(Document& document, size_t first, size_t last, Language language)
{
    LineEdit result;
    const char* marker = LineComment(language);
    if (marker == nullptr || first > last || first >= document.LineCount())
    {
        return result;
    }
    last = std::min(last, document.LineCount() - 1);
    const std::string_view prefix = marker;
    bool all_commented = true;
    bool any = false;
    size_t common = std::string::npos;
    for (size_t line = first; line <= last; ++line)
    {
        const std::string text = document.LineText(line);
        const size_t indent = IndentLength(text);
        if (indent == text.size())
        {
            continue;
        }
        any = true;
        common = std::min(common, indent);
        if (text.compare(indent, prefix.size(), prefix) != 0)
        {
            all_commented = false;
        }
    }
    if (!any)
    {
        return result;
    }
    document.BeginGroup();
    for (size_t line = first; line <= last; ++line)
    {
        const std::string text = document.LineText(line);
        const size_t indent = IndentLength(text);
        if (indent == text.size())
        {
            continue;
        }
        const size_t start = document.LineStart(line);
        ptrdiff_t delta = 0;
        if (all_commented)
        {
            size_t length = prefix.size();
            if (indent + length < text.size() && text[indent + length] == ' ')
            {
                ++length;
            }
            document.Erase(start + indent, length);
            delta = -static_cast<ptrdiff_t>(length);
        }
        else
        {
            const std::string inserted = std::string(prefix) + " ";
            document.Insert(start + common, inserted);
            delta = static_cast<ptrdiff_t>(inserted.size());
        }
        if (line == first)
        {
            result.first_delta = delta;
        }
        result.total_delta += delta;
    }
    document.EndGroup();
    result.changed = true;
    return result;
}

LineEdit IndentLines(Document& document, size_t first, size_t last, int tab_width, bool use_spaces)
{
    LineEdit result;
    if (first > last || first >= document.LineCount())
    {
        return result;
    }
    last = std::min(last, document.LineCount() - 1);
    const std::string unit = IndentUnit(tab_width, use_spaces);
    document.BeginGroup();
    for (size_t line = first; line <= last; ++line)
    {
        if (document.LineStart(line) == document.LineEnd(line))
        {
            continue;
        }
        document.Insert(document.LineStart(line), unit);
        if (line == first)
        {
            result.first_delta = static_cast<ptrdiff_t>(unit.size());
        }
        result.total_delta += static_cast<ptrdiff_t>(unit.size());
        result.changed = true;
    }
    document.EndGroup();
    return result;
}

LineEdit OutdentLines(Document& document, size_t first, size_t last, int tab_width)
{
    LineEdit result;
    if (first > last || first >= document.LineCount())
    {
        return result;
    }
    last = std::min(last, document.LineCount() - 1);
    const size_t width = static_cast<size_t>(std::max(1, tab_width));
    document.BeginGroup();
    for (size_t line = first; line <= last; ++line)
    {
        const std::string text = document.LineText(line);
        size_t remove = 0;
        if (!text.empty() && text[0] == '\t')
        {
            remove = 1;
        }
        else
        {
            while (remove < width && remove < text.size() && text[remove] == ' ')
            {
                ++remove;
            }
        }
        if (remove == 0)
        {
            continue;
        }
        document.Erase(document.LineStart(line), remove);
        if (line == first)
        {
            result.first_delta = -static_cast<ptrdiff_t>(remove);
        }
        result.total_delta -= static_cast<ptrdiff_t>(remove);
        result.changed = true;
    }
    document.EndGroup();
    return result;
}

std::optional<BracketPair> MatchBracket(const Document& document, size_t offset, size_t limit)
{
    const size_t size = document.Size();
    offset = std::min(offset, size);
    const size_t begin = offset > limit ? offset - limit : 0;
    const size_t end = std::min(size, offset + limit);
    const std::string window = document.Substr(begin, end - begin);
    const size_t at = offset - begin;
    if (at > 0 && Closes(window[at - 1]))
    {
        const char closer = window[at - 1];
        const char opener = Partner(closer);
        size_t depth = 0;
        for (size_t index = at - 1; index-- > 0;)
        {
            if (window[index] == closer)
            {
                ++depth;
            }
            else if (window[index] == opener)
            {
                if (depth == 0)
                {
                    return BracketPair{offset - 1, begin + index};
                }
                --depth;
            }
        }
        return std::nullopt;
    }
    if (at < window.size() && Opens(window[at]))
    {
        const char opener = window[at];
        const char closer = Partner(opener);
        size_t depth = 0;
        for (size_t index = at + 1; index < window.size(); ++index)
        {
            if (window[index] == opener)
            {
                ++depth;
            }
            else if (window[index] == closer)
            {
                if (depth == 0)
                {
                    return BracketPair{offset, begin + index};
                }
                --depth;
            }
        }
    }
    return std::nullopt;
}

size_t WordStart(std::string_view line, size_t byte)
{
    byte = std::min(byte, line.size());
    if (byte == line.size() || IsBlank(line[byte]))
    {
        if (byte == 0 || IsBlank(line[byte - 1]))
        {
            return byte;
        }
        --byte;
    }
    const bool word = Word(line, byte);
    while (byte > 0 && !IsBlank(line[byte - 1]) && Word(line, byte - 1) == word)
    {
        --byte;
    }
    return byte;
}

size_t WordEnd(std::string_view line, size_t byte)
{
    byte = std::min(byte, line.size());
    if (byte == line.size() || IsBlank(line[byte]))
    {
        return byte;
    }
    const bool word = Word(line, byte);
    while (byte < line.size() && !IsBlank(line[byte]) && Word(line, byte) == word)
    {
        ++byte;
    }
    return byte;
}

size_t PreviousWord(std::string_view line, size_t byte)
{
    byte = std::min(byte, line.size());
    while (byte > 0 && IsBlank(line[byte - 1]))
    {
        --byte;
    }
    if (byte == 0)
    {
        return 0;
    }
    const bool word = Word(line, byte - 1);
    while (byte > 0 && !IsBlank(line[byte - 1]) && Word(line, byte - 1) == word)
    {
        --byte;
    }
    return byte;
}

size_t NextWord(std::string_view line, size_t byte)
{
    byte = std::min(byte, line.size());
    while (byte < line.size() && IsBlank(line[byte]))
    {
        ++byte;
    }
    if (byte == line.size())
    {
        return byte;
    }
    const bool word = Word(line, byte);
    while (byte < line.size() && !IsBlank(line[byte]) && Word(line, byte) == word)
    {
        ++byte;
    }
    return byte;
}

} // namespace FeatherOS::Editor
