#ifndef FEATHEROS_USER_AUTH_HELD_FILE_H
#define FEATHEROS_USER_AUTH_HELD_FILE_H

#include <signal.h>
#include <stdint.h>

// How `passwd`, `sudo` and `su` hold a file others wait for (docs/design/security.md 5.9): while a
// file of /tmp/.auth or shadow is open they block SIGTSTP, SIGTTIN and SIGTTOU, so no key stops one
// that others wait for. Nothing reads or writes a terminal meanwhile.
namespace FeatherOS::User::Auth
{

class StopSignalBlock
{
public:
    StopSignalBlock();
    ~StopSignalBlock();
    StopSignalBlock(const StopSignalBlock&) = delete;
    StopSignalBlock& operator=(const StopSignalBlock&) = delete;

private:
    sigset_t previous_;
};

// OpenWaiting with the stop signals blocked from before the open until after the close.
class HeldFile
{
public:
    HeldFile(const char* path, int flags, unsigned wait_milliseconds);
    ~HeldFile();
    HeldFile(const HeldFile&) = delete;
    HeldFile& operator=(const HeldFile&) = delete;

    // Below 0 if the open failed, with errno from it.
    int Descriptor() const;

private:
    StopSignalBlock block_;
    int descriptor_;
};

// Counts a guess in the open count file before it is checked: *wrong_before is what the file held.
bool CountGuess(int descriptor, uint32_t* wrong_before);
bool WriteCount(int descriptor, uint32_t count);

} // namespace FeatherOS::User::Auth

#endif
