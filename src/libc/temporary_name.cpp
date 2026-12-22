#include "libc/temporary_name.h"

#include <string.h>

namespace FeatherOS::LibC
{

bool FillTemporaryName(char* path, const uint8_t (&random)[6])
{
    constexpr char Alphabet[] = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
    constexpr size_t AlphabetSize = sizeof(Alphabet) - 1;
    const size_t length = strlen(path);
    if (length < 6 || memcmp(path + length - 6, "XXXXXX", 6) != 0)
    {
        return false;
    }
    for (size_t index = 0; index < 6; ++index)
    {
        path[length - 6 + index] = Alphabet[random[index] % AlphabetSize];
    }
    return true;
}

} // namespace FeatherOS::LibC
