#ifndef FEATHEROS_USER_DESKTOP_SESSION_GATE_H
#define FEATHEROS_USER_DESKTOP_SESSION_GATE_H

#include <stddef.h>
#include <stdint.h>

#include <string>
#include <vector>

namespace FeatherOS::Desktop::Session
{

// The gate (design 1.2, D3): `desktop` starts a granted program with the read end of a pipe as
// descriptor 3 and `FEATHER_GATE=<descriptor>:<desktop's process>`, and closes the write end once
// the compositor has the grant. The program calls PassGate first, so its first message is never
// earlier than its grant. A variable that names another parent than the program's own is a stale
// one, inherited from a program that was a gated app itself: nothing is read or closed for it.
constexpr char GateVariable[] = "FEATHER_GATE";
constexpr int GateTimeoutMs = 5000;

enum class GateResult : uint8_t
{
    None,     // no variable: the program was not started through a gate
    Passed,   // the pipe was read to its end and closed
    TimedOut, // the write end stayed open for the whole time; the pipe is closed
    Invalid,  // a bad value or a descriptor that is not the read end of a pipe; nothing was closed
    Stale,    // the process in the value is not this program's parent; nothing was read or closed
};

// What the pipe carried (M44 D2, D3): the note, and the documents' names, whose descriptors are
// FirstDocumentDescriptor and up, in the same order; the gate itself is the descriptor after them.
// The pipe holds the number of documents in one byte, then a two-byte little-endian length and the
// bytes of the note, then the same for each document. Anything that does not parse, or whose count
// does not match the gate's number, gives no note and no document; the descriptors the count names
// are closed, and none that it does not. Every descriptor below the gate is marked close-on-exec
// as soon as the value parses, so the program's own children never inherit a document.
constexpr int FirstDocumentDescriptor = 3;

struct GateLaunch
{
    std::string note;
    std::vector<std::string> documents;
};

std::string EncodeGatePayload(const GateLaunch& launch);
bool ParseGatePayload(const char* bytes, size_t size, GateLaunch* launch);

// Empty until PassGate has read a gate that carried something.
const GateLaunch& LaunchedWith();
void SetLaunchedWith(GateLaunch launch);

// Takes the variable out of the environment in every case, so nothing the program starts sees it.
GateResult PassGate(int timeout_ms = GateTimeoutMs);

std::string GateValue(int descriptor, long desktop);

// What the kernel takes of a program's environment (`MaximumEnvironmentSize`,
// `MaximumEnvironmentVariables`, as the C library checks them): each variable is NAME=value and
// the block ends with one more byte.
constexpr size_t MaxEnvironmentBytes = 16384;
constexpr size_t MaxEnvironmentVariables = 128;
bool EnvironmentFits(const std::vector<std::string>& variables);
// Drops variables from the end, never the first, until the rest fits; returns how many went.
// False when the first alone does not fit.
bool FitEnvironment(std::vector<std::string>* variables, size_t* dropped);

} // namespace FeatherOS::Desktop::Session

#endif
