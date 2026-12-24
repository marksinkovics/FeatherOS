#include "user/sh/interpreter.h"
#include "user/sh/test_command.h"

#include <algorithm>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

namespace FeatherOS::User::Sh
{

namespace
{

// Appends the character the escape at text[*index] (after the backslash) stands for. Returns
// false for \c, which ends the output.
bool AppendEscape(const std::string& text, size_t* index, std::string* output)
{
    const char c = text[*index];
    switch (c)
    {
    case 'n':
        *output += '\n';
        return true;
    case 't':
        *output += '\t';
        return true;
    case 'r':
        *output += '\r';
        return true;
    case 'a':
        *output += '\a';
        return true;
    case 'b':
        *output += '\b';
        return true;
    case 'f':
        *output += '\f';
        return true;
    case 'v':
        *output += '\v';
        return true;
    case 'e':
        *output += '\x1b';
        return true;
    case 'c':
        return false;
    case '\\':
        *output += '\\';
        return true;
    case '0':
    case '1':
    case '2':
    case '3':
    case '4':
    case '5':
    case '6':
    case '7':
    {
        int value = 0;
        size_t digits = 0;
        const size_t start = c == '0' ? *index + 1 : *index;
        size_t at = start;
        while (at < text.size() && digits < 3 && text[at] >= '0' && text[at] <= '7')
        {
            value = value * 8 + (text[at] - '0');
            ++at;
            ++digits;
        }
        *output += static_cast<char>(value);
        *index = at - 1;
        return true;
    }
    case 'x':
    {
        size_t at = *index + 1;
        int value = 0;
        size_t digits = 0;
        while (at < text.size() && digits < 2 && isxdigit(static_cast<unsigned char>(text[at])))
        {
            value = value * 16 + (isdigit(static_cast<unsigned char>(text[at])) != 0
                                      ? text[at] - '0'
                                      : (tolower(text[at]) - 'a' + 10));
            ++at;
            ++digits;
        }
        if (digits == 0)
        {
            *output += "\\x";
            return true;
        }
        *output += static_cast<char>(value);
        *index = at - 1;
        return true;
    }
    default:
        *output += '\\';
        *output += c;
        return true;
    }
}

std::string ProcessEscapes(const std::string& text, bool* stopped)
{
    std::string output;
    for (size_t index = 0; index < text.size(); ++index)
    {
        if (text[index] == '\\' && index + 1 < text.size())
        {
            ++index;
            if (!AppendEscape(text, &index, &output))
            {
                *stopped = true;
                return output;
            }
        }
        else
        {
            output += text[index];
        }
    }
    return output;
}

bool ReadFile(const std::string& path, std::string* text)
{
    const int file = open(path.c_str(), O_RDONLY);
    if (file < 0)
    {
        return false;
    }
    char buffer[2048];
    for (;;)
    {
        const ssize_t count = read(file, buffer, sizeof(buffer));
        if (count < 0 && errno == EINTR)
        {
            continue;
        }
        if (count <= 0)
        {
            break;
        }
        text->append(buffer, static_cast<size_t>(count));
    }
    close(file);
    return true;
}

bool IsIdentifier(const std::string& text)
{
    if (text.empty() || (isalpha(static_cast<unsigned char>(text[0])) == 0 && text[0] != '_'))
    {
        return false;
    }
    for (const char c : text)
    {
        if (isalnum(static_cast<unsigned char>(c)) == 0 && c != '_')
        {
            return false;
        }
    }
    return true;
}

} // namespace

std::string FormatPrintf(const std::vector<std::string>& words, size_t first)
{
    std::string output;
    if (first >= words.size())
    {
        return output;
    }
    const std::string& format = words[first];
    size_t next = first + 1;
    bool stopped = false;
    for (;;)
    {
        const size_t pass_start = next;
        for (size_t index = 0; index < format.size() && !stopped; ++index)
        {
            const char c = format[index];
            if (c == '\\' && index + 1 < format.size())
            {
                ++index;
                if (!AppendEscape(format, &index, &output))
                {
                    stopped = true;
                }
                continue;
            }
            if (c != '%')
            {
                output += c;
                continue;
            }
            if (index + 1 < format.size() && format[index + 1] == '%')
            {
                output += '%';
                ++index;
                continue;
            }
            size_t at = index + 1;
            std::string spec = "%";
            while (at < format.size() && strchr("-+ #0", format[at]) != nullptr)
            {
                spec += format[at++];
            }
            while (at < format.size() && isdigit(static_cast<unsigned char>(format[at])) != 0)
            {
                spec += format[at++];
            }
            if (at < format.size() && format[at] == '.')
            {
                spec += format[at++];
                while (at < format.size() && isdigit(static_cast<unsigned char>(format[at])) != 0)
                {
                    spec += format[at++];
                }
            }
            if (at >= format.size())
            {
                output += format.substr(index);
                break;
            }
            const char conversion = format[at];
            index = at;
            const std::string argument = next < words.size() ? words[next] : std::string();
            ++next;
            char buffer[512];
            if (conversion == 's' || conversion == 'b')
            {
                std::string text = argument;
                if (conversion == 'b')
                {
                    bool ignored = false;
                    text = ProcessEscapes(argument, &ignored);
                }
                snprintf(buffer, sizeof(buffer), (spec + "s").c_str(), text.c_str());
                output += buffer;
            }
            else if (conversion == 'c')
            {
                output += argument.substr(0, 1);
            }
            else if (conversion == 'd' || conversion == 'i')
            {
                snprintf(buffer, sizeof(buffer), (spec + "lld").c_str(),
                         strtoll(argument.c_str(), nullptr, 0));
                output += buffer;
            }
            else if (strchr("uoxX", conversion) != nullptr)
            {
                snprintf(buffer, sizeof(buffer), (spec + "ll" + conversion).c_str(),
                         strtoull(argument.c_str(), nullptr, 0));
                output += buffer;
            }
            else
            {
                output += spec + conversion;
                --next;
            }
        }
        if (stopped || next >= words.size() || next == pass_start)
        {
            return output;
        }
    }
}

int Shell::BuiltinEcho(const std::vector<std::string>& words, const Io& io)
{
    size_t index = 1;
    bool newline = true;
    bool escapes = false;
    for (; index < words.size(); ++index)
    {
        const std::string& word = words[index];
        if (word.size() < 2 || word[0] != '-' ||
            word.find_first_not_of("neE", 1) != std::string::npos)
        {
            break;
        }
        for (size_t at = 1; at < word.size(); ++at)
        {
            newline = word[at] == 'n' ? false : newline;
            escapes = word[at] == 'e' ? true : (word[at] == 'E' ? false : escapes);
        }
    }
    std::string output;
    bool stopped = false;
    for (; index < words.size() && !stopped; ++index)
    {
        output += escapes ? ProcessEscapes(words[index], &stopped) : words[index];
        if (index + 1 < words.size() && !stopped)
        {
            output += ' ';
        }
    }
    if (newline && !stopped)
    {
        output += '\n';
    }
    Write(io.out, output);
    return 0;
}

int Shell::BuiltinPrintf(const std::vector<std::string>& words, const Io& io)
{
    if (words.size() < 2)
    {
        Error(io, "printf: usage: printf format [arguments]");
        return 2;
    }
    Write(io.out, FormatPrintf(words, 1));
    return 0;
}

int Shell::BuiltinGetopts(const std::vector<std::string>& words, const Io& io)
{
    if (words.size() < 3)
    {
        Error(io, "getopts: usage: getopts optstring name [arg...]");
        return 2;
    }
    const std::string& spec = words[1];
    const bool silent = !spec.empty() && spec[0] == ':';
    const std::vector<std::string> arguments =
        words.size() > 3 ? std::vector<std::string>(words.begin() + 3, words.end())
                         : state_.positional;
    const auto found = state_.variables.find("OPTIND");
    long index = found == state_.variables.end() ? 1 : ParseInteger(found->second.value);
    if (index < 1)
    {
        index = 1;
        state_.getopts_offset = 0;
    }
    auto finish = [&](const std::string& result, const std::string& value, long next)
    {
        SetVariable(words[2], result);
        SetVariable("OPTARG", value);
        SetVariable("OPTIND", std::to_string(next));
        return 0;
    };
    if (static_cast<size_t>(index) > arguments.size())
    {
        SetVariable(words[2], "?");
        return 1;
    }
    const std::string& current = arguments[static_cast<size_t>(index) - 1];
    if (state_.getopts_offset == 0)
    {
        if (current == "--")
        {
            SetVariable("OPTIND", std::to_string(index + 1));
            SetVariable(words[2], "?");
            return 1;
        }
        if (current.size() < 2 || current[0] != '-')
        {
            SetVariable(words[2], "?");
            return 1;
        }
        state_.getopts_offset = 1;
    }
    const char option = current[state_.getopts_offset++];
    const bool last = state_.getopts_offset >= current.size();
    long next = last ? index + 1 : index;
    if (last)
    {
        state_.getopts_offset = 0;
    }
    const size_t at = spec.find(option, silent ? 1 : 0);
    if (option == ':' || at == std::string::npos)
    {
        if (!silent)
        {
            Error(io, std::string("illegal option -- ") + option);
        }
        return finish("?", silent ? std::string(1, option) : "", next);
    }
    if (at + 1 < spec.size() && spec[at + 1] == ':')
    {
        std::string value;
        if (!last)
        {
            value = current.substr(state_.getopts_offset);
            next = index + 1;
        }
        else if (static_cast<size_t>(next) <= arguments.size())
        {
            value = arguments[static_cast<size_t>(next) - 1];
            ++next;
        }
        else
        {
            state_.getopts_offset = 0;
            if (!silent)
            {
                Error(io, std::string("option requires an argument -- ") + option);
            }
            return finish(silent ? ":" : "?", silent ? std::string(1, option) : "", next);
        }
        state_.getopts_offset = 0;
        return finish(std::string(1, option), value, next);
    }
    return finish(std::string(1, option), "", next);
}

int Shell::BuiltinUmask(const std::vector<std::string>& words, const Io& io)
{
    size_t index = 1;
    if (index < words.size() && words[index] == "-S")
    {
        ++index;
    }
    if (index >= words.size())
    {
        const mode_t current = umask(0);
        umask(current);
        char text[16];
        snprintf(text, sizeof(text), "%04o\n", static_cast<unsigned>(current));
        Write(io.out, text);
        return 0;
    }
    char* end = nullptr;
    const unsigned long value = strtoul(words[index].c_str(), &end, 8);
    if (*end != '\0' || words[index].empty() || value > 0777)
    {
        Error(io, "umask: " + words[index] + ": invalid mode");
        return 1;
    }
    umask(static_cast<mode_t>(value));
    return 0;
}

int Shell::BuiltinRead(const std::vector<std::string>& words, const Io& io)
{
    bool raw = false;
    size_t index = 1;
    for (; index < words.size() && words[index].size() > 1 && words[index][0] == '-'; ++index)
    {
        raw = raw || words[index].find('r') != std::string::npos;
    }
    std::vector<std::string> names(words.begin() + static_cast<long>(index), words.end());
    if (names.empty())
    {
        names.push_back("REPLY");
    }
    std::string line;
    bool end_of_file = false;
    bool any = false;
    for (;;)
    {
        char c = 0;
        ssize_t count = read(io.in, &c, 1);
        if (count < 0 && errno == EINTR)
        {
            continue;
        }
        if (count <= 0)
        {
            end_of_file = true;
            break;
        }
        any = true;
        if (c == '\n')
        {
            break;
        }
        if (c == '\\' && !raw)
        {
            count = read(io.in, &c, 1);
            if (count <= 0)
            {
                end_of_file = true;
                break;
            }
            if (c != '\n')
            {
                line += c;
            }
            continue;
        }
        line += c;
    }
    std::string ifs;
    if (!Get("IFS", &ifs))
    {
        ifs = " \t\n";
    }
    size_t at = 0;
    for (size_t name = 0; name < names.size(); ++name)
    {
        while (at < line.size() && ifs.find(line[at]) != std::string::npos)
        {
            ++at;
        }
        size_t end = at;
        if (name + 1 == names.size())
        {
            end = line.size();
            while (end > at && ifs.find(line[end - 1]) != std::string::npos)
            {
                --end;
            }
        }
        else
        {
            while (end < line.size() && ifs.find(line[end]) == std::string::npos)
            {
                ++end;
            }
        }
        SetVariable(names[name], line.substr(at, end - at));
        at = end;
    }
    return end_of_file && !any ? 1 : 0;
}

int Shell::BuiltinCd(const std::vector<std::string>& words, const Io& io)
{
    std::string target;
    if (words.size() > 1)
    {
        target = words[1];
    }
    else if (!Get("HOME", &target) || target.empty())
    {
        Error(io, "cd: HOME is not set");
        return 1;
    }
    if (target == "-")
    {
        if (!Get("OLDPWD", &target))
        {
            Error(io, "cd: OLDPWD is not set");
            return 1;
        }
        Write(io.out, target + "\n");
    }
    char before[1024];
    const bool have_before = getcwd(before, sizeof(before)) != nullptr;
    if (chdir(target.c_str()) != 0)
    {
        Error(io, "cd: " + target + ": " + strerror(errno));
        return 1;
    }
    if (have_before)
    {
        SetVariable("OLDPWD", before);
    }
    char after[1024];
    if (getcwd(after, sizeof(after)) != nullptr)
    {
        SetVariable("PWD", after);
    }
    return 0;
}

int Shell::BuiltinSet(const std::vector<std::string>& words, const Io& io)
{
    if (words.size() == 1)
    {
        for (const auto& entry : state_.variables)
        {
            Write(io.out, entry.first + "=" + entry.second.value + "\n");
        }
        return 0;
    }
    size_t index = 1;
    for (; index < words.size(); ++index)
    {
        const std::string& word = words[index];
        if (word == "--")
        {
            ++index;
            break;
        }
        if (word.size() < 2 || (word[0] != '-' && word[0] != '+'))
        {
            break;
        }
        const bool on = word[0] == '-';
        for (size_t at = 1; at < word.size(); ++at)
        {
            switch (word[at])
            {
            case 'e':
                state_.options.errexit = on;
                break;
            case 'u':
                state_.options.nounset = on;
                break;
            case 'f':
                state_.options.noglob = on;
                break;
            case 'x':
                state_.options.trace = on;
                break;
            default:
                Error(io, std::string("set: unsupported option -") + word[at]);
                return 2;
            }
        }
    }
    if (index < words.size() || (index > 1 && words[index - 1] == "--"))
    {
        state_.positional.assign(words.begin() + static_cast<long>(index), words.end());
    }
    return 0;
}

int Shell::BuiltinExport(const std::vector<std::string>& words, const Io& io, bool export_it)
{
    if (words.size() == 1)
    {
        for (const auto& entry : state_.variables)
        {
            if (entry.second.exported || !export_it)
            {
                Write(io.out, std::string(export_it ? "export " : "readonly ") + entry.first +
                                  "=\"" + entry.second.value + "\"\n");
            }
        }
        return 0;
    }
    for (size_t index = 1; index < words.size(); ++index)
    {
        const size_t equals = words[index].find('=');
        const std::string name = words[index].substr(0, equals);
        if (!IsIdentifier(name))
        {
            Error(io, words[0] + ": " + words[index] + ": not a valid identifier");
            return 1;
        }
        if (equals != std::string::npos)
        {
            SetVariable(name, words[index].substr(equals + 1));
        }
        if (export_it)
        {
            state_.variables[name].exported = true;
        }
    }
    return 0;
}

int Shell::BuiltinCommand(const std::vector<std::string>& words, const Io& io)
{
    if (words.size() >= 3 && (words[1] == "-v" || words[1] == "-V"))
    {
        const std::string& name = words[2];
        std::string where;
        if (state_.functions.count(name) != 0 || IsBuiltin(name))
        {
            where = name;
        }
        else
        {
            where = FindProgram(name);
            if (!where.empty() && name.find('/') == std::string::npos)
            {
                struct stat found;
                if (stat(where.c_str(), &found) != 0)
                {
                    where.clear();
                }
            }
        }
        if (where.empty())
        {
            return 1;
        }
        Write(io.out, where + "\n");
        return 0;
    }
    if (words.size() < 2)
    {
        return 0;
    }
    return RunWords(std::vector<std::string>(words.begin() + 1, words.end()), {}, io, nullptr,
                    nullptr, false);
}

int Shell::BuiltinTrap(const std::vector<std::string>& words)
{
    if (words.size() >= 3)
    {
        for (size_t index = 2; index < words.size(); ++index)
        {
            if (words[index] == "EXIT" || words[index] == "0")
            {
                exit_trap_ = words[1] == "-" ? "" : words[1];
            }
        }
    }
    return 0;
}

int Shell::BuiltinWait(const std::vector<std::string>& words)
{
    int status = 0;
    if (words.size() == 1)
    {
        for (const pid_t pid : background_)
        {
            WaitFor(pid);
        }
        background_.clear();
        return 0;
    }
    for (size_t index = 1; index < words.size(); ++index)
    {
        const pid_t pid = static_cast<pid_t>(ParseInteger(words[index]));
        const auto found = std::find(background_.begin(), background_.end(), pid);
        if (found == background_.end())
        {
            status = 127;
            continue;
        }
        background_.erase(found);
        status = WaitFor(pid);
    }
    return status;
}

int Shell::BuiltinSource(const std::vector<std::string>& words, const Io& io)
{
    if (words.size() < 2)
    {
        Error(io, ".: filename argument required");
        return 2;
    }
    std::string path = words[1];
    if (path.find('/') == std::string::npos && access(path.c_str(), F_OK) != 0)
    {
        const std::string found = FindProgram(path);
        path = found.empty() ? path : found;
    }
    std::string text;
    if (!ReadFile(path, &text))
    {
        Error(io, ".: " + words[1] + ": " + strerror(errno));
        return 1;
    }
    const std::vector<std::string> saved = state_.positional;
    if (words.size() > 2)
    {
        state_.positional.assign(words.begin() + 2, words.end());
    }
    const int status = Run(text, io);
    if (words.size() > 2)
    {
        state_.positional = saved;
    }
    return status;
}

bool Shell::IsBuiltin(const std::string& name)
{
    static const char* const Names[] = {
        ":",       "true", "false",  "echo",    "printf",   "test",   "[",        "cd",
        "pwd",     "exit", "return", "break",   "continue", "export", "readonly", "local",
        "unset",   "set",  "shift",  "read",    "eval",     ".",      "source",   "exec",
        "command", "trap", "wait",   "getopts", "umask"};
    for (const char* known : Names)
    {
        if (name == known)
        {
            return true;
        }
    }
    return false;
}

bool Shell::RunBuiltin(const std::vector<std::string>& words, const Io& io, int* status)
{
    const std::string& name = words[0];
    if (!IsBuiltin(name))
    {
        return false;
    }
    if (name == ":" || name == "true")
    {
        *status = 0;
    }
    else if (name == "false")
    {
        *status = 1;
    }
    else if (name == "echo")
    {
        *status = BuiltinEcho(words, io);
    }
    else if (name == "printf")
    {
        *status = BuiltinPrintf(words, io);
    }
    else if (name == "test" || name == "[")
    {
        std::vector<std::string> arguments(words.begin() + 1, words.end());
        if (name == "[")
        {
            if (arguments.empty() || arguments.back() != "]")
            {
                Error(io, "[: missing ']'");
                *status = 2;
                return true;
            }
            arguments.pop_back();
        }
        std::string error;
        *status = EvaluateTest(arguments, &error);
        if (*status == 2)
        {
            Error(io, name + ": " + error);
        }
    }
    else if (name == "cd")
    {
        *status = BuiltinCd(words, io);
    }
    else if (name == "pwd")
    {
        char directory[1024];
        if (getcwd(directory, sizeof(directory)) == nullptr)
        {
            *status = 1;
        }
        else
        {
            Write(io.out, std::string(directory) + "\n");
            *status = 0;
        }
    }
    else if (name == "exit")
    {
        *status = words.size() > 1 ? ParseInteger(words[1]) & 255 : state_.last_status;
        state_.last_status = *status;
        exit_ = true;
    }
    else if (name == "return")
    {
        *status = words.size() > 1 ? ParseInteger(words[1]) & 255 : state_.last_status;
        return_ = true;
    }
    else if (name == "break" || name == "continue")
    {
        const int levels = words.size() > 1 ? std::max(1, ParseInteger(words[1])) : 1;
        (name == "break" ? break_ : continue_) = levels;
        *status = 0;
    }
    else if (name == "export" || name == "readonly")
    {
        *status = BuiltinExport(words, io, name == "export");
    }
    else if (name == "local")
    {
        *status = 0;
        for (size_t index = 1; index < words.size(); ++index)
        {
            const size_t equals = words[index].find('=');
            const std::string variable = words[index].substr(0, equals);
            if (!local_frames_.empty())
            {
                Remember(variable, &local_frames_.back());
            }
            if (equals != std::string::npos)
            {
                SetVariable(variable, words[index].substr(equals + 1));
            }
            else if (!local_frames_.empty())
            {
                state_.variables.erase(variable);
            }
        }
    }
    else if (name == "unset")
    {
        const bool functions = words.size() > 1 && words[1] == "-f";
        for (size_t index = functions || (words.size() > 1 && words[1] == "-v") ? 2 : 1;
             index < words.size(); ++index)
        {
            if (functions)
            {
                state_.functions.erase(words[index]);
            }
            else
            {
                state_.variables.erase(words[index]);
            }
        }
        *status = 0;
    }
    else if (name == "set")
    {
        *status = BuiltinSet(words, io);
    }
    else if (name == "shift")
    {
        const size_t count = words.size() > 1 ? static_cast<size_t>(ParseInteger(words[1])) : 1;
        if (count > state_.positional.size())
        {
            Error(io, "shift: shift count out of range");
            *status = 1;
        }
        else
        {
            state_.positional.erase(state_.positional.begin(),
                                    state_.positional.begin() + static_cast<long>(count));
            *status = 0;
        }
    }
    else if (name == "read")
    {
        *status = BuiltinRead(words, io);
    }
    else if (name == "getopts")
    {
        *status = BuiltinGetopts(words, io);
    }
    else if (name == "umask")
    {
        *status = BuiltinUmask(words, io);
    }
    else if (name == "eval")
    {
        std::string text;
        for (size_t index = 1; index < words.size(); ++index)
        {
            text += (index > 1 ? " " : "") + words[index];
        }
        *status = text.empty() ? 0 : Run(text, io);
    }
    else if (name == "." || name == "source")
    {
        *status = BuiltinSource(words, io);
    }
    else if (name == "exec")
    {
        *status = words.size() > 1
                      ? RunWords(std::vector<std::string>(words.begin() + 1, words.end()), {}, io,
                                 nullptr, nullptr, false)
                      : 0;
        exit_ = words.size() > 1;
    }
    else if (name == "command")
    {
        *status = BuiltinCommand(words, io);
    }
    else if (name == "trap")
    {
        *status = BuiltinTrap(words);
    }
    else
    {
        *status = BuiltinWait(words);
    }
    return true;
}

} // namespace FeatherOS::User::Sh
