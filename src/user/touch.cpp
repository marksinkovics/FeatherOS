#include "command_line.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

constexpr char Help[] =
    "usage: touch [-a] [-m] [-c] [-r ref | -t stamp | -d datetime] <file>...\n"
    "Creates each file that does not exist yet (not with -c) and sets its\n"
    "access and modification times to now, to those of ref, or to a time:\n"
    "-t [[CC]YY]MMDDhhmm[.ss] or -d \"YYYY-MM-DD hh:mm[:ss]\" in the local zone.\n"
    "-a changes only the access time, -m only the modification time.";

namespace
{

bool Digits(const char* text, int count, int* value)
{
    *value = 0;
    for (int index = 0; index < count; ++index)
    {
        if (text[index] < '0' || text[index] > '9')
        {
            return false;
        }
        *value = *value * 10 + (text[index] - '0');
    }
    return true;
}

bool FinishTime(tm* fields, timespec* result)
{
    fields->tm_isdst = -1;
    const time_t seconds = mktime(fields);
    if (seconds == static_cast<time_t>(-1))
    {
        return false;
    }
    *result = {seconds, 0};
    return true;
}

// [[CC]YY]MMDDhhmm[.ss]
bool ParseStamp(const char* text, timespec* result)
{
    const size_t length = strlen(text);
    size_t main_length = length;
    int second = 0;
    if (length > 3 && text[length - 3] == '.')
    {
        main_length = length - 3;
        if (!Digits(text + length - 2, 2, &second))
        {
            return false;
        }
    }
    if (main_length != 8 && main_length != 10 && main_length != 12)
    {
        return false;
    }
    tm fields = {};
    const char* cursor = text;
    time_t now = time(nullptr);
    tm current = {};
    localtime_r(&now, &current);
    int year = current.tm_year + 1900;
    if (main_length == 12)
    {
        if (!Digits(cursor, 4, &year))
        {
            return false;
        }
        cursor += 4;
    }
    else if (main_length == 10)
    {
        int short_year = 0;
        if (!Digits(cursor, 2, &short_year))
        {
            return false;
        }
        year = short_year < 69 ? 2000 + short_year : 1900 + short_year;
        cursor += 2;
    }
    int month, day, hour, minute;
    if (!Digits(cursor, 2, &month) || !Digits(cursor + 2, 2, &day) ||
        !Digits(cursor + 4, 2, &hour) || !Digits(cursor + 6, 2, &minute) || month < 1 ||
        month > 12 || day < 1 || day > 31 || hour > 23 || minute > 59 || second > 60)
    {
        return false;
    }
    fields.tm_year = year - 1900;
    fields.tm_mon = month - 1;
    fields.tm_mday = day;
    fields.tm_hour = hour;
    fields.tm_min = minute;
    fields.tm_sec = second;
    return FinishTime(&fields, result);
}

// YYYY-MM-DD, then a space or T and hh:mm[:ss]
bool ParseDate(const char* text, timespec* result)
{
    const size_t length = strlen(text);
    if (length < 16 || text[4] != '-' || text[7] != '-' || (text[10] != ' ' && text[10] != 'T') ||
        text[13] != ':' || (length != 16 && (length != 19 || text[16] != ':')))
    {
        return false;
    }
    int year, month, day, hour, minute, second = 0;
    if (!Digits(text, 4, &year) || !Digits(text + 5, 2, &month) || !Digits(text + 8, 2, &day) ||
        !Digits(text + 11, 2, &hour) || !Digits(text + 14, 2, &minute) ||
        (length == 19 && !Digits(text + 17, 2, &second)) || month < 1 || month > 12 || day < 1 ||
        day > 31 || hour > 23 || minute > 59 || second > 60)
    {
        return false;
    }
    tm fields = {};
    fields.tm_year = year - 1900;
    fields.tm_mon = month - 1;
    fields.tm_mday = day;
    fields.tm_hour = hour;
    fields.tm_min = minute;
    fields.tm_sec = second;
    return FinishTime(&fields, result);
}

} // namespace

int main(int argc, char** argv)
{
    if (FeatherOS::User::HelpRequested(argc, argv) || argc < 2)
    {
        puts(Help);
        return argc < 2 ? 1 : 0;
    }
    bool access_only = false;
    bool modify_only = false;
    bool no_create = false;
    bool given = false;
    timespec given_time = {};
    int first = 1;
    for (; first < argc && argv[first][0] == '-' && argv[first][1] != '\0'; ++first)
    {
        const char* option = argv[first];
        if (strcmp(option, "--") == 0)
        {
            ++first;
            break;
        }
        for (const char* letter = option + 1; *letter != '\0'; ++letter)
        {
            if (*letter == 'a')
            {
                access_only = true;
            }
            else if (*letter == 'm')
            {
                modify_only = true;
            }
            else if (*letter == 'c')
            {
                no_create = true;
            }
            else if (*letter == 'r' || *letter == 't' || *letter == 'd')
            {
                const char* value = letter[1] != '\0' ? letter + 1 : nullptr;
                if (value == nullptr)
                {
                    if (first + 1 >= argc)
                    {
                        printf("touch: option -%c needs a value\n", *letter);
                        return 1;
                    }
                    value = argv[++first];
                }
                bool good = true;
                if (*letter == 'r')
                {
                    struct stat reference;
                    if (stat(value, &reference) != 0)
                    {
                        printf("touch: %s: %s\n", value, strerror(errno));
                        return 1;
                    }
                    given_time = reference.st_mtim;
                }
                else if (*letter == 't')
                {
                    good = ParseStamp(value, &given_time);
                }
                else
                {
                    good = ParseDate(value, &given_time);
                }
                if (!good)
                {
                    printf("touch: invalid date \"%s\"\n", value);
                    return 1;
                }
                given = true;
                break;
            }
            else
            {
                printf("touch: invalid option -- '%c'\n", *letter);
                return 1;
            }
        }
    }
    if (first >= argc)
    {
        puts(Help);
        return 1;
    }
    const bool both = access_only == modify_only;
    timespec times[2];
    times[0] = !both && !access_only ? timespec{0, UTIME_OMIT}
               : given               ? given_time
                                     : timespec{0, UTIME_NOW};
    times[1] = !both && !modify_only ? timespec{0, UTIME_OMIT}
               : given               ? given_time
                                     : timespec{0, UTIME_NOW};
    int status = 0;
    for (int index = first; index < argc; ++index)
    {
        if (utimensat(AT_FDCWD, argv[index], times, 0) == 0)
        {
            continue;
        }
        if (errno == ENOENT && no_create)
        {
            continue;
        }
        if (errno == ENOENT)
        {
            const int descriptor = open(argv[index], O_WRONLY | O_CREAT, 0666);
            if (descriptor >= 0)
            {
                close(descriptor);
                if (utimensat(AT_FDCWD, argv[index], times, 0) == 0)
                {
                    continue;
                }
            }
        }
        printf("touch: %s: %s\n", argv[index], strerror(errno));
        status = 1;
    }
    return status;
}
