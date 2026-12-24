#include "sed_engine.h"
#include "tool_io.h"

#include <stdio.h>
#include <string.h>
#include <unistd.h>

using namespace FeatherOS::User::Tools;

int main(int argc, char** argv)
{
    bool quiet = false;
    bool extended = false;
    bool in_place = false;
    bool separate = false;
    std::string suffix;
    std::string script;
    bool have_script = false;
    int i = 1;
    for (; i < argc && argv[i][0] == '-' && argv[i][1] != '\0'; ++i)
    {
        const std::string option = argv[i];
        if (option == "--")
        {
            ++i;
            break;
        }
        if (option == "-n" || option == "--quiet" || option == "--silent")
        {
            quiet = true;
        }
        else if (option == "-E" || option == "-r" || option == "--regexp-extended")
        {
            extended = true;
        }
        else if (option == "-s" || option == "--separate")
        {
            separate = true;
        }
        else if (option == "-e" && i + 1 < argc)
        {
            script += (have_script ? "\n" : "") + std::string(argv[++i]);
            have_script = true;
        }
        else if (option == "-f" && i + 1 < argc)
        {
            std::string text;
            if (!ReadAll(argv[++i], &text))
            {
                ReportError("sed", argv[i], errno);
                return 2;
            }
            if (!text.empty() && text.back() == '\n')
            {
                text.pop_back();
            }
            script += (have_script ? "\n" : "") + text;
            have_script = true;
        }
        else if (option.compare(0, 2, "-i") == 0)
        {
            in_place = true;
            suffix = option.substr(2);
        }
        else if (option.compare(0, 2, "-n") == 0 &&
                 option.find_first_not_of("nEr", 1) == std::string::npos)
        {
            for (const char c : option.substr(1))
            {
                quiet = quiet || c == 'n';
                extended = extended || c == 'E' || c == 'r';
            }
        }
        else
        {
            fprintf(stderr, "sed: unknown option %s\n", argv[i]);
            return 2;
        }
    }
    if (!have_script)
    {
        if (i >= argc)
        {
            fprintf(stderr,
                    "usage: sed [-nEr] [-i[SUFFIX]] [-e script] [-f file] [script] [file...]\n");
            return 2;
        }
        script = argv[i++];
    }
    Sed sed;
    std::string error;
    if (!sed.Compile(script, extended, &error))
    {
        fprintf(stderr, "sed: %s\n", error.c_str());
        return 1;
    }
    std::vector<std::string> files;
    for (; i < argc; ++i)
    {
        files.push_back(argv[i]);
    }
    if (files.empty())
    {
        files.push_back("-");
    }
    int status = 0;
    std::string pending;
    auto flush = [&]() -> bool
    {
        std::string output;
        if (!sed.Run(pending, quiet, &output, &error))
        {
            fprintf(stderr, "sed: %s\n", error.c_str());
            return false;
        }
        return WriteAll(1, output);
    };
    for (const std::string& file : files)
    {
        std::string text;
        if (!ReadAll(file, &text))
        {
            ReportError("sed", "can't read " + file, errno);
            status = 2;
            continue;
        }
        if (in_place)
        {
            sed.ResetLineNumbers();
            std::string output;
            if (!sed.Run(text, quiet, &output, &error))
            {
                fprintf(stderr, "sed: %s\n", error.c_str());
                return 1;
            }
            if (!suffix.empty())
            {
                WriteFile(file + suffix, text, 0644);
            }
            if (!WriteFile(file, output, 0644))
            {
                ReportError("sed", file, errno);
                status = 4;
            }
        }
        else if (separate)
        {
            sed.ResetLineNumbers();
            pending = text;
            if (!flush())
            {
                return 1;
            }
        }
        else
        {
            pending += text;
            if (!pending.empty() && pending.back() != '\n' && &file != &files.back())
            {
                pending += '\n';
            }
        }
    }
    if (!in_place && !separate && !flush())
    {
        return 1;
    }
    return status;
}
