#ifndef FEATHEROS_USER_UI_ERROR_TEXT_H
#define FEATHEROS_USER_UI_ERROR_TEXT_H

#include "document.h"

#include <stdint.h>

#include <string>

namespace FeatherOS::UI
{

// The failures a user can cause (M45 D21).
enum class ErrorKind : uint8_t
{
    NoSpace,
    ReadOnly,
    NotPermitted,
    NotFound,
    Busy,
    NameTooLong,
    TooLarge,
    InputOutput,
    NotAFile,
    Damaged,
    Failed,
};

// Neither ends in a full stop, and neither holds a name.
struct ErrorText
{
    const char* title;
    const char* sentence;
};

ErrorText DescribeError(ErrorKind kind);
ErrorKind KindOfErrno(int error);
// Error::None is not a failure and maps to Failed.
ErrorKind KindOfDocumentError(Document::Error error);
// How a program ended: `status` is its exit status, or 128 plus the signal.
std::string EndText(uint32_t status);

} // namespace FeatherOS::UI

#endif
