#include "user/sh/words.h"

#include <algorithm>
#include <ctype.h>
#include <dirent.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

namespace FeatherOS::User::Sh
{

int ParseInteger(const std::string& text)
{
    return static_cast<int>(strtol(text.c_str(), nullptr, 10));
}

namespace
{

size_t FindParen(const std::string& text, size_t index)
{
    int depth = 1;
    while (index < text.size())
    {
        const char c = text[index];
        if (c == '\\')
        {
            index += 2;
        }
        else if (c == '\'')
        {
            const size_t close = text.find('\'', index + 1);
            if (close == std::string::npos)
            {
                return std::string::npos;
            }
            index = close + 1;
        }
        else if (c == '"' || c == '`' || c == '$')
        {
            index = SkipQuoted(text, index);
            if (index == std::string::npos)
            {
                return index;
            }
        }
        else if (c == '(')
        {
            ++depth;
            ++index;
        }
        else if (c == ')')
        {
            if (--depth == 0)
            {
                return index + 1;
            }
            ++index;
        }
        else
        {
            ++index;
        }
    }
    return std::string::npos;
}

size_t FindBrace(const std::string& text, size_t index)
{
    while (index < text.size())
    {
        const char c = text[index];
        if (c == '\\')
        {
            index += 2;
        }
        else if (c == '\'')
        {
            const size_t close = text.find('\'', index + 1);
            if (close == std::string::npos)
            {
                return std::string::npos;
            }
            index = close + 1;
        }
        else if (c == '"' || c == '`' || c == '$')
        {
            index = SkipQuoted(text, index);
            if (index == std::string::npos)
            {
                return index;
            }
        }
        else if (c == '}')
        {
            return index + 1;
        }
        else
        {
            ++index;
        }
    }
    return std::string::npos;
}

bool IsSpecialParameter(char c)
{
    return strchr("?#$!@*-", c) != nullptr;
}

struct Field
{
    std::string text;
    // One byte per character of text: 1 if it was quoted.
    std::string mask;
};

std::string EscapedPattern(const Field& field);

class Expander
{
public:
    enum class Mode : unsigned char
    {
        Fields,
        Single,
        Pattern,
        HereDocument,
    };

    Expander(ExpansionHost& host, Mode mode) : host_(host), mode_(mode) {}

    bool Run(const std::string& raw);
    std::vector<Field>& Fields()
    {
        return fields_;
    }
    const std::string& Error() const
    {
        return error_;
    }

private:
    bool Splitting() const
    {
        return mode_ == Mode::Fields;
    }
    void Append(char c, bool quoted);
    void EndField();
    void AppendValue(const std::string& value, bool quoted);
    void AppendPositionals(bool star, bool quoted);
    std::string Separator() const;
    std::string Ifs() const;
    bool Dollar(const std::string& raw, size_t* index, bool quoted);
    bool Braced(const std::string& inner, bool quoted);
    bool Lookup(const std::string& name, std::string* value);
    bool Fail(const std::string& message);
    bool Nested(const std::string& raw, Mode mode, std::string* result);

    ExpansionHost& host_;
    Mode mode_;
    std::vector<Field> fields_;
    Field current_;
    bool started_ = false;
    bool prior_started_ = false;
    std::string error_;
};

bool Expander::Fail(const std::string& message)
{
    if (error_.empty())
    {
        error_ = message;
    }
    return false;
}

void Expander::Append(char c, bool quoted)
{
    current_.text += c;
    current_.mask += quoted ? '\1' : '\0';
    started_ = true;
}

void Expander::EndField()
{
    if (started_)
    {
        fields_.push_back(std::move(current_));
    }
    current_ = Field{};
    started_ = false;
}

std::string Expander::Ifs() const
{
    std::string ifs;
    if (!host_.Get("IFS", &ifs))
    {
        ifs = " \t\n";
    }
    return ifs;
}

std::string Expander::Separator() const
{
    std::string ifs;
    if (!host_.Get("IFS", &ifs))
    {
        return " ";
    }
    return ifs.substr(0, 1);
}

void Expander::AppendValue(const std::string& value, bool quoted)
{
    if (quoted || !Splitting())
    {
        for (const char c : value)
        {
            Append(c, quoted);
        }
        started_ = started_ || quoted;
        return;
    }
    const std::string ifs = Ifs();
    for (const char c : value)
    {
        if (ifs.find(c) != std::string::npos)
        {
            EndField();
        }
        else
        {
            Append(c, false);
        }
    }
}

void Expander::AppendPositionals(bool star, bool quoted)
{
    const std::vector<std::string> params = host_.Positionals();
    if (!Splitting())
    {
        std::string joined;
        const std::string separator = star ? Separator() : " ";
        for (size_t index = 0; index < params.size(); ++index)
        {
            joined += index > 0 ? separator : "";
            joined += params[index];
        }
        AppendValue(joined, quoted);
        return;
    }
    if (quoted && star)
    {
        std::string joined;
        for (size_t index = 0; index < params.size(); ++index)
        {
            joined += index > 0 ? Separator() : "";
            joined += params[index];
        }
        AppendValue(joined, true);
        return;
    }
    if (params.empty())
    {
        if (quoted && current_.text.empty() && !prior_started_)
        {
            started_ = false;
        }
        return;
    }
    for (size_t index = 0; index < params.size(); ++index)
    {
        if (index > 0)
        {
            EndField();
        }
        AppendValue(params[index], quoted);
        started_ = started_ || quoted;
    }
}

bool Expander::Lookup(const std::string& name, std::string* value)
{
    if (name == "@" || name == "*")
    {
        value->clear();
        const std::vector<std::string> params = host_.Positionals();
        for (size_t index = 0; index < params.size(); ++index)
        {
            *value += index > 0 ? " " : "";
            *value += params[index];
        }
        return true;
    }
    return host_.Get(name, value);
}

bool Expander::Nested(const std::string& raw, Mode mode, std::string* result)
{
    Expander inner(host_, mode);
    if (!inner.Run(raw))
    {
        return Fail(inner.Error());
    }
    result->clear();
    if (!inner.Fields().empty())
    {
        *result = inner.Fields()[0].text;
    }
    return true;
}

long long RemoveAffix(const std::string& value, const std::string& pattern, bool suffix,
                      bool longest)
{
    const size_t size = value.size();
    if (suffix)
    {
        for (size_t step = 0; step <= size; ++step)
        {
            const size_t start = longest ? step : size - step;
            if (MatchPattern(pattern, value.substr(start)))
            {
                return static_cast<long long>(start);
            }
        }
        return -1;
    }
    for (size_t step = 0; step <= size; ++step)
    {
        const size_t end = longest ? size - step : step;
        if (MatchPattern(pattern, value.substr(0, end)))
        {
            return static_cast<long long>(end);
        }
    }
    return -1;
}

bool Expander::Braced(const std::string& inner, bool quoted)
{
    if (inner.empty())
    {
        return Fail("bad substitution");
    }
    if (inner.size() > 1 && inner[0] == '#')
    {
        std::string value;
        Lookup(inner.substr(1), &value);
        AppendValue(std::to_string(value.size()), quoted);
        return true;
    }
    size_t end = 1;
    if (isalpha(static_cast<unsigned char>(inner[0])) != 0 || inner[0] == '_')
    {
        while (end < inner.size() &&
               (isalnum(static_cast<unsigned char>(inner[end])) != 0 || inner[end] == '_'))
        {
            ++end;
        }
    }
    else if (isdigit(static_cast<unsigned char>(inner[0])) != 0)
    {
        while (end < inner.size() && isdigit(static_cast<unsigned char>(inner[end])) != 0)
        {
            ++end;
        }
    }
    else if (!IsSpecialParameter(inner[0]))
    {
        return Fail("bad substitution");
    }
    const std::string name = inner.substr(0, end);
    const std::string rest = inner.substr(end);
    std::string value;
    const bool set = Lookup(name, &value);
    if (rest.empty())
    {
        if (name == "@" || name == "*")
        {
            AppendPositionals(name == "*", quoted);
            return true;
        }
        if (!set && host_.NoUnset())
        {
            return Fail(name + ": unbound variable");
        }
        AppendValue(value, quoted);
        return true;
    }
    bool colon = false;
    size_t at = 0;
    if (rest[0] == ':' && rest.size() > 1 && strchr("-=+?", rest[1]) != nullptr)
    {
        colon = true;
        at = 1;
    }
    const char op = rest[at];
    const std::string word = rest.substr(at + 1);
    if (strchr("-=+?", op) != nullptr)
    {
        const bool missing = !set || (colon && value.empty());
        std::string text;
        if (op == '+')
        {
            if (!missing)
            {
                if (!Nested(word, Mode::Single, &text))
                {
                    return false;
                }
                AppendValue(text, quoted);
            }
            return true;
        }
        if (!missing)
        {
            AppendValue(value, quoted);
            return true;
        }
        if (!Nested(word, Mode::Single, &text))
        {
            return false;
        }
        if (op == '?')
        {
            return Fail(name + ": " + (word.empty() ? "parameter null or not set" : text));
        }
        if (op == '=')
        {
            host_.Set(name, text);
        }
        AppendValue(text, quoted);
        return true;
    }
    if (op == '%' || op == '#')
    {
        const bool longest = !word.empty() && word[0] == op;
        std::string pattern;
        const std::string raw_pattern = longest ? word.substr(1) : word;
        Expander inner_expander(host_, Mode::Pattern);
        if (!inner_expander.Run(raw_pattern))
        {
            return Fail(inner_expander.Error());
        }
        if (!inner_expander.Fields().empty())
        {
            pattern = EscapedPattern(inner_expander.Fields()[0]);
        }
        const long long cut = RemoveAffix(value, pattern, op == '%', longest);
        if (cut >= 0)
        {
            value = op == '%' ? value.substr(0, static_cast<size_t>(cut))
                              : value.substr(static_cast<size_t>(cut));
        }
        AppendValue(value, quoted);
        return true;
    }
    return Fail("bad substitution");
}

bool Expander::Dollar(const std::string& raw, size_t* index, bool quoted)
{
    const size_t start = *index;
    const size_t next = start + 1;
    if (next >= raw.size())
    {
        Append('$', quoted);
        *index = next;
        return true;
    }
    const char c = raw[next];
    if (c == '(')
    {
        const size_t end = SkipQuoted(raw, start);
        if (end == std::string::npos)
        {
            return Fail("unterminated $(");
        }
        *index = end;
        if (raw.compare(next, 2, "((") == 0 && end >= 2 && raw[end - 2] == ')')
        {
            std::string expression;
            if (!Nested(raw.substr(start + 3, end - 2 - (start + 3)), Mode::Single, &expression))
            {
                return false;
            }
            long long value = 0;
            std::string error;
            if (!EvaluateArithmetic(host_, expression, &value, &error))
            {
                return Fail(error);
            }
            AppendValue(std::to_string(value), quoted);
            return true;
        }
        std::string output = host_.Substitute(raw.substr(start + 2, end - 1 - (start + 2)));
        while (!output.empty() && output.back() == '\n')
        {
            output.pop_back();
        }
        AppendValue(output, quoted);
        return true;
    }
    if (c == '{')
    {
        const size_t end = SkipQuoted(raw, start);
        if (end == std::string::npos)
        {
            return Fail("unterminated ${");
        }
        *index = end;
        return Braced(raw.substr(start + 2, end - 1 - (start + 2)), quoted);
    }
    std::string name;
    if (isalpha(static_cast<unsigned char>(c)) != 0 || c == '_')
    {
        size_t end = next;
        while (end < raw.size() &&
               (isalnum(static_cast<unsigned char>(raw[end])) != 0 || raw[end] == '_'))
        {
            ++end;
        }
        name = raw.substr(next, end - next);
        *index = end;
    }
    else if (isdigit(static_cast<unsigned char>(c)) != 0 || IsSpecialParameter(c))
    {
        name = std::string(1, c);
        *index = next + 1;
    }
    else
    {
        Append('$', quoted);
        *index = next;
        return true;
    }
    if (name == "@" || name == "*")
    {
        AppendPositionals(name == "*", quoted);
        return true;
    }
    std::string value;
    if (!host_.Get(name, &value) && host_.NoUnset())
    {
        return Fail(name + ": unbound variable");
    }
    AppendValue(value, quoted);
    return true;
}

bool Expander::Run(const std::string& raw)
{
    const bool here = mode_ == Mode::HereDocument;
    bool in_double = here;
    size_t index = 0;
    while (index < raw.size() && error_.empty())
    {
        const char c = raw[index];
        if (c == '\\')
        {
            const char next = index + 1 < raw.size() ? raw[index + 1] : '\0';
            if (next == '\n')
            {
                index += 2;
            }
            else if (in_double && strchr("$`\"\\", next) == nullptr)
            {
                Append('\\', true);
                ++index;
            }
            else if (here && next == '"')
            {
                Append('\\', true);
                ++index;
            }
            else if (next == '\0')
            {
                Append('\\', true);
                ++index;
            }
            else
            {
                Append(next, true);
                index += 2;
            }
        }
        else if (c == '\'' && !in_double)
        {
            const size_t close = raw.find('\'', index + 1);
            if (close == std::string::npos)
            {
                Fail("unterminated single quote");
                break;
            }
            started_ = true;
            for (size_t at = index + 1; at < close; ++at)
            {
                Append(raw[at], true);
            }
            index = close + 1;
        }
        else if (c == '"' && !here)
        {
            if (!in_double)
            {
                prior_started_ = started_;
                started_ = true;
            }
            in_double = !in_double;
            ++index;
        }
        else if (c == '$')
        {
            if (!Dollar(raw, &index, in_double))
            {
                break;
            }
        }
        else if (c == '`')
        {
            const size_t end = SkipQuoted(raw, index);
            if (end == std::string::npos)
            {
                Fail("unterminated backquote");
                break;
            }
            std::string script;
            for (size_t at = index + 1; at + 1 < end; ++at)
            {
                if (raw[at] == '\\' && at + 2 < end && strchr("$`\\", raw[at + 1]) != nullptr)
                {
                    ++at;
                }
                script += raw[at];
            }
            std::string output = host_.Substitute(script);
            while (!output.empty() && output.back() == '\n')
            {
                output.pop_back();
            }
            AppendValue(output, in_double);
            index = end;
        }
        else if (c == '~' && index == 0 && !in_double && mode_ != Mode::HereDocument &&
                 (raw.size() == 1 || raw[1] == '/'))
        {
            std::string home;
            if (host_.Get("HOME", &home))
            {
                for (const char h : home)
                {
                    Append(h, true);
                }
                started_ = true;
            }
            else
            {
                Append('~', false);
            }
            ++index;
        }
        else
        {
            Append(c, in_double);
            ++index;
        }
    }
    if (!error_.empty())
    {
        return false;
    }
    if (Splitting())
    {
        EndField();
    }
    else
    {
        fields_.push_back(std::move(current_));
        current_ = Field{};
    }
    return true;
}

bool HasMagic(const Field& field)
{
    for (size_t index = 0; index < field.text.size(); ++index)
    {
        if (field.mask[index] == '\0' && strchr("*?[", field.text[index]) != nullptr)
        {
            return true;
        }
    }
    return false;
}

std::string EscapedPattern(const Field& field)
{
    std::string pattern;
    for (size_t index = 0; index < field.text.size(); ++index)
    {
        if (field.mask[index] != '\0' && strchr("*?[]\\", field.text[index]) != nullptr)
        {
            pattern += '\\';
        }
        pattern += field.text[index];
    }
    return pattern;
}

std::string Unescaped(const std::string& pattern)
{
    std::string text;
    for (size_t index = 0; index < pattern.size(); ++index)
    {
        if (pattern[index] == '\\' && index + 1 < pattern.size())
        {
            ++index;
        }
        text += pattern[index];
    }
    return text;
}

bool Exists(const std::string& path)
{
    struct stat status;
    return lstat(path.c_str(), &status) == 0;
}

void GlobComponents(const std::string& prefix, const std::vector<std::string>& parts, size_t index,
                    std::vector<std::string>* matches)
{
    if (index == parts.size())
    {
        if (Exists(prefix))
        {
            matches->push_back(prefix);
        }
        return;
    }
    const std::string& part = parts[index];
    const bool magic = part.find_first_of("*?[") != std::string::npos;
    if (!magic)
    {
        std::string next = prefix;
        if (!next.empty() && next.back() != '/')
        {
            next += '/';
        }
        next += Unescaped(part);
        if (index + 1 == parts.size() || Exists(next))
        {
            GlobComponents(next, parts, index + 1, matches);
        }
        return;
    }
    DIR* directory = opendir(prefix.empty() ? "." : prefix.c_str());
    if (directory == nullptr)
    {
        return;
    }
    std::vector<std::string> names;
    while (const dirent* entry = readdir(directory))
    {
        const std::string name = entry->d_name;
        if (name == "." || name == "..")
        {
            continue;
        }
        if (name[0] == '.' && part[0] != '.')
        {
            continue;
        }
        if (MatchPattern(part, name))
        {
            names.push_back(name);
        }
    }
    closedir(directory);
    std::sort(names.begin(), names.end());
    for (const std::string& name : names)
    {
        std::string next = prefix;
        if (!next.empty() && next.back() != '/')
        {
            next += '/';
        }
        GlobComponents(next + name, parts, index + 1, matches);
    }
}

std::vector<std::string> Glob(const std::string& pattern)
{
    std::vector<std::string> parts;
    std::string prefix;
    size_t start = 0;
    if (!pattern.empty() && pattern[0] == '/')
    {
        prefix = "/";
        start = 1;
    }
    while (start <= pattern.size())
    {
        size_t slash = pattern.find('/', start);
        if (slash == std::string::npos)
        {
            slash = pattern.size();
        }
        if (slash > start)
        {
            parts.push_back(pattern.substr(start, slash - start));
        }
        start = slash + 1;
    }
    std::vector<std::string> matches;
    GlobComponents(prefix, parts, 0, &matches);
    return matches;
}

} // namespace

size_t SkipQuoted(const std::string& text, size_t start)
{
    const char c = text[start];
    size_t index = start + 1;
    if (c == '\'')
    {
        const size_t close = text.find('\'', index);
        return close == std::string::npos ? close : close + 1;
    }
    if (c == '"')
    {
        while (index < text.size())
        {
            if (text[index] == '\\')
            {
                index += 2;
            }
            else if (text[index] == '"')
            {
                return index + 1;
            }
            else if (text[index] == '$' || text[index] == '`')
            {
                index = SkipQuoted(text, index);
                if (index == std::string::npos)
                {
                    return index;
                }
            }
            else
            {
                ++index;
            }
        }
        return std::string::npos;
    }
    if (c == '`')
    {
        while (index < text.size())
        {
            if (text[index] == '\\')
            {
                index += 2;
            }
            else if (text[index] == '`')
            {
                return index + 1;
            }
            else
            {
                ++index;
            }
        }
        return std::string::npos;
    }
    if (c == '$' && index < text.size())
    {
        if (text[index] == '(')
        {
            return FindParen(text, index + 1);
        }
        if (text[index] == '{')
        {
            return FindBrace(text, index + 1);
        }
    }
    return index;
}

std::string RemoveQuotes(const std::string& raw)
{
    std::string text;
    for (size_t index = 0; index < raw.size(); ++index)
    {
        if (raw[index] == '\\' && index + 1 < raw.size())
        {
            text += raw[++index];
        }
        else if (raw[index] != '\'' && raw[index] != '"')
        {
            text += raw[index];
        }
    }
    return text;
}

bool ExpandWord(ExpansionHost& host, const std::string& raw, std::vector<std::string>* fields,
                std::string* error)
{
    Expander expander(host, Expander::Mode::Fields);
    if (!expander.Run(raw))
    {
        *error = expander.Error();
        return false;
    }
    for (const Field& field : expander.Fields())
    {
        if (!host.NoGlob() && HasMagic(field))
        {
            const std::vector<std::string> matches = Glob(EscapedPattern(field));
            if (!matches.empty())
            {
                fields->insert(fields->end(), matches.begin(), matches.end());
                continue;
            }
        }
        fields->push_back(field.text);
    }
    return true;
}

bool ExpandString(ExpansionHost& host, const std::string& raw, std::string* result,
                  std::string* error)
{
    Expander expander(host, Expander::Mode::Single);
    if (!expander.Run(raw))
    {
        *error = expander.Error();
        return false;
    }
    *result = expander.Fields().empty() ? std::string() : expander.Fields()[0].text;
    return true;
}

bool ExpandPattern(ExpansionHost& host, const std::string& raw, std::string* pattern,
                   std::string* error)
{
    Expander expander(host, Expander::Mode::Pattern);
    if (!expander.Run(raw))
    {
        *error = expander.Error();
        return false;
    }
    *pattern = expander.Fields().empty() ? std::string() : EscapedPattern(expander.Fields()[0]);
    return true;
}

bool ExpandHereDocument(ExpansionHost& host, const std::string& text, std::string* result,
                        std::string* error)
{
    Expander expander(host, Expander::Mode::HereDocument);
    if (!expander.Run(text))
    {
        *error = expander.Error();
        return false;
    }
    *result = expander.Fields().empty() ? std::string() : expander.Fields()[0].text;
    return true;
}

namespace
{

// Index after a [set] that starts at pattern[start], or 0 if it is not closed. matched says
// whether c is in it.
size_t MatchBracket(const std::string& pattern, size_t start, char c, bool* matched)
{
    size_t index = start + 1;
    bool negate = false;
    if (index < pattern.size() && (pattern[index] == '!' || pattern[index] == '^'))
    {
        negate = true;
        ++index;
    }
    bool found = false;
    bool first = true;
    while (index < pattern.size())
    {
        char low = pattern[index];
        if (low == ']' && !first)
        {
            *matched = found != negate;
            return index + 1;
        }
        first = false;
        if (low == '\\' && index + 1 < pattern.size())
        {
            low = pattern[++index];
        }
        char high = low;
        if (index + 2 < pattern.size() && pattern[index + 1] == '-' && pattern[index + 2] != ']')
        {
            high = pattern[index + 2];
            index += 2;
        }
        found = found || (c >= low && c <= high);
        ++index;
    }
    return 0;
}

} // namespace

bool MatchPattern(const std::string& pattern, const std::string& text)
{
    size_t p = 0;
    size_t t = 0;
    size_t star = std::string::npos;
    size_t star_text = 0;
    while (t < text.size())
    {
        if (p < pattern.size())
        {
            const char c = pattern[p];
            if (c == '*')
            {
                star = p++;
                star_text = t;
                continue;
            }
            if (c == '?')
            {
                ++p;
                ++t;
                continue;
            }
            if (c == '[')
            {
                bool matched = false;
                const size_t after = MatchBracket(pattern, p, text[t], &matched);
                if (after != 0)
                {
                    if (matched)
                    {
                        p = after;
                        ++t;
                        continue;
                    }
                }
                else if (text[t] == '[')
                {
                    ++p;
                    ++t;
                    continue;
                }
            }
            else
            {
                size_t advance = 1;
                char literal = c;
                if (c == '\\' && p + 1 < pattern.size())
                {
                    literal = pattern[p + 1];
                    advance = 2;
                }
                if (text[t] == literal)
                {
                    p += advance;
                    ++t;
                    continue;
                }
            }
        }
        if (star == std::string::npos)
        {
            return false;
        }
        p = star + 1;
        t = ++star_text;
    }
    while (p < pattern.size() && pattern[p] == '*')
    {
        ++p;
    }
    return p == pattern.size();
}

namespace
{

class Arithmetic
{
public:
    Arithmetic(ExpansionHost& host, const std::string& text) : host_(host), text_(text) {}

    bool Run(long long* value, std::string* error)
    {
        *value = Ternary();
        SkipSpace();
        if (error_.empty() && position_ < text_.size())
        {
            error_ = "bad arithmetic expression";
        }
        *error = error_;
        return error_.empty();
    }

private:
    void SkipSpace()
    {
        while (position_ < text_.size() && isspace(static_cast<unsigned char>(text_[position_])))
        {
            ++position_;
        }
    }
    bool Take(const char* token)
    {
        SkipSpace();
        const size_t length = strlen(token);
        if (text_.compare(position_, length, token) != 0)
        {
            return false;
        }
        position_ += length;
        return true;
    }
    bool TakeSingle(char c, const char* not_followed_by)
    {
        SkipSpace();
        if (position_ < text_.size() && text_[position_] == c &&
            (position_ + 1 >= text_.size() ||
             strchr(not_followed_by, text_[position_ + 1]) == nullptr))
        {
            ++position_;
            return true;
        }
        return false;
    }
    long long Ternary()
    {
        const long long condition = LogicalOr();
        if (TakeSingle('?', ""))
        {
            const long long yes = Ternary();
            if (!Take(":"))
            {
                error_ = "bad arithmetic expression";
                return 0;
            }
            const long long no = Ternary();
            return condition != 0 ? yes : no;
        }
        return condition;
    }
    long long LogicalOr()
    {
        long long left = LogicalAnd();
        while (Take("||"))
        {
            const long long right = LogicalAnd();
            left = (left != 0 || right != 0) ? 1 : 0;
        }
        return left;
    }
    long long LogicalAnd()
    {
        long long left = BitOr();
        while (Take("&&"))
        {
            const long long right = BitOr();
            left = (left != 0 && right != 0) ? 1 : 0;
        }
        return left;
    }
    long long BitOr()
    {
        long long left = BitXor();
        while (TakeSingle('|', "|"))
        {
            left |= BitXor();
        }
        return left;
    }
    long long BitXor()
    {
        long long left = BitAnd();
        while (TakeSingle('^', ""))
        {
            left ^= BitAnd();
        }
        return left;
    }
    long long BitAnd()
    {
        long long left = Equality();
        while (TakeSingle('&', "&"))
        {
            left &= Equality();
        }
        return left;
    }
    long long Equality()
    {
        long long left = Relational();
        for (;;)
        {
            if (Take("=="))
            {
                left = left == Relational() ? 1 : 0;
            }
            else if (Take("!="))
            {
                left = left != Relational() ? 1 : 0;
            }
            else
            {
                return left;
            }
        }
    }
    long long Relational()
    {
        long long left = Shift();
        for (;;)
        {
            if (Take("<="))
            {
                left = left <= Shift() ? 1 : 0;
            }
            else if (Take(">="))
            {
                left = left >= Shift() ? 1 : 0;
            }
            else if (TakeSingle('<', "<"))
            {
                left = left < Shift() ? 1 : 0;
            }
            else if (TakeSingle('>', ">"))
            {
                left = left > Shift() ? 1 : 0;
            }
            else
            {
                return left;
            }
        }
    }
    long long Shift()
    {
        long long left = Additive();
        for (;;)
        {
            if (Take("<<"))
            {
                left = static_cast<long long>(static_cast<unsigned long long>(left)
                                              << (Additive() & 63));
            }
            else if (Take(">>"))
            {
                left >>= (Additive() & 63);
            }
            else
            {
                return left;
            }
        }
    }
    long long Additive()
    {
        long long left = Multiplicative();
        for (;;)
        {
            if (TakeSingle('+', ""))
            {
                left += Multiplicative();
            }
            else if (TakeSingle('-', ""))
            {
                left -= Multiplicative();
            }
            else
            {
                return left;
            }
        }
    }
    long long Multiplicative()
    {
        long long left = Unary();
        for (;;)
        {
            const bool times = TakeSingle('*', "");
            const bool divide = !times && TakeSingle('/', "");
            const bool remainder = !times && !divide && TakeSingle('%', "");
            if (!times && !divide && !remainder)
            {
                return left;
            }
            const long long right = Unary();
            if (times)
            {
                left *= right;
            }
            else if (right == 0)
            {
                error_ = "division by zero";
                return 0;
            }
            else
            {
                left = divide ? left / right : left % right;
            }
        }
    }
    long long Unary()
    {
        if (TakeSingle('-', ""))
        {
            return -Unary();
        }
        if (TakeSingle('+', ""))
        {
            return Unary();
        }
        if (TakeSingle('!', ""))
        {
            return Unary() == 0 ? 1 : 0;
        }
        if (TakeSingle('~', ""))
        {
            return ~Unary();
        }
        return Primary();
    }
    long long Primary()
    {
        SkipSpace();
        if (position_ >= text_.size())
        {
            error_ = "bad arithmetic expression";
            return 0;
        }
        if (text_[position_] == '(')
        {
            ++position_;
            const long long value = Ternary();
            if (!Take(")"))
            {
                error_ = "bad arithmetic expression";
            }
            return value;
        }
        const char c = text_[position_];
        if (isdigit(static_cast<unsigned char>(c)) != 0)
        {
            char* end = nullptr;
            const long long value = strtoll(text_.c_str() + position_, &end, 0);
            position_ = static_cast<size_t>(end - text_.c_str());
            return value;
        }
        if (isalpha(static_cast<unsigned char>(c)) != 0 || c == '_')
        {
            size_t end = position_;
            while (end < text_.size() &&
                   (isalnum(static_cast<unsigned char>(text_[end])) != 0 || text_[end] == '_'))
            {
                ++end;
            }
            const std::string name = text_.substr(position_, end - position_);
            position_ = end;
            std::string value;
            if (!host_.Get(name, &value) || value.empty())
            {
                return 0;
            }
            return strtoll(value.c_str(), nullptr, 0);
        }
        error_ = "bad arithmetic expression";
        return 0;
    }

    ExpansionHost& host_;
    const std::string& text_;
    size_t position_ = 0;
    std::string error_;
};

} // namespace

bool EvaluateArithmetic(ExpansionHost& host, const std::string& expression, long long* value,
                        std::string* error)
{
    Arithmetic arithmetic(host, expression);
    return arithmetic.Run(value, error);
}

} // namespace FeatherOS::User::Sh
