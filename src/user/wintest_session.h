#ifndef FEATHEROS_USER_WINTEST_SESSION_H
#define FEATHEROS_USER_WINTEST_SESSION_H

namespace FeatherOS::Wintest
{

// The modes of wintest that look at what `desktop` gave the program it started (M42 A1c1): its
// descriptors and environment, and whether the compositor treats it as the holder of a role.
bool IsSessionMode(const char* flag);

int RunSession(int argc, char** argv);

extern const char SessionHelp[];

} // namespace FeatherOS::Wintest

#endif
