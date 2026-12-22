#include "libc/temporary_name.h"

#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

namespace
{

constexpr int Attempts = 100;

template <typename Create> int MakeUnique(char* path, Create create)
{
    const size_t length = path == nullptr ? 0 : strlen(path);
    if (length < 6 || memcmp(path + length - 6, "XXXXXX", 6) != 0)
    {
        errno = EINVAL;
        return -1;
    }
    for (int attempt = 0; attempt < Attempts; ++attempt)
    {
        uint8_t random[6];
        arc4random_buf(random, sizeof(random));
        FeatherOS::LibC::FillTemporaryName(path, random);
        const int result = create(path);
        if (result >= 0 || errno != EEXIST)
        {
            if (result < 0)
            {
                memcpy(path + length - 6, "XXXXXX", 6);
            }
            return result;
        }
    }
    memcpy(path + length - 6, "XXXXXX", 6);
    errno = EEXIST;
    return -1;
}

} // namespace

int mkstemp(char* path)
{
    return MakeUnique(path,
                      [](const char* name) { return open(name, O_RDWR | O_CREAT | O_EXCL, 0600); });
}

char* mkdtemp(char* path)
{
    return MakeUnique(path, [](const char* name) { return mkdir(name, 0700); }) == 0 ? path
                                                                                     : nullptr;
}
