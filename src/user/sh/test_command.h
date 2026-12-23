#ifndef FEATHEROS_USER_SH_TEST_COMMAND_H
#define FEATHEROS_USER_SH_TEST_COMMAND_H

#include <string>
#include <vector>

namespace FeatherOS::User::Sh
{

// The expression of test or [ ], without the command name and the closing "]". Returns 0 for
// true, 1 for false and 2 for a malformed expression, with error set.
int EvaluateTest(const std::vector<std::string>& arguments, std::string* error);

} // namespace FeatherOS::User::Sh

#endif
