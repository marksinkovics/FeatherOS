#ifndef FEATHEROS_TESTS_FILES_CALLER_H
#define FEATHEROS_TESTS_FILES_CALLER_H

#include "kernel/files.h"
#include "kernel/security/credentials.h"

namespace FeatherOS::Testing
{

// The caller of tests that are not about who calls: the kernel's credentials, which pass every check.
inline const Files::Caller& Root()
{
    static const Files::Caller caller{&Security::Kernel, 0};
    return caller;
}

} // namespace FeatherOS::Testing

#endif
