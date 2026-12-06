#include "file_mode.h"

#include "command_line.h"

#include <string.h>
#include <sys/stat.h>

namespace FeatherOS::User
{

namespace
{

bool IsOctalText(const char* text)
{
    if (*text == '\0')
    {
        return false;
    }
    for (; *text != '\0'; ++text)
    {
        if (*text < '0' || *text > '7')
        {
            return false;
        }
    }
    return true;
}

// The classes a clause names: bit 4 for u, 2 for g, 1 for o, in the order of a permission
// triple.
unsigned ParseClasses(const char*& text, bool* any_letter)
{
    unsigned classes = 0;
    *any_letter = false;
    for (;; ++text)
    {
        if (*text == 'u')
        {
            classes |= 4;
        }
        else if (*text == 'g')
        {
            classes |= 2;
        }
        else if (*text == 'o')
        {
            classes |= 1;
        }
        else if (*text == 'a')
        {
            classes |= 7;
        }
        else
        {
            return classes;
        }
        *any_letter = true;
    }
}

mode_t ClassBits(unsigned classes)
{
    return ((classes & 4) != 0 ? S_IRWXU : 0) | ((classes & 2) != 0 ? 070 : 0) |
           ((classes & 1) != 0 ? 07 : 0);
}

// The permission triple replicated into every class of classes.
mode_t Spread(mode_t triple, mode_t class_bits)
{
    return ((triple << 6) | (triple << 3) | triple) & class_bits;
}

} // namespace

bool ParseMode(const char* text, mode_t current, mode_t file_mask, bool is_directory,
               mode_t* result)
{
    if (*text == '\0')
    {
        return false;
    }
    if (IsOctalText(text))
    {
        if (strlen(text) > 4)
        {
            return false;
        }
        mode_t value = 0;
        for (; *text != '\0'; ++text)
        {
            value = static_cast<mode_t>((value << 3) | static_cast<mode_t>(*text - '0'));
        }
        *result = value;
        return true;
    }
    mode_t mode = current & 07777;
    while (true)
    {
        bool letters = false;
        const unsigned classes = ParseClasses(text, &letters);
        if (*text != '-' && *text != '+' && *text != '=')
        {
            return false;
        }
        const unsigned who = letters ? classes : 7;
        const mode_t class_bits = letters ? ClassBits(who) : (ClassBits(who) & ~file_mask);
        while (*text == '-' || *text == '+' || *text == '=')
        {
            const char operation = *text++;
            mode_t triple = 0;
            mode_t special = 0;
            if (*text == 'u' || *text == 'g' || *text == 'o')
            {
                const int shift = *text == 'u' ? 6 : (*text == 'g' ? 3 : 0);
                triple = (mode >> shift) & 07;
                ++text;
            }
            else
            {
                for (;; ++text)
                {
                    if (*text == 'r')
                    {
                        triple |= 04;
                    }
                    else if (*text == 'w')
                    {
                        triple |= 02;
                    }
                    else if (*text == 'x')
                    {
                        triple |= 01;
                    }
                    else if (*text == 'X')
                    {
                        triple |= (is_directory || (mode & 0111) != 0) ? 01 : 0;
                    }
                    else if (*text == 's')
                    {
                        special |= ((who & 4) != 0 ? S_ISUID : 0) | ((who & 2) != 0 ? S_ISGID : 0);
                    }
                    else if (*text == 't')
                    {
                        special |= S_ISVTX;
                    }
                    else
                    {
                        break;
                    }
                }
            }
            const mode_t change = Spread(triple, class_bits) | special;
            if (operation == '-')
            {
                mode &= ~change;
                continue;
            }
            if (operation == '=')
            {
                mode_t cleared = class_bits;
                cleared |= (who & 4) != 0 ? S_ISUID : 0;
                cleared |= (who & 2) != 0 ? S_ISGID : 0;
                cleared |= who == 7 ? S_ISVTX : 0;
                mode &= ~cleared;
            }
            mode |= change;
        }
        if (*text == '\0')
        {
            break;
        }
        if (*text != ',')
        {
            return false;
        }
        ++text;
    }
    *result = mode;
    return true;
}

bool ParseOwner(const char* text, uid_t* user, gid_t* group)
{
    const char* colon = strchr(text, ':');
    char first[24];
    const size_t first_length = colon == nullptr ? strlen(text) : static_cast<size_t>(colon - text);
    if (first_length >= sizeof(first))
    {
        return false;
    }
    memcpy(first, text, first_length);
    first[first_length] = '\0';
    uid_t new_user = KeepId;
    gid_t new_group = KeepId;
    unsigned long long value = 0;
    if (first_length != 0)
    {
        if (!ParseUnsigned(first, &value) || value >= KeepId)
        {
            return false;
        }
        new_user = static_cast<uid_t>(value);
    }
    if (colon != nullptr)
    {
        if (colon[1] == '\0' || !ParseUnsigned(colon + 1, &value) || value >= KeepId)
        {
            return false;
        }
        new_group = static_cast<gid_t>(value);
    }
    if (new_user == KeepId && new_group == KeepId)
    {
        return false;
    }
    *user = new_user;
    *group = new_group;
    return true;
}

} // namespace FeatherOS::User
