#include "error_text.h"

#include <errno.h>
#include <signal.h>

namespace FeatherOS::UI
{

ErrorText DescribeError(ErrorKind kind)
{
    switch (kind)
    {
    case ErrorKind::NoSpace:
        return {"Disk full", "There is not enough room on the disk"};
    case ErrorKind::ReadOnly:
        return {"Read-only disk", "This disk cannot be written to"};
    case ErrorKind::NotPermitted:
        return {"Not allowed", "You are not allowed to do that"};
    case ErrorKind::NotFound:
        return {"Not found", "The file or folder is not there"};
    case ErrorKind::Busy:
        return {"In use", "The item is in use. Try again later"};
    case ErrorKind::NameTooLong:
        return {"Name too long", "That name is too long"};
    case ErrorKind::TooLarge:
        return {"Too large", "The file is too large"};
    case ErrorKind::InputOutput:
        return {"Disk error", "The disk stopped answering"};
    case ErrorKind::NotAFile:
        return {"Not a file", "This is not a file"};
    case ErrorKind::Damaged:
        return {"Not saved", "What was written does not match; the old file is unchanged"};
    case ErrorKind::Failed:
        break;
    }
    return {"Something went wrong", "That did not work"};
}

ErrorKind KindOfErrno(int error)
{
    switch (error)
    {
    case ENOSPC:
        return ErrorKind::NoSpace;
    case EROFS:
        return ErrorKind::ReadOnly;
    case EACCES:
    case EPERM:
        return ErrorKind::NotPermitted;
    case ENOENT:
        return ErrorKind::NotFound;
    case EBUSY:
        return ErrorKind::Busy;
    case ENAMETOOLONG:
        return ErrorKind::NameTooLong;
    case EFBIG:
        return ErrorKind::TooLarge;
    case EIO:
        return ErrorKind::InputOutput;
    default:
        return ErrorKind::Failed;
    }
}

ErrorKind KindOfDocumentError(Document::Error error)
{
    switch (error)
    {
    case Document::Error::NotFound:
        return ErrorKind::NotFound;
    case Document::Error::NotPermitted:
        return ErrorKind::NotPermitted;
    case Document::Error::NotAFile:
        return ErrorKind::NotAFile;
    case Document::Error::TooLarge:
        return ErrorKind::TooLarge;
    case Document::Error::NoSpace:
        return ErrorKind::NoSpace;
    case Document::Error::ReadOnly:
        return ErrorKind::ReadOnly;
    case Document::Error::Busy:
        return ErrorKind::Busy;
    case Document::Error::Damaged:
        return ErrorKind::Damaged;
    case Document::Error::None:
    case Document::Error::Failed:
        break;
    }
    return ErrorKind::Failed;
}

std::string EndText(uint32_t status)
{
    if (status < 128)
    {
        return "It stopped with exit status " + std::to_string(status);
    }
    const int signal = static_cast<int>(status - 128);
    switch (signal)
    {
    case SIGILL:
        return "It ran an instruction that does not exist";
    case SIGABRT:
        return "It gave up after an internal error";
    case SIGBUS:
    case SIGSEGV:
        return "It used memory that it may not";
    case SIGFPE:
        return "It made an impossible calculation";
    case SIGKILL:
        return "It was killed";
    case SIGTERM:
        return "It was told to end";
    default:
        return "It was ended by signal " + std::to_string(signal);
    }
}

} // namespace FeatherOS::UI
