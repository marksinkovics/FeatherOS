#ifndef FEATHEROS_USER_WINTEST_HOSTILE_H
#define FEATHEROS_USER_WINTEST_HOSTILE_H

namespace FeatherOS::Wintest
{

// The robustness modes of wintest (M39 design 4 and 8, T14): clients that misbehave on purpose,
// talking to the compositor through their own socket code where the client library refuses.
bool IsHostileMode(const char* flag);

// Runs the mode argv[1] names with the arguments after it and returns the exit status.
int RunHostile(int argc, char** argv);

extern const char HostileHelp[];

} // namespace FeatherOS::Wintest

#endif
