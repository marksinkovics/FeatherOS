#include "sed_engine.h"

#include <regex.h>
#include <stdlib.h>
#include <string.h>

#include <utility>

namespace FeatherOS::User::Tools
{

namespace
{

struct CompiledRegex
{
    regex_t regex;
    bool valid = false;
    ~CompiledRegex()
    {
        if (valid)
        {
            regfree(&regex);
        }
    }
};

enum class AddressKind : unsigned char
{
    None,
    Line,
    Last,
    Regex,
    Step,
    Plus,
};

struct Address
{
    AddressKind kind = AddressKind::None;
    long number = 0;
    long step = 0;
    std::shared_ptr<CompiledRegex> regex;
};

struct Replacement
{
    // group -1 is literal text.
    int group = -1;
    std::string text;
};

struct Command
{
    Address first;
    Address second;
    bool negate = false;
    char name = 0;
    std::string text;
    std::string label;
    long target = -1;
    std::shared_ptr<CompiledRegex> regex;
    std::vector<Replacement> replacement;
    bool global = false;
    bool print = false;
    bool ignore_case = false;
    long occurrence = 1;
    std::string from;
    std::string to;
    bool active = false;
    long range_end = 0;
    long exit_code = 0;
};

} // namespace

struct SedProgram
{
    std::vector<Command> commands;
    bool extended = false;
    bool quit = false;
    std::shared_ptr<CompiledRegex> last_regex;
    long line_number = 0;
};

Sed::Sed() : m_program(new SedProgram) {}
Sed::~Sed() = default;
bool Sed::Quit() const
{
    return m_program->quit;
}
void Sed::ResetLineNumbers()
{
    m_program->line_number = 0;
}

namespace
{

class Parser
{
public:
    Parser(SedProgram* program, const std::string& script, std::string* error)
        : m_program(program), m_script(script), m_error(error)
    {
    }

    bool Parse()
    {
        std::vector<size_t> blocks;
        while (true)
        {
            SkipSpace(true);
            if (m_at >= m_script.size())
            {
                break;
            }
            if (m_script[m_at] == '#')
            {
                while (m_at < m_script.size() && m_script[m_at] != '\n')
                {
                    ++m_at;
                }
                continue;
            }
            Command command;
            if (!ParseAddress(&command.first))
            {
                return false;
            }
            if (command.first.kind != AddressKind::None)
            {
                SkipSpace(false);
                if (m_at < m_script.size() && m_script[m_at] == ',')
                {
                    ++m_at;
                    SkipSpace(false);
                    if (!ParseAddress(&command.second) || command.second.kind == AddressKind::None)
                    {
                        return Fail("expected a second address");
                    }
                }
            }
            SkipSpace(false);
            while (m_at < m_script.size() && m_script[m_at] == '!')
            {
                command.negate = true;
                ++m_at;
                SkipSpace(false);
            }
            if (m_at >= m_script.size())
            {
                return Fail("missing command");
            }
            command.name = m_script[m_at++];
            if (!ParseCommand(&command, &blocks))
            {
                return false;
            }
            m_program->commands.push_back(std::move(command));
        }
        if (!blocks.empty())
        {
            return Fail("unmatched {");
        }
        for (Command& command : m_program->commands)
        {
            if ((command.name == 'b' || command.name == 't' || command.name == 'T') &&
                !command.label.empty())
            {
                command.target = -1;
                for (size_t index = 0; index < m_program->commands.size(); ++index)
                {
                    if (m_program->commands[index].name == ':' &&
                        m_program->commands[index].label == command.label)
                    {
                        command.target = static_cast<long>(index);
                    }
                }
                if (command.target < 0)
                {
                    return Fail("can't find label for jump to `" + command.label + "'");
                }
            }
        }
        return true;
    }

private:
    bool Fail(const std::string& message)
    {
        *m_error = message;
        return false;
    }

    void SkipSpace(bool newlines)
    {
        while (m_at < m_script.size() &&
               (m_script[m_at] == ' ' || m_script[m_at] == '\t' ||
                (newlines && (m_script[m_at] == '\n' || m_script[m_at] == ';'))))
        {
            ++m_at;
        }
    }

    bool CompileRegex(const std::string& source, bool ignore_case,
                      std::shared_ptr<CompiledRegex>* result)
    {
        if (source.empty())
        {
            *result = nullptr;
            return true;
        }
        auto compiled = std::make_shared<CompiledRegex>();
        std::string pattern;
        for (size_t index = 0; index < source.size(); ++index)
        {
            if (source[index] == '\\' && index + 1 < source.size() && source[index + 1] == 'n')
            {
                pattern += '\n';
                ++index;
            }
            else if (source[index] == '\\' && index + 1 < source.size() && source[index + 1] == 't')
            {
                pattern += '\t';
                ++index;
            }
            else
            {
                pattern += source[index];
                if (source[index] == '\\' && index + 1 < source.size())
                {
                    pattern += source[++index];
                }
            }
        }
        const int flags = (m_program->extended ? REG_EXTENDED : 0) | (ignore_case ? REG_ICASE : 0);
        const int status = regcomp(&compiled->regex, pattern.c_str(), flags);
        if (status != 0)
        {
            char message[128];
            regerror(status, &compiled->regex, message, sizeof(message));
            return Fail(std::string("bad regex: ") + message);
        }
        compiled->valid = true;
        *result = std::move(compiled);
        return true;
    }

    // Text up to an unescaped delimiter; \delim becomes delim, other escapes stay.
    bool ReadDelimited(char delimiter, bool regex_context, std::string* text)
    {
        text->clear();
        bool in_set = false;
        while (m_at < m_script.size())
        {
            const char c = m_script[m_at];
            if (c == '\\' && m_at + 1 < m_script.size())
            {
                const char next = m_script[m_at + 1];
                if (next == delimiter && delimiter != '\n')
                {
                    if (regex_context && strchr(".*[]^$+?(){}|", delimiter) != nullptr)
                    {
                        *text += '\\';
                    }
                    *text += next;
                }
                else
                {
                    *text += c;
                    *text += next;
                }
                m_at += 2;
                continue;
            }
            if (regex_context && c == '[' && !in_set)
            {
                in_set = true;
                *text += c;
                ++m_at;
                if (m_at < m_script.size() && m_script[m_at] == '^')
                {
                    *text += '^';
                    ++m_at;
                }
                if (m_at < m_script.size() && m_script[m_at] == ']')
                {
                    *text += ']';
                    ++m_at;
                }
                continue;
            }
            if (regex_context && c == ']' && in_set)
            {
                in_set = false;
            }
            if (c == delimiter && !in_set)
            {
                ++m_at;
                return true;
            }
            *text += c;
            ++m_at;
        }
        return Fail("unterminated command");
    }

    bool ParseAddress(Address* address)
    {
        if (m_at >= m_script.size())
        {
            return true;
        }
        const char c = m_script[m_at];
        if (c >= '0' && c <= '9')
        {
            char* end = nullptr;
            address->number = strtol(m_script.c_str() + m_at, &end, 10);
            m_at = static_cast<size_t>(end - m_script.c_str());
            address->kind = AddressKind::Line;
            if (m_at < m_script.size() && m_script[m_at] == '~')
            {
                address->step = strtol(m_script.c_str() + m_at + 1, &end, 10);
                m_at = static_cast<size_t>(end - m_script.c_str());
                address->kind = AddressKind::Step;
            }
            return true;
        }
        if (c == '+' && m_at + 1 < m_script.size())
        {
            char* end = nullptr;
            address->number = strtol(m_script.c_str() + m_at + 1, &end, 10);
            m_at = static_cast<size_t>(end - m_script.c_str());
            address->kind = AddressKind::Plus;
            return true;
        }
        if (c == '$')
        {
            ++m_at;
            address->kind = AddressKind::Last;
            return true;
        }
        if (c == '/' || c == '\\')
        {
            char delimiter = '/';
            ++m_at;
            if (c == '\\')
            {
                if (m_at >= m_script.size())
                {
                    return Fail("unterminated address regex");
                }
                delimiter = m_script[m_at++];
            }
            std::string source;
            if (!ReadDelimited(delimiter, true, &source))
            {
                return false;
            }
            bool ignore_case = false;
            if (m_at < m_script.size() && m_script[m_at] == 'I')
            {
                ignore_case = true;
                ++m_at;
            }
            address->kind = AddressKind::Regex;
            return CompileRegex(source, ignore_case, &address->regex);
        }
        return true;
    }

    bool ReadLabel(std::string* label)
    {
        SkipSpace(false);
        label->clear();
        while (m_at < m_script.size() && m_script[m_at] != '\n' && m_script[m_at] != ';' &&
               m_script[m_at] != '}')
        {
            *label += m_script[m_at++];
        }
        while (!label->empty() && (label->back() == ' ' || label->back() == '\t'))
        {
            label->pop_back();
        }
        return true;
    }

    bool ReadText(std::string* text)
    {
        SkipSpace(false);
        if (m_at < m_script.size() && m_script[m_at] == '\\')
        {
            ++m_at;
            SkipSpace(false);
            if (m_at < m_script.size() && m_script[m_at] == '\n')
            {
                ++m_at;
            }
        }
        text->clear();
        while (m_at < m_script.size())
        {
            const char c = m_script[m_at];
            if (c == '\\' && m_at + 1 < m_script.size())
            {
                *text += m_script[m_at + 1];
                m_at += 2;
                continue;
            }
            if (c == '\n')
            {
                break;
            }
            *text += c;
            ++m_at;
        }
        *text += '\n';
        return true;
    }

    bool ParseReplacement(const std::string& raw, Command* command)
    {
        std::string literal;
        auto flush = [&]()
        {
            if (!literal.empty())
            {
                command->replacement.push_back({-1, literal});
                literal.clear();
            }
        };
        for (size_t index = 0; index < raw.size(); ++index)
        {
            const char c = raw[index];
            if (c == '&')
            {
                flush();
                command->replacement.push_back({0, ""});
            }
            else if (c == '\\' && index + 1 < raw.size())
            {
                const char next = raw[++index];
                if (next >= '0' && next <= '9')
                {
                    flush();
                    command->replacement.push_back({next - '0', ""});
                }
                else if (next == 'n')
                {
                    literal += '\n';
                }
                else if (next == 't')
                {
                    literal += '\t';
                }
                else
                {
                    literal += next;
                }
            }
            else
            {
                literal += c;
            }
        }
        flush();
        return true;
    }

    bool ParseCommand(Command* command, std::vector<size_t>* blocks)
    {
        switch (command->name)
        {
        case '{':
            blocks->push_back(m_program->commands.size());
            return true;
        case '}':
        {
            if (blocks->empty())
            {
                return Fail("unexpected }");
            }
            m_program->commands[blocks->back()].target =
                static_cast<long>(m_program->commands.size());
            blocks->pop_back();
            return EndOfCommand();
        }
        case 's':
        {
            if (m_at >= m_script.size())
            {
                return Fail("unterminated s command");
            }
            const char delimiter = m_script[m_at++];
            std::string pattern;
            std::string replacement;
            if (!ReadDelimited(delimiter, true, &pattern) ||
                !ReadDelimited(delimiter, false, &replacement))
            {
                return false;
            }
            while (m_at < m_script.size())
            {
                const char flag = m_script[m_at];
                if (flag == 'g')
                {
                    command->global = true;
                }
                else if (flag == 'p')
                {
                    command->print = true;
                }
                else if (flag == 'i' || flag == 'I')
                {
                    command->ignore_case = true;
                }
                else if (flag >= '1' && flag <= '9')
                {
                    char* end = nullptr;
                    command->occurrence = strtol(m_script.c_str() + m_at, &end, 10);
                    m_at = static_cast<size_t>(end - m_script.c_str()) - 1;
                }
                else
                {
                    break;
                }
                ++m_at;
            }
            if (!CompileRegex(pattern, command->ignore_case, &command->regex))
            {
                return false;
            }
            ParseReplacement(replacement, command);
            return EndOfCommand();
        }
        case 'y':
        {
            if (m_at >= m_script.size())
            {
                return Fail("unterminated y command");
            }
            const char delimiter = m_script[m_at++];
            std::string from;
            std::string to;
            if (!ReadDelimited(delimiter, false, &from) || !ReadDelimited(delimiter, false, &to))
            {
                return false;
            }
            auto unescape = [](const std::string& text)
            {
                std::string result;
                for (size_t index = 0; index < text.size(); ++index)
                {
                    if (text[index] == '\\' && index + 1 < text.size())
                    {
                        ++index;
                        result += text[index] == 'n'   ? '\n'
                                  : text[index] == 't' ? '\t'
                                                       : text[index];
                    }
                    else
                    {
                        result += text[index];
                    }
                }
                return result;
            };
            command->from = unescape(from);
            command->to = unescape(to);
            if (command->from.size() != command->to.size())
            {
                return Fail("strings for `y' command are different lengths");
            }
            return EndOfCommand();
        }
        case 'a':
        case 'i':
        case 'c':
            return ReadText(&command->text);
        case ':':
            return ReadLabel(&command->label);
        case 'b':
        case 't':
        case 'T':
            ReadLabel(&command->label);
            return true;
        case 'q':
        case 'Q':
            SkipSpace(false);
            if (m_at < m_script.size() && m_script[m_at] >= '0' && m_script[m_at] <= '9')
            {
                char* end = nullptr;
                command->exit_code = strtol(m_script.c_str() + m_at, &end, 10);
                m_at = static_cast<size_t>(end - m_script.c_str());
            }
            return EndOfCommand();
        case 'p':
        case 'P':
        case 'd':
        case 'D':
        case 'n':
        case 'N':
        case 'g':
        case 'G':
        case 'h':
        case 'H':
        case 'x':
        case '=':
            return EndOfCommand();
        default:
            return Fail(std::string("unknown command: `") + command->name + "'");
        }
    }

    bool EndOfCommand()
    {
        SkipSpace(false);
        if (m_at < m_script.size() && m_script[m_at] != '\n' && m_script[m_at] != ';' &&
            m_script[m_at] != '}')
        {
            return Fail("extra characters after command");
        }
        return true;
    }

    SedProgram* m_program;
    const std::string& m_script;
    std::string* m_error;
    size_t m_at = 0;
};

} // namespace

bool Sed::Compile(const std::string& script, bool extended, std::string* error)
{
    m_program->extended = extended;
    Parser parser(m_program.get(), script, error);
    return parser.Parse();
}

namespace
{

bool Search(SedProgram* program, const std::shared_ptr<CompiledRegex>& regex, const char* text,
            size_t length, size_t from, regmatch_t* groups, size_t group_count, bool not_bol)
{
    std::shared_ptr<CompiledRegex> use = regex != nullptr ? regex : program->last_regex;
    if (use == nullptr)
    {
        return false;
    }
    program->last_regex = use;
    groups[0].rm_so = static_cast<regoff_t>(from);
    groups[0].rm_eo = static_cast<regoff_t>(length);
    return regexec(&use->regex, text, group_count, groups,
                   REG_STARTEND | (not_bol ? REG_NOTBOL : 0)) == 0;
}

bool MatchOne(SedProgram* program, const Address& address, long line, bool last,
              const std::string& space)
{
    switch (address.kind)
    {
    case AddressKind::Line:
        return line == address.number;
    case AddressKind::Step:
        return address.step <= 0
                   ? line == address.number
                   : line >= address.number && (line - address.number) % address.step == 0;
    case AddressKind::Last:
        return last;
    case AddressKind::Regex:
    {
        regmatch_t groups[1];
        return Search(program, address.regex, space.c_str(), space.size(), 0, groups, 1, false);
    }
    default:
        return false;
    }
}

bool Selected(SedProgram* program, Command* command, long line, bool last, const std::string& space)
{
    bool match;
    if (command->first.kind == AddressKind::None)
    {
        match = true;
    }
    else if (command->second.kind == AddressKind::None)
    {
        match = MatchOne(program, command->first, line, last, space);
    }
    else if (!command->active)
    {
        match = MatchOne(program, command->first, line, last, space);
        if (match)
        {
            const Address& end = command->second;
            if (end.kind == AddressKind::Line)
            {
                command->range_end = end.number;
                command->active = end.number > line;
            }
            else if (end.kind == AddressKind::Plus)
            {
                command->range_end = line + end.number;
                command->active = end.number > 0;
            }
            else
            {
                command->active = !(end.kind == AddressKind::Last && last);
            }
        }
    }
    else
    {
        match = true;
        const Address& end = command->second;
        if (end.kind == AddressKind::Line || end.kind == AddressKind::Plus)
        {
            if (line >= command->range_end)
            {
                command->active = false;
            }
        }
        else if (MatchOne(program, end, line, last, space))
        {
            command->active = false;
        }
    }
    return match != command->negate;
}

bool Substitute(SedProgram* program, const Command& command, std::string* space)
{
    const char* text = space->c_str();
    const size_t length = space->size();
    std::string result;
    size_t position = 0;
    size_t copied = 0;
    long count = 0;
    bool changed = false;
    regmatch_t groups[10];
    while (position <= length &&
           Search(program, command.regex, text, length, position, groups, 10, position > 0))
    {
        const size_t start = static_cast<size_t>(groups[0].rm_so);
        const size_t end = static_cast<size_t>(groups[0].rm_eo);
        ++count;
        if (count >= command.occurrence)
        {
            result.append(text + copied, start - copied);
            for (const Replacement& part : command.replacement)
            {
                if (part.group < 0)
                {
                    result += part.text;
                }
                else if (groups[part.group].rm_so >= 0)
                {
                    result.append(
                        text + groups[part.group].rm_so,
                        static_cast<size_t>(groups[part.group].rm_eo - groups[part.group].rm_so));
                }
            }
            copied = end;
            changed = true;
            if (!command.global)
            {
                break;
            }
        }
        if (end == start)
        {
            if (end < length && count >= command.occurrence)
            {
                result += text[end];
                copied = end + 1;
            }
            position = end + 1;
        }
        else
        {
            position = end;
        }
    }
    if (!changed)
    {
        return false;
    }
    if (copied < length)
    {
        result.append(text + copied, length - copied);
    }
    *space = result;
    return true;
}

} // namespace

bool Sed::Run(const std::string& input, bool quiet, std::string* output, std::string* error)
{
    SedProgram* program = m_program.get();
    std::vector<std::string> lines;
    size_t from = 0;
    while (from < input.size())
    {
        const size_t newline = input.find('\n', from);
        if (newline == std::string::npos)
        {
            lines.push_back(input.substr(from));
            break;
        }
        lines.push_back(input.substr(from, newline - from));
        from = newline + 1;
    }
    const bool missing_newline = !input.empty() && input.back() != '\n';
    for (Command& command : program->commands)
    {
        command.active = false;
    }
    std::string hold;
    std::string pending;
    size_t next = 0;
    bool restart_without_read = false;
    std::string space;
    while ((next < lines.size() || restart_without_read) && !program->quit)
    {
        if (!restart_without_read)
        {
            space = lines[next++];
            ++program->line_number;
        }
        restart_without_read = false;
        bool substituted = false;
        bool autoprint = !quiet;
        bool delete_cycle = false;
        size_t pc = 0;
        auto last = [&]() { return next >= lines.size(); };
        while (pc < program->commands.size())
        {
            Command& command = program->commands[pc];
            if (command.name == ':' || command.name == '}')
            {
                ++pc;
                continue;
            }
            if (!Selected(program, &command, program->line_number, last(), space))
            {
                pc = command.name == '{' ? static_cast<size_t>(command.target) + 1 : pc + 1;
                continue;
            }
            ++pc;
            switch (command.name)
            {
            case 's':
                if (Substitute(program, command, &space))
                {
                    substituted = true;
                    if (command.print)
                    {
                        *output += space + "\n";
                    }
                }
                break;
            case 'y':
                for (char& c : space)
                {
                    const size_t index = command.from.find(c);
                    if (index != std::string::npos)
                    {
                        c = command.to[index];
                    }
                }
                break;
            case 'p':
                *output += space + "\n";
                break;
            case 'P':
                *output += space.substr(0, space.find('\n')) + "\n";
                break;
            case 'd':
                autoprint = false;
                delete_cycle = true;
                pc = program->commands.size();
                break;
            case 'D':
            {
                const size_t newline = space.find('\n');
                autoprint = false;
                pc = program->commands.size();
                if (newline == std::string::npos)
                {
                    delete_cycle = true;
                }
                else
                {
                    space.erase(0, newline + 1);
                    restart_without_read = true;
                }
                break;
            }
            case 'n':
                if (last())
                {
                    program->quit = true;
                    pc = program->commands.size();
                    break;
                }
                if (!quiet)
                {
                    *output += space + "\n";
                }
                *output += pending;
                pending.clear();
                space = lines[next++];
                ++program->line_number;
                break;
            case 'N':
                if (last())
                {
                    program->quit = true;
                    pc = program->commands.size();
                    break;
                }
                space += "\n" + lines[next++];
                ++program->line_number;
                break;
            case 'g':
                space = hold;
                break;
            case 'G':
                space += "\n" + hold;
                break;
            case 'h':
                hold = space;
                break;
            case 'H':
                hold += "\n" + space;
                break;
            case 'x':
                space.swap(hold);
                break;
            case '=':
                *output += std::to_string(program->line_number) + "\n";
                break;
            case 'a':
                pending += command.text;
                break;
            case 'i':
                *output += command.text;
                break;
            case 'c':
                if (command.second.kind == AddressKind::None || !command.active)
                {
                    *output += command.text;
                }
                autoprint = false;
                delete_cycle = true;
                pc = program->commands.size();
                break;
            case 'q':
                program->quit = true;
                pc = program->commands.size();
                break;
            case 'Q':
                program->quit = true;
                autoprint = false;
                pc = program->commands.size();
                break;
            case 'b':
                pc = command.label.empty() ? program->commands.size()
                                           : static_cast<size_t>(command.target);
                break;
            case 't':
            case 'T':
                if (substituted == (command.name == 't'))
                {
                    pc = command.label.empty() ? program->commands.size()
                                               : static_cast<size_t>(command.target);
                }
                if (command.name == 't')
                {
                    substituted = false;
                }
                break;
            default:
                break;
            }
        }
        if (autoprint && !delete_cycle)
        {
            *output += space + "\n";
        }
        *output += pending;
        pending.clear();
    }
    if (program->quit)
    {
        // q prints the rest of the input unchanged only for the current file; nothing to add.
    }
    if (missing_newline && !output->empty() && output->back() == '\n' && next >= lines.size())
    {
        output->pop_back();
    }
    (void)error;
    return true;
}

} // namespace FeatherOS::User::Tools
