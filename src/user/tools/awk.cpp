#include "awk_engine.h"
#include "tool_io.h"

#include <stdio.h>
#include <string.h>

using namespace FeatherOS::User::Tools;

int main(int argc, char** argv)
{
    std::string separator;
    bool have_separator = false;
    std::vector<std::pair<std::string, std::string>> assignments;
    std::string program;
    bool have_program = false;
    int i = 1;
    for (; i < argc && argv[i][0] == '-' && argv[i][1] != '\0'; ++i)
    {
        const std::string option = argv[i];
        if (option == "--")
        {
            ++i;
            break;
        }
        if (option.compare(0, 2, "-F") == 0)
        {
            separator = option.size() > 2 ? option.substr(2) : (i + 1 < argc ? argv[++i] : "");
            have_separator = true;
        }
        else if (option.compare(0, 2, "-v") == 0)
        {
            const std::string text =
                option.size() > 2 ? option.substr(2) : (i + 1 < argc ? argv[++i] : "");
            const size_t equals = text.find('=');
            if (equals == std::string::npos)
            {
                fprintf(stderr, "awk: bad -v argument\n");
                return 2;
            }
            assignments.emplace_back(text.substr(0, equals), text.substr(equals + 1));
        }
        else if (option.compare(0, 2, "-f") == 0)
        {
            const std::string file =
                option.size() > 2 ? option.substr(2) : (i + 1 < argc ? argv[++i] : "");
            std::string text;
            if (!ReadAll(file, &text))
            {
                ReportError("awk", file, errno);
                return 2;
            }
            program += (have_program ? "\n" : "") + text;
            have_program = true;
        }
        else
        {
            fprintf(stderr, "awk: unknown option %s\n", argv[i]);
            return 2;
        }
    }
    if (!have_program)
    {
        if (i >= argc)
        {
            fprintf(stderr, "usage: awk [-F fs] [-v var=value] [-f file | program] [file...]\n");
            return 2;
        }
        program = argv[i++];
    }
    Awk awk;
    std::string error;
    if (!awk.Compile(program, &error))
    {
        fprintf(stderr, "awk: %s\n", error.c_str());
        return 2;
    }
    if (have_separator)
    {
        awk.SetFieldSeparator(separator);
    }
    for (const auto& [name, value] : assignments)
    {
        awk.Assign(name, value);
    }
    std::vector<std::string> operands;
    for (; i < argc; ++i)
    {
        operands.push_back(argv[i]);
    }
    const int status = awk.Run(operands, nullptr, nullptr);
    if (!awk.Error().empty())
    {
        fprintf(stderr, "awk: %s\n", awk.Error().c_str());
    }
    return status;
}
