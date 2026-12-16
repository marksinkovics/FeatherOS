#include "user/power_button.h"

#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

namespace FeatherOS::User
{

bool ParsePowerButton(const char* text, size_t length, unsigned long* presses)
{
    constexpr char Prefix[] = "button ";
    constexpr size_t PrefixLength = sizeof(Prefix) - 1;
    char copy[32];
    if (length <= PrefixLength || length >= sizeof(copy) ||
        strncmp(text, Prefix, PrefixLength) != 0)
    {
        return false;
    }
    memcpy(copy, text, length);
    copy[length] = '\0';
    if (copy[PrefixLength] < '0' || copy[PrefixLength] > '9')
    {
        return false;
    }
    char* end = nullptr;
    const unsigned long value = strtoul(copy + PrefixLength, &end, 10);
    if (*end != '\n' || end[1] != '\0')
    {
        return false;
    }
    *presses = value;
    return true;
}

bool ReadPowerButton(unsigned long* presses)
{
    char text[32];
    const int descriptor = open("/proc/power", O_RDONLY);
    if (descriptor < 0)
    {
        return false;
    }
    const ssize_t length = read(descriptor, text, sizeof(text) - 1);
    close(descriptor);
    return length > 0 && ParsePowerButton(text, static_cast<size_t>(length), presses);
}

} // namespace FeatherOS::User
