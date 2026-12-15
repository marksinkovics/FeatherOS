#ifndef FEATHEROS_USER_TRANSFER_RATE_H
#define FEATHEROS_USER_TRANSFER_RATE_H

#include <stddef.h>
#include <stdint.h>

namespace FeatherOS::User
{

// "<bytes> bytes in <s> s, <r> MB/s, <r> Mb/s", with two rounded decimals and decimal
// megabytes; rates over no time are 0. Returns snprintf's result.
int FormatTransfer(uint64_t bytes, uint64_t microseconds, char* buffer, size_t size);

} // namespace FeatherOS::User

#endif
