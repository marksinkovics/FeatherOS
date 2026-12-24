#include "diagnostics.h"

#include <array>

namespace FeatherOS::Editor
{

namespace
{

struct Marker
{
    std::string_view text;
    Severity severity;
};

constexpr std::array<Marker, 5> Markers = {{
    {": fatal error: ", Severity::Error},
    {": error: ", Severity::Error},
    {": warning: ", Severity::Warning},
    {": note: ", Severity::Note},
    {": remark: ", Severity::Note},
}};

bool AllDigits(std::string_view text)
{
    if (text.empty() || text.size() > 9)
    {
        return false;
    }
    for (const char c : text)
    {
        if (c < '0' || c > '9')
        {
            return false;
        }
    }
    return true;
}

size_t Number(std::string_view text)
{
    size_t value = 0;
    for (const char c : text)
    {
        value = value * 10 + static_cast<size_t>(c - '0');
    }
    return value;
}

// Peels ":digits" off the end of `head`.
bool TakeNumber(std::string_view* head, size_t* value)
{
    const size_t colon = head->rfind(':');
    if (colon == std::string_view::npos || !AllDigits(head->substr(colon + 1)))
    {
        return false;
    }
    *value = Number(head->substr(colon + 1));
    head->remove_suffix(head->size() - colon);
    return true;
}

} // namespace

std::string StripAnsi(std::string_view text)
{
    std::string out;
    out.reserve(text.size());
    for (size_t i = 0; i < text.size(); ++i)
    {
        if (text[i] != '\x1b')
        {
            out.push_back(text[i]);
            continue;
        }
        if (i + 1 < text.size() && text[i + 1] == '[')
        {
            i += 2;
            while (i < text.size() && (text[i] < '@' || text[i] > '~'))
            {
                ++i;
            }
        }
        else if (i + 1 < text.size())
        {
            ++i;
        }
    }
    return out;
}

std::string ResolvePath(std::string_view folder, std::string_view file)
{
    std::string joined;
    if (!file.empty() && file.front() == '/')
    {
        joined = std::string(file);
    }
    else
    {
        joined = std::string(folder) + "/" + std::string(file);
    }
    std::vector<std::string> parts;
    size_t start = 0;
    while (start <= joined.size())
    {
        size_t end = joined.find('/', start);
        if (end == std::string::npos)
        {
            end = joined.size();
        }
        const std::string part = joined.substr(start, end - start);
        if (part == "..")
        {
            if (!parts.empty())
            {
                parts.pop_back();
            }
        }
        else if (!part.empty() && part != ".")
        {
            parts.push_back(part);
        }
        start = end + 1;
    }
    std::string out;
    for (const std::string& part : parts)
    {
        out += "/" + part;
    }
    return out.empty() ? "/" : out;
}

bool ParseDiagnostic(std::string_view line, std::string_view folder, Diagnostic* out)
{
    size_t best = std::string_view::npos;
    const Marker* marker = nullptr;
    for (const Marker& candidate : Markers)
    {
        const size_t at = line.find(candidate.text);
        if (at != std::string_view::npos && at < best)
        {
            best = at;
            marker = &candidate;
        }
    }
    if (marker == nullptr || best == 0)
    {
        return false;
    }
    std::string_view head = line.substr(0, best);
    Diagnostic result;
    result.severity = marker->severity;
    result.message = std::string(line.substr(best + marker->text.size()));
    size_t first = 0;
    size_t second = 0;
    if (TakeNumber(&head, &second))
    {
        if (TakeNumber(&head, &first))
        {
            result.line = first;
            result.column = second;
        }
        else
        {
            result.line = second;
        }
        if (head.empty())
        {
            return false;
        }
        result.file = ResolvePath(folder, head);
    }
    else if (head.find('/') != std::string_view::npos && head.find(' ') == std::string_view::npos)
    {
        result.file = ResolvePath(folder, head);
    }
    *out = std::move(result);
    return true;
}

bool ParseProgress(std::string_view line, size_t* done, size_t* total)
{
    if (line.size() < 5 || line.front() != '[')
    {
        return false;
    }
    const size_t slash = line.find('/');
    const size_t close = line.find(']');
    if (slash == std::string_view::npos || close == std::string_view::npos || slash > close)
    {
        return false;
    }
    const std::string_view left = line.substr(1, slash - 1);
    const std::string_view right = line.substr(slash + 1, close - slash - 1);
    if (!AllDigits(left) || !AllDigits(right))
    {
        return false;
    }
    *done = Number(left);
    *total = Number(right);
    return true;
}

LineKind Classify(std::string_view line)
{
    size_t done = 0;
    size_t total = 0;
    if (line.starts_with("FAILED:") || line.starts_with("ninja: build stopped"))
    {
        return LineKind::Failed;
    }
    if (ParseProgress(line, &done, &total))
    {
        return LineKind::Progress;
    }
    Diagnostic diagnostic;
    if (ParseDiagnostic(line, "/", &diagnostic))
    {
        switch (diagnostic.severity)
        {
        case Severity::Error:
            return LineKind::Error;
        case Severity::Warning:
            return LineKind::Warning;
        case Severity::Note:
            return LineKind::Note;
        }
    }
    return LineKind::Plain;
}

std::vector<Diagnostic> ParseOutput(std::string_view text, std::string_view folder)
{
    std::vector<Diagnostic> result;
    const std::string clean = StripAnsi(text);
    std::string_view rest = clean;
    while (!rest.empty())
    {
        const size_t end = rest.find('\n');
        std::string_view line = rest.substr(0, end);
        rest.remove_prefix(end == std::string_view::npos ? rest.size() : end + 1);
        if (!line.empty() && line.back() == '\r')
        {
            line.remove_suffix(1);
        }
        Diagnostic diagnostic;
        if (ParseDiagnostic(line, folder, &diagnostic))
        {
            result.push_back(std::move(diagnostic));
        }
    }
    return result;
}

} // namespace FeatherOS::Editor
