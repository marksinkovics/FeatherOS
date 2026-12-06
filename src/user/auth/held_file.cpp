#include "user/auth/held_file.h"

#include "user/auth/account_files.h"
#include "user/auth/attempts.h"

#include <unistd.h>

namespace FeatherOS::User::Auth
{

StopSignalBlock::StopSignalBlock()
{
    sigset_t blocked;
    sigemptyset(&blocked);
    sigaddset(&blocked, SIGTSTP);
    sigaddset(&blocked, SIGTTIN);
    sigaddset(&blocked, SIGTTOU);
    sigprocmask(SIG_BLOCK, &blocked, &previous_);
}

StopSignalBlock::~StopSignalBlock()
{
    sigprocmask(SIG_SETMASK, &previous_, nullptr);
}

HeldFile::HeldFile(const char* path, int flags, unsigned wait_milliseconds)
    : descriptor_(OpenWaiting(path, flags, wait_milliseconds))
{
}

HeldFile::~HeldFile()
{
    if (descriptor_ >= 0)
    {
        close(descriptor_);
    }
}

int HeldFile::Descriptor() const
{
    return descriptor_;
}

bool CountGuess(int descriptor, uint32_t* wrong_before)
{
    char text[CountTextSize + 1];
    const ssize_t length = read(descriptor, text, CountTextSize);
    *wrong_before = length > 0 ? ParseCount(text, static_cast<size_t>(length), nullptr) : 0;
    return WriteCount(descriptor, CountedBeforeCheck(*wrong_before));
}

bool WriteCount(int descriptor, uint32_t count)
{
    char text[CountTextSize];
    const size_t length = FormatCount(count, text);
    // Written before it is shortened, so a killed run never leaves an empty count.
    return lseek(descriptor, 0, SEEK_SET) == 0 &&
           write(descriptor, text, length) == static_cast<ssize_t>(length) &&
           ftruncate(descriptor, static_cast<off_t>(length)) == 0;
}

} // namespace FeatherOS::User::Auth
