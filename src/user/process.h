#ifndef FEATHEROS_USER_PROCESS_H
#define FEATHEROS_USER_PROCESS_H

#include "syscall_abi.h"

#include <stdint.h>

namespace FeatherOS::User
{

// The whole command line Spawn takes, program path included, with its terminator; compilers and
// build tools pass long ones.
constexpr uint64_t MaximumCommandLineLength = 16384;
constexpr uint64_t MaximumArgumentCount = 128;
static_assert(MaximumCommandLineLength > MaximumPathLength, "a full path fits as an argument");
// A line typed at a terminal or written in a configuration file, with its terminator.
constexpr uint64_t MaximumConsoleLineLength = MaximumPathLength;
static_assert(MaximumConsoleLineLength <= MaximumCommandLineLength);

// ProgramArguments::flags. The process, or the program it descends from by plain Spawn, started
// through a set-id program (User::CredentialSetId).
constexpr uint64_t ProgramSetId = 1;

// Read-only block the kernel maps into each program; _start receives a pointer to it.
struct ProgramArguments
{
    uint64_t process_id;
    uint64_t test_case;
    uint64_t user_preemption_test;
    // ProgramSetId and the like; what issetugid reports.
    uint64_t flags;
    // Null-terminated console line that launched the program, including the command name.
    char command_line[MaximumCommandLineLength];
    // The command line split at spaces; argument_values[0] is the command name.
    uint64_t argument_count;
    const char* argument_values[MaximumArgumentCount];
    char argument_storage[MaximumCommandLineLength];
    // The environment the parent passed to Spawn, in the same format.
    uint64_t environment_count;
    char environment[MaximumEnvironmentSize];
};

// The kernel maps the block as this many contiguous pages.
constexpr uint64_t ProgramArgumentsPages = (sizeof(ProgramArguments) + 4095) / 4096;
static_assert(ProgramArgumentsPages == 13, "a change of size moves the user layout");

} // namespace FeatherOS::User

#endif