#include "command_line.h"
#include "text_tools.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <ctype.h>
#include <string.h>

#include <string>
#include <vector>

constexpr char Help[] = "usage: sort [-rnufb] [-t sep] [-k start[,end][nr]] [file...]\n"
                        "Prints the lines of the files, or of its input, in order: -r reverses\n"
                        "it, -n orders by each line's leading number, -u drops repeated lines,\n"
                        "-f ignores case, -b ignores leading blanks of a field. -k orders by the\n"
                        "fields start through end (1-based, split at -t or at blanks); several -k\n"
                        "give tie-breakers.";

namespace
{

struct Key
{
    int start = 1;
    int end = 0;
    bool numeric = false;
    bool reverse = false;
    bool fold = false;
    bool blanks = false;
};

bool reverse = false;
bool numeric = false;
bool fold = false;
bool unique = false;
bool blanks = false;
int separator = -1;
std::vector<Key> keys;

std::string ExtractKey(const char* line, const Key& key)
{
    const size_t length = strlen(line);
    size_t begin = 0;
    size_t finish = length;
    size_t field = 1;
    size_t position = 0;
    bool began = key.start <= 1;
    while (position <= length)
    {
        size_t field_begin = position;
        if (separator < 0)
        {
            while (field_begin < length && isblank(static_cast<unsigned char>(line[field_begin])))
            {
                ++field_begin;
            }
        }
        size_t field_end = field_begin;
        while (field_end < length &&
               (separator < 0 ? !isblank(static_cast<unsigned char>(line[field_end]))
                              : line[field_end] != separator))
        {
            ++field_end;
        }
        if (field == static_cast<size_t>(key.start))
        {
            begin = separator < 0 ? field_begin : position;
            began = true;
        }
        if (key.end > 0 && field == static_cast<size_t>(key.end))
        {
            finish = field_end;
            break;
        }
        if (field_end >= length)
        {
            break;
        }
        position = field_end + 1;
        ++field;
    }
    if (!began || begin > finish)
    {
        return std::string();
    }
    std::string text(line + begin, finish - begin);
    if (key.blanks)
    {
        size_t skip = 0;
        while (skip < text.size() && isblank(static_cast<unsigned char>(text[skip])))
        {
            ++skip;
        }
        text.erase(0, skip);
    }
    return text;
}

int CompareText(const std::string& left, const std::string& right, bool by_number, bool ignore_case)
{
    if (ignore_case)
    {
        std::string a = left;
        std::string b = right;
        for (char& letter : a)
        {
            letter = static_cast<char>(toupper(static_cast<unsigned char>(letter)));
        }
        for (char& letter : b)
        {
            letter = static_cast<char>(toupper(static_cast<unsigned char>(letter)));
        }
        return FeatherOS::User::CompareLines(a.c_str(), b.c_str(), by_number);
    }
    return FeatherOS::User::CompareLines(left.c_str(), right.c_str(), by_number);
}

int CompareEntries(const void* left, const void* right)
{
    const char* a = *static_cast<char* const*>(left);
    const char* b = *static_cast<char* const*>(right);
    for (const Key& key : keys)
    {
        const int order =
            CompareText(ExtractKey(a, key), ExtractKey(b, key), key.numeric, key.fold);
        if (order != 0)
        {
            return key.reverse ? -order : order;
        }
    }
    int order = 0;
    if (keys.empty())
    {
        order = CompareText(a, b, numeric, fold);
        return reverse ? -order : order;
    }
    if (unique)
    {
        return 0;
    }
    order = strcmp(a, b);
    return reverse ? -order : order;
}

bool ParseKey(const char* text, Key* key)
{
    char* end = nullptr;
    key->start = static_cast<int>(strtol(text, &end, 10));
    if (key->start < 1)
    {
        return false;
    }
    if (*end == ',')
    {
        key->end = static_cast<int>(strtol(end + 1, &end, 10));
    }
    for (; *end != '\0'; ++end)
    {
        switch (*end)
        {
        case 'n':
            key->numeric = true;
            break;
        case 'r':
            key->reverse = true;
            break;
        case 'f':
            key->fold = true;
            break;
        case 'b':
            key->blanks = true;
            break;
        default:
            return false;
        }
    }
    return true;
}

// Reads every line of file into lines, growing it as needed; false when out of memory.
bool ReadLines(FILE* file, char*** lines, size_t* count, size_t* capacity)
{
    char* line = nullptr;
    size_t line_capacity = 0;
    ssize_t length;
    while ((length = getline(&line, &line_capacity, file)) >= 0)
    {
        if (length > 0 && line[length - 1] == '\n')
        {
            line[length - 1] = '\0';
        }
        if (*count == *capacity)
        {
            const size_t grown = *capacity == 0 ? 64 : *capacity * 2;
            auto* larger =
                static_cast<char**>(realloc(static_cast<void*>(*lines), grown * sizeof(char*)));
            if (larger == nullptr)
            {
                free(line);
                return false;
            }
            *lines = larger;
            *capacity = grown;
        }
        (*lines)[(*count)++] = strdup(line);
        if ((*lines)[*count - 1] == nullptr)
        {
            free(line);
            return false;
        }
    }
    free(line);
    return true;
}

void FreeLines(char** lines, size_t count)
{
    for (size_t index = 0; index < count; ++index)
    {
        free(lines[index]);
    }
    free(static_cast<void*>(lines));
}

} // namespace

int main(int argc, char** argv)
{
    if (FeatherOS::User::HelpRequested(argc, argv))
    {
        puts(Help);
        return 0;
    }
    int first = 1;
    for (; first < argc && argv[first][0] == '-' && argv[first][1] != '\0'; ++first)
    {
        if (strcmp(argv[first], "--") == 0)
        {
            ++first;
            break;
        }
        for (const char* letter = argv[first] + 1; *letter != '\0'; ++letter)
        {
            if (*letter == 'k' || *letter == 't')
            {
                const char* value = letter[1] != '\0' ? letter + 1 : nullptr;
                if (value == nullptr)
                {
                    value = ++first < argc ? argv[first] : nullptr;
                }
                if (value == nullptr || (*letter == 't' && value[0] == '\0'))
                {
                    printf("sort: option -%c needs an argument\n", *letter);
                    return 1;
                }
                if (*letter == 't')
                {
                    separator = static_cast<unsigned char>(value[0]);
                }
                else
                {
                    Key key;
                    if (!ParseKey(value, &key))
                    {
                        printf("sort: bad key %s\n", value);
                        return 1;
                    }
                    keys.push_back(key);
                }
                break;
            }
            switch (*letter)
            {
            case 'r':
                reverse = true;
                break;
            case 'n':
                numeric = true;
                break;
            case 'u':
                unique = true;
                break;
            case 'f':
                fold = true;
                break;
            case 'b':
                blanks = true;
                break;
            default:
                printf("sort: unknown option -%c\n", *letter);
                return 1;
            }
        }
    }
    for (Key& key : keys)
    {
        if (!key.numeric && !key.reverse && !key.fold && !key.blanks)
        {
            key.numeric = numeric;
            key.reverse = reverse;
            key.fold = fold;
            key.blanks = blanks;
        }
    }
    char** lines = nullptr;
    size_t count = 0;
    size_t capacity = 0;
    int status = 0;
    const int files = argc - first;
    for (int index = first; index < argc || (files == 0 && index == first); ++index)
    {
        const char* name = files == 0 ? nullptr : argv[index];
        FILE* file = name == nullptr ? stdin : fopen(name, "r");
        if (file == nullptr)
        {
            printf("sort: %s: %s\n", name, strerror(errno));
            status = 1;
            continue;
        }
        const bool read = ReadLines(file, &lines, &count, &capacity);
        if (name != nullptr)
        {
            fclose(file);
        }
        if (!read)
        {
            puts("sort: out of memory");
            FreeLines(lines, count);
            return 1;
        }
    }
    qsort(static_cast<void*>(lines), count, sizeof(char*), CompareEntries);
    for (size_t index = 0; index < count; ++index)
    {
        if (!unique || index == 0 ||
            CompareEntries(static_cast<const void*>(&lines[index - 1]),
                           static_cast<const void*>(&lines[index])) != 0)
        {
            puts(lines[index]);
        }
    }
    FreeLines(lines, count);
    return status;
}
