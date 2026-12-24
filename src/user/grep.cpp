#include "command_line.h"
#include "text_tools.h"
#include "tools/tool_io.h"

#include <errno.h>
#include <regex.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include <string>
#include <vector>

constexpr char Usage[] = "usage: grep [-EFivncoqlrwhH] [-e pattern] <pattern> [file...]";
constexpr char Help[] =
    "usage: grep [-EFivnco] <pattern> [file...]\n"
    "Prints the lines that match a basic regular expression, from each file or\n"
    "its input: -E takes an extended one and -F plain text, -i ignores case,\n"
    "-v prints the other lines, -n numbers them, -c only counts, -o prints only\n"
    "the matched parts. Exits with 0 when a line matched, 1 when none did, 2 on\n"
    "an error.";

namespace
{

struct Options
{
    bool invert;
    bool numbered;
    bool count_only;
    bool only_matching;
    bool quiet = false;
    bool list_files = false;
    // Set when more than one file is searched, to name each.
    const char* name;
};

void PrintPrefix(const Options& options, unsigned long number)
{
    if (options.name != nullptr)
    {
        printf("%s:", options.name);
    }
    if (options.numbered)
    {
        printf("%lu:", number);
    }
}

// Prints each non-empty match in line, as GNU grep -o does.
bool PrintMatches(const regex_t& regex, const char* line, const Options& options,
                  unsigned long number)
{
    const char* cursor = line;
    regmatch_t match;
    int flags = 0;
    while (*cursor != '\0')
    {
        const int status = regexec(&regex, cursor, 1, &match, flags);
        if (status == REG_NOMATCH)
        {
            break;
        }
        if (status != 0)
        {
            return false;
        }
        if (match.rm_eo > match.rm_so)
        {
            PrintPrefix(options, number);
            printf("%.*s\n", static_cast<int>(match.rm_eo - match.rm_so), cursor + match.rm_so);
        }
        cursor += match.rm_eo > match.rm_so ? match.rm_eo : match.rm_so + 1;
        flags = REG_NOTBOL;
    }
    return true;
}

// The number of lines selected, or -1 when matching failed.
long Search(const regex_t& regex, FILE* file, const Options& options)
{
    char* line = nullptr;
    size_t capacity = 0;
    unsigned long number = 0;
    long selected = 0;
    ssize_t length = 0;
    while ((length = getline(&line, &capacity, file)) >= 0)
    {
        ++number;
        if (length > 0 && line[length - 1] == '\n')
        {
            line[length - 1] = '\0';
        }
        const int status = regexec(&regex, line, 0, nullptr, 0);
        if (status != 0 && status != REG_NOMATCH)
        {
            selected = -1;
            break;
        }
        if ((status == 0) == options.invert)
        {
            continue;
        }
        ++selected;
        if (options.quiet)
        {
            break;
        }
        if (options.count_only)
        {
            continue;
        }
        if (!options.only_matching)
        {
            PrintPrefix(options, number);
            puts(line);
        }
        else if (!options.invert && !PrintMatches(regex, line, options, number))
        {
            selected = -1;
            break;
        }
    }
    free(line);
    return selected;
}

std::string BreToEre(const std::string& pattern)
{
    std::string out;
    for (size_t i = 0; i < pattern.size(); ++i)
    {
        const char c = pattern[i];
        if (c == '\\' && i + 1 < pattern.size())
        {
            const char n = pattern[++i];
            if (n == '(' || n == ')' || n == '{' || n == '}')
            {
                out += n;
            }
            else
            {
                out += c;
                out += n;
            }
        }
        else if (c == '(' || c == ')' || c == '{' || c == '}' || c == '+' || c == '?' || c == '|')
        {
            out += '\\';
            out += c;
        }
        else
        {
            out += c;
        }
    }
    return out;
}

struct Scan
{
    const regex_t* regex;
    Options options;
    bool multiple;
    bool recursive;
    bool matched_any = false;
    bool failed = false;
};

bool SearchPath(const std::string& name, Scan* scan)
{
    FILE* opened = nullptr;
    FILE* file = stdin;
    if (name != "-")
    {
        opened = fopen(name.c_str(), "r");
        file = opened;
    }
    if (file == nullptr)
    {
        printf("grep: %s: %s\n", name.c_str(), strerror(errno));
        scan->failed = true;
        return false;
    }
    Options options = scan->options;
    options.name = scan->multiple ? name.c_str() : nullptr;
    const long selected = Search(*scan->regex, file, options);
    if (opened != nullptr)
    {
        fclose(opened);
    }
    if (selected < 0)
    {
        puts("grep: the pattern took too much memory to match");
        scan->failed = true;
        return false;
    }
    if (options.count_only && !options.quiet)
    {
        printf(options.name != nullptr ? "%s:%ld\n" : "%.0s%ld\n",
               options.name != nullptr ? options.name : "", selected);
    }
    if (options.list_files && selected > 0)
    {
        printf("%s\n", name.c_str());
    }
    scan->matched_any = scan->matched_any || selected > 0;
    return true;
}

bool VisitFile(const FeatherOS::User::Tools::WalkEntry& entry, void* data)
{
    if (!entry.directory && !entry.link)
    {
        SearchPath(entry.path, static_cast<Scan*>(data));
    }
    return true;
}

} // namespace

int main(int argc, char** argv)
{
    if (FeatherOS::User::HelpRequested(argc, argv))
    {
        puts(Help);
        return 0;
    }
    bool letters[128] = {};
    char bad = 0;
    std::vector<std::string> patterns;
    std::vector<char*> args;
    args.push_back(argv[0]);
    bool quiet = false;
    bool list_files = false;
    bool recursive = false;
    bool word = false;
    int heading = 0;
    for (int i = 1; i < argc; ++i)
    {
        if (argv[i][0] == '-' && argv[i][1] != '\0' && strcmp(argv[i], "--") != 0)
        {
            std::string bundle = "-";
            for (const char* c = argv[i] + 1; *c != '\0'; ++c)
            {
                if (*c == 'e')
                {
                    patterns.push_back(c[1] != '\0' ? c + 1 : (i + 1 < argc ? argv[++i] : ""));
                    break;
                }
                quiet = quiet || *c == 'q';
                list_files = list_files || *c == 'l';
                recursive = recursive || *c == 'r' || *c == 'R';
                word = word || *c == 'w';
                heading = *c == 'h' ? -1 : *c == 'H' ? 1 : heading;
                if (strchr("qlrRwhH", *c) == nullptr)
                {
                    bundle += *c;
                }
            }
            if (bundle.size() > 1)
            {
                args.push_back(strdup(bundle.c_str()));
            }
        }
        else
        {
            args.push_back(argv[i]);
        }
    }
    args.push_back(nullptr);
    int count = static_cast<int>(args.size()) - 1;
    const int first = FeatherOS::User::ParseFlags(count, args.data(), "EFivnco", letters, &bad);
    const bool have_patterns = !patterns.empty();
    if (first < 0 || first >= count + (have_patterns ? 1 : 0))
    {
        if (first < 0)
        {
            printf("grep: unknown option -%c\n", bad);
        }
        puts(Usage);
        return 2;
    }
    if (letters['E'] && letters['F'])
    {
        puts("grep: -E and -F do not go together");
        return 2;
    }
    int next = first;
    if (!have_patterns)
    {
        patterns.push_back(args[next++]);
    }
    std::string pattern;
    bool extended = letters['E'];
    if (patterns.size() > 1 || word)
    {
        std::string joined;
        for (const std::string& one : patterns)
        {
            std::string text = one;
            if (letters['F'])
            {
                char* quoted = FeatherOS::User::FixedTextPattern(text.c_str());
                text = quoted == nullptr ? "" : quoted;
                free(quoted);
            }
            else if (!extended)
            {
                text = BreToEre(text);
            }
            joined += (joined.empty() ? "" : "|") + text;
        }
        pattern = word ? "(^|[^[:alnum:]_])(" + joined + ")([^[:alnum:]_]|$)" : joined;
        extended = true;
    }
    else
    {
        pattern = patterns[0];
        if (letters['F'])
        {
            char* quoted = FeatherOS::User::FixedTextPattern(pattern.c_str());
            pattern = quoted == nullptr ? "" : quoted;
            free(quoted);
        }
    }
    const bool only_matching = letters['o'] && !word;
    const int flags = (extended || letters['F'] ? REG_EXTENDED : 0) |
                      (letters['i'] ? REG_ICASE : 0) | (only_matching ? 0 : REG_NOSUB);
    regex_t regex;
    const int status = regcomp(&regex, pattern.c_str(), flags);
    if (status != 0)
    {
        char message[64];
        regerror(status, &regex, message, sizeof(message));
        printf("grep: %s\n", message);
        return 2;
    }
    Scan scan;
    scan.regex = &regex;
    scan.options = {letters['v'],        letters['n'], letters['c'], only_matching,
                    quiet || list_files, list_files,   nullptr};
    std::vector<std::string> files;
    for (int i = next; i < count; ++i)
    {
        files.push_back(args[i]);
    }
    if (files.empty())
    {
        files.push_back(recursive ? "." : "-");
    }
    scan.multiple = heading > 0 || (heading == 0 && (files.size() > 1 || recursive));
    for (const std::string& name : files)
    {
        struct stat information;
        if (recursive && stat(name.c_str(), &information) == 0 && S_ISDIR(information.st_mode))
        {
            FeatherOS::User::Tools::Walk(name, false, VisitFile, &scan);
        }
        else
        {
            SearchPath(name, &scan);
        }
        if (quiet && scan.matched_any)
        {
            break;
        }
    }
    regfree(&regex);
    return quiet && scan.matched_any ? 0 : scan.failed ? 2 : scan.matched_any ? 0 : 1;
}
