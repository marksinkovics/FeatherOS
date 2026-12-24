#include "user/tls/tls_client.h"

#include <stdio.h>

// Linked when deps/mbedtls is missing.
namespace FeatherOS::User::Tls
{

Session* Session::Open(int, const char*, const Settings&, char* error, size_t error_size)
{
    snprintf(error, error_size, "this build has no TLS (deps/mbedtls was missing)");
    return nullptr;
}

void Session::Close() {}

ssize_t Session::Read(char*, size_t)
{
    return -1;
}

bool Session::Write(const char*, size_t)
{
    return false;
}

bool Session::HasPending() const
{
    return false;
}

const char* Session::Error() const
{
    return "";
}

} // namespace FeatherOS::User::Tls
