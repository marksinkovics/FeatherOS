#include <catch2/catch_test_macros.hpp>

#include "user/ui/error_text.h"

#include <errno.h>
#include <string>

using namespace FeatherOS::UI;

TEST_CASE("every error kind has a title and a sentence", "[ui][error-text]")
{
    for (int value = 0; value <= static_cast<int>(ErrorKind::Failed); ++value)
    {
        const ErrorText text = DescribeError(static_cast<ErrorKind>(value));
        CHECK_FALSE(std::string(text.title).empty());
        CHECK_FALSE(std::string(text.sentence).empty());
        CHECK(std::string(text.sentence).back() != '.');
    }
}

TEST_CASE("the errno values a user can cause have their own sentence", "[ui][error-text]")
{
    for (const int error : {ENOSPC, EROFS, EACCES, EPERM, ENOENT, EBUSY, ENAMETOOLONG, EFBIG, EIO})
    {
        CHECK(KindOfErrno(error) != ErrorKind::Failed);
    }
    CHECK(KindOfErrno(EINVAL) == ErrorKind::Failed);
}

TEST_CASE("every document error but None and Failed has its own kind", "[ui][error-text]")
{
    using Error = Document::Error;
    for (int value = static_cast<int>(Error::NotFound); value < static_cast<int>(Error::Failed);
         ++value)
    {
        CHECK(KindOfDocumentError(static_cast<Error>(value)) != ErrorKind::Failed);
    }
}

TEST_CASE("how a program ended is said in words", "[ui][error-text]")
{
    CHECK(EndText(3) == "It stopped with exit status 3");
    CHECK(EndText(128 + 11) == "It used memory that it may not");
    CHECK(EndText(128 + 30) == "It was ended by signal 30");
}
