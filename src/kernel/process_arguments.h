#ifndef FEATHEROS_PROCESS_ARGUMENTS_H
#define FEATHEROS_PROCESS_ARGUMENTS_H

#include "user/process.h"

#include <stddef.h>
#include <stdint.h>

namespace FeatherOS::Process
{

// Fills arguments from command_line for a block mapped at user_address: copies the line, splits
// it at spaces, and points argument_values at user addresses inside argument_storage. Other
// fields are zeroed. Fails if the line is too long or has too many arguments.
bool BuildProgramArguments(const char* command_line, uint64_t user_address,
                           User::ProgramArguments* arguments);

// Copies a Spawn environment of at most size bytes into arguments. Each entry is "NAME=value"
// with a non-empty name, and an empty string ends the block. Null means an empty environment.
bool CopyEnvironment(const char* environment, size_t size, User::ProgramArguments* arguments);

// The whole environment of a set-ID program, as a block CopyEnvironment takes: the caller's is
// dropped (docs/design/security.md 5.9).
constexpr char SetIdEnvironment[] = "PATH=/bin:/sbin:/system\0";

// ProgramArguments::flags for a process whose credentials carry credential_flags.
uint64_t ProgramFlags(uint32_t credential_flags);

} // namespace FeatherOS::Process

#endif
