#include "swift_diagnostics.h"

namespace FeatherOS::SwiftDiag
{

namespace
{

struct Header
{
    std::string file;
    uint32_t line = 0;
    uint32_t column = 0;
    Severity severity = Severity::Error;
    std::string message;
};

bool ParseNumber(std::string_view text, size_t* at, uint32_t* out)
{
    size_t i = *at;
    uint32_t value = 0;
    size_t digits = 0;
    while (i < text.size() && text[i] >= '0' && text[i] <= '9')
    {
        value = value * 10 + static_cast<uint32_t>(text[i] - '0');
        i++;
        digits++;
    }
    if (digits == 0)
    {
        return false;
    }
    *at = i;
    *out = value;
    return true;
}

bool ParseSeverity(std::string_view text, size_t* at, Severity* out)
{
    struct Entry
    {
        std::string_view word;
        Severity severity;
    };
    static constexpr Entry entries[] = {
        {"error: ", Severity::Error},       {"warning: ", Severity::Warning},
        {"note: ", Severity::Note},         {"remark: ", Severity::Remark},
        {"fatal error: ", Severity::Error},
    };
    for (const Entry& entry : entries)
    {
        if (text.substr(*at, entry.word.size()) == entry.word)
        {
            *at += entry.word.size();
            *out = entry.severity;
            return true;
        }
    }
    return false;
}

// "path:line:col: severity: message", or "severity: message" for a diagnostic with no position.
bool ParseHeader(std::string_view line, Header* header)
{
    size_t at = 0;
    if (ParseSeverity(line, &at, &header->severity))
    {
        header->file.clear();
        header->line = 0;
        header->column = 0;
        header->message = std::string(line.substr(at));
        return true;
    }
    // Scan for ":<digits>:<digits>: <severity>" so a path may contain colons.
    for (size_t i = 1; i < line.size(); i++)
    {
        if (line[i] != ':')
        {
            continue;
        }
        size_t cursor = i + 1;
        uint32_t row = 0;
        uint32_t col = 0;
        if (!ParseNumber(line, &cursor, &row))
        {
            continue;
        }
        // "<unknown>:0: note: ..." has a line and no column.
        if (line.substr(cursor, 2) != ": ")
        {
            if (cursor >= line.size() || line[cursor] != ':')
            {
                continue;
            }
            cursor++;
            if (!ParseNumber(line, &cursor, &col) || line.substr(cursor, 2) != ": ")
            {
                continue;
            }
        }
        cursor += 2;
        Severity severity = Severity::Error;
        if (!ParseSeverity(line, &cursor, &severity))
        {
            continue;
        }
        header->file = std::string(line.substr(0, i));
        header->line = row;
        header->column = col;
        header->severity = severity;
        header->message = std::string(line.substr(cursor));
        return true;
    }
    return false;
}

bool IsCaretLine(std::string_view line)
{
    bool caret = false;
    for (const char c : line)
    {
        if (c == '^')
        {
            caret = true;
        }
        else if (c != ' ' && c != '~')
        {
            return false;
        }
    }
    return caret;
}

std::vector<std::string_view> SplitLines(std::string_view text)
{
    std::vector<std::string_view> lines;
    size_t begin = 0;
    while (begin <= text.size())
    {
        size_t end = text.find('\n', begin);
        if (end == std::string_view::npos)
        {
            end = text.size();
        }
        std::string_view line = text.substr(begin, end - begin);
        if (!line.empty() && line.back() == '\r')
        {
            line.remove_suffix(1);
        }
        lines.push_back(line);
        begin = end + 1;
    }
    return lines;
}

} // namespace

const char* SeverityName(Severity severity)
{
    switch (severity)
    {
    case Severity::Error:
        return "error";
    case Severity::Warning:
        return "warning";
    case Severity::Remark:
        return "remark";
    case Severity::Note:
        return "note";
    }
    return "";
}

std::vector<SwiftDiagnostic> ParseSwiftDiagnostics(std::string_view output)
{
    std::vector<SwiftDiagnostic> result;
    const std::vector<std::string_view> lines = SplitLines(output);
    for (size_t i = 0; i < lines.size(); i++)
    {
        Header header;
        if (!ParseHeader(lines[i], &header))
        {
            continue;
        }
        std::string sourceLine;
        uint32_t length = 1;
        std::vector<FixIt> fixits;
        size_t next = i + 1;
        // The source line, the caret line and the optional fix-it lines of this diagnostic.
        if (next + 1 < lines.size() && IsCaretLine(lines[next + 1]) && header.line != 0)
        {
            sourceLine = std::string(lines[next]);
            const std::string_view caret = lines[next + 1];
            uint32_t width = 0;
            for (const char c : caret)
            {
                width += c == '~' || c == '^' ? 1 : 0;
            }
            length = width == 0 ? 1 : width;
            next += 2;
            Header probe;
            while (next < lines.size() && !lines[next].empty() && !ParseHeader(lines[next], &probe))
            {
                const std::string_view text = lines[next];
                const size_t first = text.find_first_not_of(' ');
                if (first == std::string_view::npos)
                {
                    break;
                }
                FixIt fixit;
                fixit.text = std::string(text.substr(first));
                while (!fixit.text.empty() && fixit.text.back() == ' ')
                {
                    fixit.text.pop_back();
                }
                fixit.column = static_cast<uint32_t>(first + 1);
                fixits.push_back(std::move(fixit));
                next++;
            }
        }
        if (header.severity == Severity::Note && !result.empty())
        {
            SwiftNote note;
            note.file = header.file;
            note.line = header.line;
            note.column = header.column;
            note.message = header.message;
            note.fixits = std::move(fixits);
            result.back().notes.push_back(std::move(note));
        }
        else
        {
            SwiftDiagnostic diagnostic;
            diagnostic.file = header.file;
            diagnostic.line = header.line;
            diagnostic.column = header.column;
            diagnostic.severity = header.severity;
            diagnostic.message = header.message;
            diagnostic.sourceLine = std::move(sourceLine);
            diagnostic.length = length;
            diagnostic.fixits = std::move(fixits);
            result.push_back(std::move(diagnostic));
        }
        i = next - 1;
    }
    return result;
}

} // namespace FeatherOS::SwiftDiag
