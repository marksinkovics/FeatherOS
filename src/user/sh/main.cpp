#include "user/command_line.h"
#include "user/sh/interpreter.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

namespace
{

constexpr char Help[] =
    "usage: sh [-efux] [-c command [name [argument...]]] [script [argument...]]\n"
    "Runs a POSIX shell subset: quoting, $variables, $(command), $((arithmetic)), ; && || |,\n"
    "redirections, if, for, while, until, case, functions, test, echo, printf, read, set -e.\n"
    "Without -c or a script it reads commands from standard input.";

bool ReadAll(int descriptor, std::string* text)
{
    char buffer[2048];
    for (;;)
    {
        const ssize_t count = read(descriptor, buffer, sizeof(buffer));
        if (count < 0 && errno == EINTR)
        {
            continue;
        }
        if (count < 0)
        {
            return false;
        }
        if (count == 0)
        {
            return true;
        }
        text->append(buffer, static_cast<size_t>(count));
    }
}

} // namespace

int main(int argc, char** argv)
{
    using FeatherOS::User::Sh::Shell;
    if (FeatherOS::User::HelpRequested(argc, argv))
    {
        puts(Help);
        return 0;
    }
    Shell shell;
    shell.LoadEnvironment(environ);
    bool command = false;
    bool from_input = false;
    int index = 1;
    for (; index < argc && argv[index][0] == '-' && argv[index][1] != '\0'; ++index)
    {
        if (strcmp(argv[index], "--") == 0)
        {
            ++index;
            break;
        }
        for (const char* option = argv[index] + 1; *option != '\0'; ++option)
        {
            switch (*option)
            {
            case 'c':
                command = true;
                break;
            case 's':
                from_input = true;
                break;
            case 'e':
                shell.MutableOptions().errexit = true;
                break;
            case 'u':
                shell.MutableOptions().nounset = true;
                break;
            case 'f':
                shell.MutableOptions().noglob = true;
                break;
            case 'x':
                shell.MutableOptions().trace = true;
                break;
            default:
                fprintf(stderr, "sh: unknown option -%c\n", *option);
                return 2;
            }
        }
    }
    std::string text;
    std::string name = "sh";
    std::vector<std::string> arguments;
    if (command)
    {
        if (index >= argc)
        {
            fputs("sh: -c needs a command\n", stderr);
            return 2;
        }
        text = argv[index++];
        if (index < argc)
        {
            name = argv[index++];
        }
    }
    else if (!from_input && index < argc)
    {
        name = argv[index++];
        const int file = open(name.c_str(), O_RDONLY);
        if (file < 0 || !ReadAll(file, &text))
        {
            fprintf(stderr, "sh: %s: %s\n", name.c_str(), strerror(errno));
            return file < 0 && errno == ENOENT ? 127 : 126;
        }
        close(file);
    }
    else if (!ReadAll(STDIN_FILENO, &text))
    {
        fprintf(stderr, "sh: cannot read standard input: %s\n", strerror(errno));
        return 1;
    }
    for (; index < argc; ++index)
    {
        arguments.push_back(argv[index]);
    }
    shell.SetArguments(name, arguments);
    return shell.Execute(text);
}
