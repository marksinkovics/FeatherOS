#ifndef FEATHEROS_USER_RUN_LIMITED_H
#define FEATHEROS_USER_RUN_LIMITED_H

// Runs program with argv under a page limit and waits. Returns the exit status, 128 plus the
// signal when it was killed, or 127 when it did not start (after printing why, prefixed with
// who).
namespace FeatherOS::User
{

int RunWithPageLimit(const char* who, const char* program, char* const* argv, unsigned long pages);

} // namespace FeatherOS::User

#endif
