#include "tool_io.h"

#include <ctype.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>

extern char** environ;

using namespace FeatherOS::User::Tools;

namespace
{

int Run(const std::vector<std::string>& words)
{
    std::vector<char*> args;
    args.reserve(words.size() + 1);
    for (const std::string& word : words)
    {
        args.push_back(const_cast<char*>(word.c_str()));
    }
    args.push_back(nullptr);
    pid_t pid;
    if (posix_spawnp(&pid, args[0], nullptr, nullptr, args.data(), environ) != 0)
    {
        fprintf(stderr, "xargs: %s: cannot run\n", args[0]);
        return 127;
    }
    int status = 0;
    waitpid(pid, &status, 0);
    return WIFEXITED(status) ? WEXITSTATUS(status) : 125;
}

} // namespace

int main(int argc, char** argv)
{
    bool nul = false;
    bool no_run_empty = false;
    size_t per_run = 0;
    std::string replace;
    int i = 1;
    for (; i < argc && argv[i][0] == '-' && argv[i][1] != '\0'; ++i)
    {
        const std::string a = argv[i];
        if (a == "--")
        {
            ++i;
            break;
        }
        if (a == "-0" || a == "--null")
        {
            nul = true;
        }
        else if (a == "-r" || a == "--no-run-if-empty")
        {
            no_run_empty = true;
        }
        else if (a.compare(0, 2, "-n") == 0)
        {
            per_run = strtoul(a.size() > 2 ? a.c_str() + 2 : argv[++i], nullptr, 10);
        }
        else if (a.compare(0, 2, "-I") == 0)
        {
            replace = a.size() > 2 ? a.substr(2) : argv[++i];
            per_run = 1;
        }
        else if (a == "-t" || a == "-x" || a == "-p")
        {
        }
        else if (a.compare(0, 2, "-s") == 0 || a.compare(0, 2, "-P") == 0 ||
                 a.compare(0, 2, "-L") == 0)
        {
            if (a.size() == 2)
            {
                ++i;
            }
        }
        else
        {
            fprintf(stderr, "xargs: unknown option %s\n", argv[i]);
            return 1;
        }
    }
    std::vector<std::string> command(argv + i, argv + argc);
    if (command.empty())
    {
        command.push_back("echo");
    }
    std::string text;
    ReadAll("-", &text);
    std::vector<std::string> items;
    if (nul)
    {
        size_t from = 0;
        while (from < text.size())
        {
            size_t end = text.find('\0', from);
            if (end == std::string::npos)
            {
                end = text.size();
            }
            items.push_back(text.substr(from, end - from));
            from = end + 1;
        }
    }
    else if (!replace.empty())
    {
        size_t from = 0;
        while (from < text.size())
        {
            size_t end = text.find('\n', from);
            if (end == std::string::npos)
            {
                end = text.size();
            }
            if (end > from)
            {
                items.push_back(text.substr(from, end - from));
            }
            from = end + 1;
        }
    }
    else
    {
        size_t at = 0;
        while (at < text.size())
        {
            while (at < text.size() && isspace(static_cast<unsigned char>(text[at])) != 0)
            {
                ++at;
            }
            if (at >= text.size())
            {
                break;
            }
            std::string item;
            char quote = 0;
            while (at < text.size() &&
                   (quote != 0 || isspace(static_cast<unsigned char>(text[at])) == 0))
            {
                const char c = text[at++];
                if (quote != 0)
                {
                    if (c == quote)
                    {
                        quote = 0;
                    }
                    else
                    {
                        item += c;
                    }
                }
                else if (c == '"' || c == '\'')
                {
                    quote = c;
                }
                else if (c == '\\' && at < text.size())
                {
                    item += text[at++];
                }
                else
                {
                    item += c;
                }
            }
            items.push_back(item);
        }
    }
    if (items.empty())
    {
        return no_run_empty ? 0 : Run(command);
    }
    int status = 0;
    for (size_t at = 0; at < items.size(); at += per_run == 0 ? items.size() : per_run)
    {
        const size_t end = per_run == 0 ? items.size() : std::min(items.size(), at + per_run);
        std::vector<std::string> words;
        if (!replace.empty())
        {
            for (std::string word : command)
            {
                for (size_t found = word.find(replace); found != std::string::npos;
                     found = word.find(replace, found + items[at].size()))
                {
                    word.replace(found, replace.size(), items[at]);
                }
                words.push_back(word);
            }
        }
        else
        {
            words = command;
            words.insert(words.end(), items.begin() + static_cast<long>(at),
                         items.begin() + static_cast<long>(end));
        }
        const int code = Run(words);
        if (code == 255 || code == 127)
        {
            return code == 255 ? 124 : 127;
        }
        if (code != 0)
        {
            status = 123;
        }
    }
    return status;
}
