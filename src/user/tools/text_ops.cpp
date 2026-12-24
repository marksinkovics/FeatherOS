#include "text_ops.h"

#include <ctype.h>
#include <regex.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace FeatherOS::User::Tools
{

namespace
{

int Escape(const std::string& set, size_t* at)
{
    const char c = set[*at + 1];
    *at += 2;
    switch (c)
    {
    case 'n':
        return '\n';
    case 't':
        return '\t';
    case 'r':
        return '\r';
    case 'a':
        return '\a';
    case 'b':
        return '\b';
    case 'f':
        return '\f';
    case 'v':
        return '\v';
    case '\\':
        return '\\';
    default:
        if (c >= '0' && c <= '7')
        {
            int value = c - '0';
            int digits = 1;
            while (digits < 3 && *at < set.size() && set[*at] >= '0' && set[*at] <= '7')
            {
                value = value * 8 + (set[(*at)++] - '0');
                ++digits;
            }
            return value & 0xff;
        }
        return static_cast<unsigned char>(c);
    }
}

void AddClass(const std::string& name, std::string* out)
{
    for (int c = 0; c < 256; ++c)
    {
        bool in = false;
        if (name == "alpha")
        {
            in = isalpha(c) != 0;
        }
        else if (name == "digit")
        {
            in = isdigit(c) != 0;
        }
        else if (name == "alnum")
        {
            in = isalnum(c) != 0;
        }
        else if (name == "upper")
        {
            in = isupper(c) != 0;
        }
        else if (name == "lower")
        {
            in = islower(c) != 0;
        }
        else if (name == "space")
        {
            in = isspace(c) != 0;
        }
        else if (name == "blank")
        {
            in = c == ' ' || c == '\t';
        }
        else if (name == "punct")
        {
            in = ispunct(c) != 0;
        }
        else if (name == "print")
        {
            in = isprint(c) != 0;
        }
        else if (name == "graph")
        {
            in = isgraph(c) != 0;
        }
        else if (name == "cntrl")
        {
            in = iscntrl(c) != 0;
        }
        else if (name == "xdigit")
        {
            in = isxdigit(c) != 0;
        }
        if (in)
        {
            out->push_back(static_cast<char>(c));
        }
    }
}

} // namespace

std::string ExpandTrSet(const std::string& set)
{
    std::string out;
    size_t at = 0;
    while (at < set.size())
    {
        if (set.compare(at, 2, "[:") == 0)
        {
            const size_t close = set.find(":]", at + 2);
            if (close != std::string::npos)
            {
                AddClass(set.substr(at + 2, close - at - 2), &out);
                at = close + 2;
                continue;
            }
        }
        if (set[at] == '[' && at + 3 < set.size() && set[at + 2] == '*')
        {
            const size_t close = set.find(']', at + 3);
            if (close != std::string::npos)
            {
                const long count = strtol(set.c_str() + at + 3, nullptr, 0);
                out.append(static_cast<size_t>(count), set[at + 1]);
                at = close + 1;
                continue;
            }
        }
        int first;
        if (set[at] == '\\' && at + 1 < set.size())
        {
            first = Escape(set, &at);
        }
        else
        {
            first = static_cast<unsigned char>(set[at++]);
        }
        if (at + 1 < set.size() && set[at] == '-')
        {
            ++at;
            int last;
            if (set[at] == '\\' && at + 1 < set.size())
            {
                last = Escape(set, &at);
            }
            else
            {
                last = static_cast<unsigned char>(set[at++]);
            }
            for (int c = first; c <= last; ++c)
            {
                out.push_back(static_cast<char>(c));
            }
        }
        else
        {
            out.push_back(static_cast<char>(first));
        }
    }
    return out;
}

std::string Translate(const std::string& input, const std::string& set1, const std::string& set2,
                      const TrOptions& options)
{
    std::string first = set1;
    if (options.complement)
    {
        first.clear();
        bool in[256] = {};
        for (const char c : set1)
        {
            in[static_cast<unsigned char>(c)] = true;
        }
        for (int c = 0; c < 256; ++c)
        {
            if (!in[c])
            {
                first.push_back(static_cast<char>(c));
            }
        }
    }
    int map[256];
    bool member[256] = {};
    for (int c = 0; c < 256; ++c)
    {
        map[c] = c;
    }
    for (const char c : first)
    {
        member[static_cast<unsigned char>(c)] = true;
    }
    if (!options.delete_chars && !set2.empty())
    {
        for (size_t i = 0; i < first.size(); ++i)
        {
            const char target = i < set2.size() ? set2[i] : set2.back();
            if (map[static_cast<unsigned char>(first[i])] == static_cast<unsigned char>(first[i]) ||
                true)
            {
                map[static_cast<unsigned char>(first[i])] = static_cast<unsigned char>(target);
            }
        }
    }
    bool squeezable[256] = {};
    const std::string& squeeze_set = options.delete_chars || set2.empty() ? first : set2;
    for (const char c : squeeze_set)
    {
        squeezable[static_cast<unsigned char>(c)] = true;
    }
    std::string out;
    int last = -1;
    for (const char raw : input)
    {
        const auto c = static_cast<unsigned char>(raw);
        if (options.delete_chars && member[c])
        {
            continue;
        }
        const int mapped = (!options.delete_chars && member[c] && !set2.empty()) ? map[c] : c;
        if (options.squeeze && squeezable[mapped] && last == mapped)
        {
            continue;
        }
        out.push_back(static_cast<char>(mapped));
        last = mapped;
    }
    return out;
}

bool ParseCutList(const std::string& list, std::vector<Range>* ranges)
{
    size_t at = 0;
    while (at < list.size())
    {
        char* end = nullptr;
        size_t first = 1;
        size_t last = 0;
        const bool starts_with_dash = list[at] == '-';
        if (!starts_with_dash)
        {
            first = strtoul(list.c_str() + at, &end, 10);
            if (end == list.c_str() + at || first == 0)
            {
                return false;
            }
            at = static_cast<size_t>(end - list.c_str());
            last = first;
        }
        if (at < list.size() && list[at] == '-')
        {
            ++at;
            if (at < list.size() && isdigit(static_cast<unsigned char>(list[at])) != 0)
            {
                last = strtoul(list.c_str() + at, &end, 10);
                at = static_cast<size_t>(end - list.c_str());
            }
            else
            {
                last = 0;
            }
        }
        ranges->push_back({first, last});
        if (at < list.size())
        {
            if (list[at] != ',')
            {
                return false;
            }
            ++at;
        }
    }
    return !ranges->empty();
}

namespace
{

bool Selected(const std::vector<Range>& ranges, size_t index)
{
    for (const Range& range : ranges)
    {
        if (index >= range.first && (range.last == 0 || index <= range.last))
        {
            return true;
        }
    }
    return false;
}

} // namespace

bool CutLine(const std::string& line, const std::vector<Range>& ranges, char delimiter,
             bool by_field, bool only_delimited, std::string* output)
{
    output->clear();
    if (!by_field)
    {
        for (size_t i = 0; i < line.size(); ++i)
        {
            if (Selected(ranges, i + 1))
            {
                output->push_back(line[i]);
            }
        }
        return true;
    }
    if (line.find(delimiter) == std::string::npos)
    {
        if (only_delimited)
        {
            return false;
        }
        *output = line;
        return true;
    }
    size_t index = 1;
    size_t from = 0;
    bool first = true;
    while (true)
    {
        const size_t found = line.find(delimiter, from);
        const std::string field =
            line.substr(from, found == std::string::npos ? found : found - from);
        if (Selected(ranges, index))
        {
            if (!first)
            {
                output->push_back(delimiter);
            }
            *output += field;
            first = false;
        }
        if (found == std::string::npos)
        {
            break;
        }
        from = found + 1;
        ++index;
    }
    return true;
}

std::string Uniq(const std::string& input, const UniqOptions& options)
{
    std::string out;
    std::vector<std::string> lines;
    size_t from = 0;
    while (from < input.size())
    {
        const size_t newline = input.find('\n', from);
        lines.push_back(
            input.substr(from, newline == std::string::npos ? newline : newline - from));
        if (newline == std::string::npos)
        {
            break;
        }
        from = newline + 1;
    }
    auto key = [&](const std::string& line)
    {
        size_t at = 0;
        for (size_t f = 0; f < options.skip_fields; ++f)
        {
            while (at < line.size() && (line[at] == ' ' || line[at] == '\t'))
            {
                ++at;
            }
            while (at < line.size() && line[at] != ' ' && line[at] != '\t')
            {
                ++at;
            }
        }
        at = std::min(line.size(), at + options.skip_chars);
        std::string result = line.substr(at);
        if (options.ignore_case)
        {
            for (char& c : result)
            {
                c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
            }
        }
        return result;
    };
    size_t i = 0;
    while (i < lines.size())
    {
        size_t j = i + 1;
        const std::string current = key(lines[i]);
        while (j < lines.size() && key(lines[j]) == current)
        {
            ++j;
        }
        const size_t count = j - i;
        if ((!options.duplicates_only || count > 1) && (!options.unique_only || count == 1))
        {
            if (options.count)
            {
                char prefix[32];
                snprintf(prefix, sizeof(prefix), "%7zu ", count);
                out += prefix;
            }
            out += lines[i] + "\n";
        }
        i = j;
    }
    return out;
}

namespace
{

struct ExprParser
{
    const std::vector<std::string>& words;
    size_t at = 0;
    std::string* error;
    bool failed = false;
    int fail_code = 2;

    struct Val
    {
        std::string text;
        bool numeric = false;
        long long number = 0;
    };

    static Val Make(const std::string& text)
    {
        Val value;
        value.text = text;
        char* end = nullptr;
        value.number = strtoll(text.c_str(), &end, 10);
        value.numeric = !text.empty() && *end == '\0';
        return value;
    }
    static Val Make(long long number)
    {
        Val value;
        value.text = std::to_string(number);
        value.number = number;
        value.numeric = true;
        return value;
    }
    static bool Truth(const Val& value)
    {
        return value.numeric ? value.number != 0 : !value.text.empty();
    }
    bool More(const char* word) const
    {
        return at < words.size() && words[at] == word;
    }
    Val Fail(const char* message, int code = 2)
    {
        if (!failed)
        {
            *error = message;
            fail_code = code;
        }
        failed = true;
        return Make("");
    }

    Val Primary()
    {
        if (at >= words.size())
        {
            return Fail("syntax error");
        }
        if (words[at] == "(")
        {
            ++at;
            Val inner = Or();
            if (!More(")"))
            {
                return Fail("syntax error: expecting ')'");
            }
            ++at;
            return inner;
        }
        return Make(words[at++]);
    }
    Val Match()
    {
        Val left = Primary();
        while (More(":"))
        {
            ++at;
            Val right = Primary();
            regex_t regex;
            if (regcomp(&regex, right.text.c_str(), 0) != 0)
            {
                return Fail("Invalid regular expression", 2);
            }
            regmatch_t groups[2];
            const bool matched =
                regexec(&regex, left.text.c_str(), 2, groups, 0) == 0 && groups[0].rm_so == 0;
            const bool has_group = regex.re_nsub > 0;
            if (!matched)
            {
                left = has_group ? Make("") : Make(0);
            }
            else if (has_group)
            {
                left = groups[1].rm_so < 0
                           ? Make("")
                           : Make(left.text.substr(
                                 static_cast<size_t>(groups[1].rm_so),
                                 static_cast<size_t>(groups[1].rm_eo - groups[1].rm_so)));
            }
            else
            {
                left = Make(static_cast<long long>(groups[0].rm_eo));
            }
            regfree(&regex);
        }
        return left;
    }
    Val Mul()
    {
        Val left = Match();
        while (More("*") || More("/") || More("%"))
        {
            const std::string op = words[at++];
            Val right = Match();
            if (!left.numeric || !right.numeric)
            {
                return Fail("non-integer argument", 2);
            }
            if (op != "*" && right.number == 0)
            {
                return Fail("division by zero", 2);
            }
            left = Make(op == "*"   ? left.number * right.number
                        : op == "/" ? left.number / right.number
                                    : left.number % right.number);
        }
        return left;
    }
    Val Add()
    {
        Val left = Mul();
        while (More("+") || More("-"))
        {
            const std::string op = words[at++];
            Val right = Mul();
            if (!left.numeric || !right.numeric)
            {
                return Fail("non-integer argument", 2);
            }
            left = Make(op == "+" ? left.number + right.number : left.number - right.number);
        }
        return left;
    }
    Val Compare()
    {
        Val left = Add();
        while (More("=") || More("==") || More("!=") || More("<") || More("<=") || More(">") ||
               More(">="))
        {
            const std::string op = words[at++];
            Val right = Add();
            const int order = left.numeric && right.numeric
                                  ? (left.number < right.number ? -1 : left.number > right.number)
                                  : left.text.compare(right.text);
            bool result = false;
            if (op == "=" || op == "==")
            {
                result = order == 0;
            }
            else if (op == "!=")
            {
                result = order != 0;
            }
            else if (op == "<")
            {
                result = order < 0;
            }
            else if (op == "<=")
            {
                result = order <= 0;
            }
            else if (op == ">")
            {
                result = order > 0;
            }
            else
            {
                result = order >= 0;
            }
            left = Make(result ? 1 : 0);
        }
        return left;
    }
    Val And()
    {
        Val left = Compare();
        while (More("&"))
        {
            ++at;
            Val right = Compare();
            left = Truth(left) && Truth(right) ? left : Make(0);
        }
        return left;
    }
    Val Or()
    {
        Val left = And();
        while (More("|"))
        {
            ++at;
            Val right = And();
            left = Truth(left) ? left : right;
        }
        return left;
    }
};

} // namespace

int Expr(const std::vector<std::string>& words, std::string* result, std::string* error)
{
    ExprParser parser{words, 0, error};
    ExprParser::Val value = parser.Or();
    if (!parser.failed && parser.at < words.size())
    {
        parser.Fail("syntax error");
    }
    if (parser.failed)
    {
        return parser.fail_code;
    }
    *result = value.text;
    return ExprParser::Truth(value) ? 0 : 1;
}

} // namespace FeatherOS::User::Tools
