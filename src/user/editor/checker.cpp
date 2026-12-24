#include "checker.h"

#include "diagnostics.h"

#include <stddef.h>

namespace FeatherOS::Editor
{

namespace
{

class JsonScanner
{
public:
    explicit JsonScanner(std::string_view text) : m_text(text) {}

    bool Done() const
    {
        return m_at >= m_text.size();
    }

    void Blanks()
    {
        while (m_at < m_text.size() && (m_text[m_at] == ' ' || m_text[m_at] == '\n' ||
                                        m_text[m_at] == '\t' || m_text[m_at] == '\r'))
        {
            ++m_at;
        }
    }

    char Peek()
    {
        Blanks();
        return m_at < m_text.size() ? m_text[m_at] : '\0';
    }

    bool Eat(char expected)
    {
        if (Peek() != expected)
        {
            return false;
        }
        ++m_at;
        return true;
    }

    bool String(std::string* out)
    {
        if (!Eat('"'))
        {
            return false;
        }
        out->clear();
        while (m_at < m_text.size() && m_text[m_at] != '"')
        {
            char byte = m_text[m_at++];
            if (byte == '\\' && m_at < m_text.size())
            {
                byte = m_text[m_at++];
                switch (byte)
                {
                case 'n':
                    byte = '\n';
                    break;
                case 't':
                    byte = '\t';
                    break;
                case 'u':
                    // Only the ASCII range is kept; compiler flags need no more.
                    if (m_at + 4 <= m_text.size())
                    {
                        unsigned value = 0;
                        for (size_t digit = 0; digit < 4; ++digit)
                        {
                            const char hex = m_text[m_at + digit];
                            value =
                                value * 16 + static_cast<unsigned>(hex <= '9'   ? hex - '0'
                                                                   : hex >= 'a' ? hex - 'a' + 10
                                                                                : hex - 'A' + 10);
                        }
                        m_at += 4;
                        byte = value < 128 ? static_cast<char>(value) : '?';
                    }
                    break;
                default:
                    break;
                }
            }
            out->push_back(byte);
        }
        if (m_at >= m_text.size())
        {
            return false;
        }
        ++m_at;
        return true;
    }

    // Skips one value of any kind.
    bool Skip(int depth = 0)
    {
        const char first = Peek();
        if (depth > 16 || first == '\0')
        {
            return false;
        }
        if (first == '"')
        {
            std::string ignored;
            return String(&ignored);
        }
        if (first == '[' || first == '{')
        {
            const char close = first == '[' ? ']' : '}';
            ++m_at;
            if (Eat(close))
            {
                return true;
            }
            do
            {
                std::string key;
                if (first == '{' && (!String(&key) || !Eat(':')))
                {
                    return false;
                }
                if (!Skip(depth + 1))
                {
                    return false;
                }
            } while (Eat(','));
            return Eat(close);
        }
        while (m_at < m_text.size() && m_text[m_at] != ',' && m_text[m_at] != ']' &&
               m_text[m_at] != '}' && m_text[m_at] != ' ' && m_text[m_at] != '\n')
        {
            ++m_at;
        }
        return true;
    }

private:
    std::string_view m_text;
    size_t m_at = 0;
};

bool ReadEntry(JsonScanner& scan, CompileEntry* entry)
{
    std::string command;
    if (!scan.Eat('{'))
    {
        return false;
    }
    if (scan.Eat('}'))
    {
        return true;
    }
    do
    {
        std::string key;
        if (!scan.String(&key) || !scan.Eat(':'))
        {
            return false;
        }
        if (key == "file" && scan.Peek() == '"')
        {
            scan.String(&entry->file);
        }
        else if (key == "directory" && scan.Peek() == '"')
        {
            scan.String(&entry->directory);
        }
        else if (key == "command" && scan.Peek() == '"')
        {
            scan.String(&command);
        }
        else if (key == "arguments" && scan.Peek() == '[')
        {
            scan.Eat('[');
            entry->arguments.clear();
            if (!scan.Eat(']'))
            {
                do
                {
                    std::string word;
                    if (!scan.String(&word))
                    {
                        return false;
                    }
                    entry->arguments.push_back(std::move(word));
                } while (scan.Eat(','));
                if (!scan.Eat(']'))
                {
                    return false;
                }
            }
        }
        else if (!scan.Skip())
        {
            return false;
        }
    } while (scan.Eat(','));
    if (!scan.Eat('}'))
    {
        return false;
    }
    if (entry->arguments.empty() && !command.empty())
    {
        entry->arguments = SplitCommand(command);
    }
    return true;
}

bool HasSuffix(const std::string& text, std::string_view suffix)
{
    return text.size() >= suffix.size() &&
           text.compare(text.size() - suffix.size(), suffix.size(), suffix) == 0;
}

bool IsHeader(const std::string& path)
{
    return HasSuffix(path, ".h") || HasSuffix(path, ".hpp") || HasSuffix(path, ".hh") ||
           HasSuffix(path, ".hxx");
}

std::vector<std::string> SyntaxOnly(const std::vector<std::string>& arguments)
{
    std::vector<std::string> result;
    for (size_t index = 0; index < arguments.size(); ++index)
    {
        const std::string& word = arguments[index];
        if (index > 0 && (word == "-c" || word == "-MD" || word == "-MMD" || word == "-MG" ||
                          word == "-MP" || word == "-fsyntax-only"))
        {
            continue;
        }
        if (index > 0 && (word == "-o" || word == "-MF" || word == "-MT" || word == "-MQ"))
        {
            ++index;
            continue;
        }
        result.push_back(word);
        if (index == 0)
        {
            result.push_back("-fsyntax-only");
        }
    }
    return result;
}

} // namespace

std::vector<std::string> SplitCommand(std::string_view command)
{
    std::vector<std::string> words;
    std::string word;
    bool open = false;
    char quote = '\0';
    for (size_t at = 0; at < command.size(); ++at)
    {
        const char byte = command[at];
        if (quote != '\0')
        {
            if (byte == quote)
            {
                quote = '\0';
            }
            else if (byte == '\\' && quote == '"' && at + 1 < command.size())
            {
                word.push_back(command[++at]);
            }
            else
            {
                word.push_back(byte);
            }
        }
        else if (byte == '\'' || byte == '"')
        {
            quote = byte;
            open = true;
        }
        else if (byte == '\\' && at + 1 < command.size())
        {
            word.push_back(command[++at]);
            open = true;
        }
        else if (byte == ' ' || byte == '\t' || byte == '\n')
        {
            if (open)
            {
                words.push_back(std::move(word));
                word.clear();
                open = false;
            }
        }
        else
        {
            word.push_back(byte);
            open = true;
        }
    }
    if (open)
    {
        words.push_back(std::move(word));
    }
    return words;
}

std::vector<CompileEntry> ParseCompileCommands(std::string_view json)
{
    std::vector<CompileEntry> entries;
    JsonScanner scan(json);
    if (!scan.Eat('['))
    {
        return entries;
    }
    if (scan.Eat(']'))
    {
        return entries;
    }
    do
    {
        CompileEntry entry;
        if (!ReadEntry(scan, &entry))
        {
            break;
        }
        if (!entry.file.empty() && !entry.arguments.empty())
        {
            entries.push_back(std::move(entry));
        }
    } while (scan.Eat(','));
    return entries;
}

CheckPlan PlanCheck(Language language, const std::string& path, const std::string& folder,
                    const ReadFn& read_all, const ExistsFn& exists)
{
    CheckPlan plan;
    plan.directory = folder;
    if (language != Language::C && language != Language::Cpp && language != Language::Swift)
    {
        plan.note = "not a C, C++ or Swift file";
        return plan;
    }
    if (language != Language::Swift && !folder.empty())
    {
        const std::string database = folder + "/compile_commands.json";
        std::string text;
        if (exists(database) && read_all(database, &text))
        {
            for (const CompileEntry& entry : ParseCompileCommands(text))
            {
                const std::string directory = entry.directory.empty() ? folder : entry.directory;
                if (ResolvePath(directory, entry.file) == path)
                {
                    plan.argv = SyntaxOnly(entry.arguments);
                    plan.directory = directory;
                    return plan;
                }
            }
        }
    }
    if (IsHeader(path))
    {
        plan.note = "headers are checked through the sources that include them";
        return plan;
    }
    if (language == Language::Swift)
    {
        plan.argv = {"swiftc", "-typecheck", path};
    }
    else
    {
        plan.argv = {language == Language::C ? "cc" : "c++", "-fsyntax-only", path};
    }
    return plan;
}

} // namespace FeatherOS::Editor
