#ifndef FEATHEROS_USER_AUTH_TERMINAL_PROMPT_H
#define FEATHEROS_USER_AUTH_TERMINAL_PROMPT_H

#include <stddef.h>

// Password prompts and lines, for `login`, `passwd`, `sudo` and `su`.
namespace FeatherOS::User::Auth
{

enum class Prompted
{
    Done,
    // The line was longer than the buffer; the rest of it is read and dropped, the buffer cleared.
    TooLong,
    // End of input, an error, or the terminal's modes could not be set.
    Closed,
};

// Writes the prompt to standard error, reads a line (without its newline, NUL-terminated, at most
// capacity - 1 bytes) with canonical input, signals and the echo as asked, then drops what is
// typed ahead. A silent prompt puts the modes it found back afterwards, and also when SIGINT or
// SIGTERM ends the program during it, so a killed prompt never leaves the echo off.
Prompted PromptLine(const char* prompt, bool echo, char* buffer, size_t capacity, size_t* length);

// The same on another terminal descriptor, with the prompt written to output.
Prompted PromptLineOn(int input, int output, const char* prompt, bool echo, char* buffer,
                      size_t capacity, size_t* length);

// -S: a line of standard input, taken byte by byte so nothing past it is consumed, with no prompt
// and no change to any terminal. False at the end of input, or for a line past capacity - 1 bytes.
bool ReadInputLine(char* buffer, size_t capacity, size_t* length);

} // namespace FeatherOS::User::Auth

#endif
