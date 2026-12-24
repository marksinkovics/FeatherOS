#include <stdio.h>
#include <string.h>
#include <unistd.h>

char* optarg = nullptr;
int optind = 1;
int opterr = 1;
int optopt = 0;

namespace
{
int g_offset = 0;
}

int getopt(int argc, char* const argv[], const char* options)
{
    if (optind == 0)
    {
        optind = 1;
        g_offset = 0;
    }
    optarg = nullptr;
    if (g_offset == 0)
    {
        if (optind >= argc || argv[optind] == nullptr || argv[optind][0] != '-' ||
            argv[optind][1] == '\0')
        {
            return -1;
        }
        if (strcmp(argv[optind], "--") == 0)
        {
            ++optind;
            return -1;
        }
        g_offset = 1;
    }
    const char* word = argv[optind];
    const char letter = word[g_offset++];
    const bool last = word[g_offset] == '\0';
    const bool quiet = options[0] == ':';
    const char* found = letter == ':' ? nullptr : strchr(options, letter);
    if (found == nullptr)
    {
        optopt = static_cast<unsigned char>(letter);
        if (last)
        {
            ++optind;
            g_offset = 0;
        }
        if (opterr != 0 && !quiet)
        {
            fprintf(stderr, "%s: invalid option -- '%c'\n", argv[0], letter);
        }
        return '?';
    }
    if (found[1] != ':')
    {
        if (last)
        {
            ++optind;
            g_offset = 0;
        }
        return letter;
    }
    if (!last)
    {
        optarg = const_cast<char*>(word + g_offset);
    }
    else if (optind + 1 < argc)
    {
        optarg = argv[optind + 1];
        ++optind;
    }
    else
    {
        optopt = static_cast<unsigned char>(letter);
        ++optind;
        g_offset = 0;
        if (opterr != 0 && !quiet)
        {
            fprintf(stderr, "%s: option requires an argument -- '%c'\n", argv[0], letter);
        }
        return quiet ? ':' : '?';
    }
    ++optind;
    g_offset = 0;
    return letter;
}
