#include <catch2/catch_test_macros.hpp>

#include "libc/identity.h"

#include <cstdint>
#include <cstring>

namespace
{

namespace User = FeatherOS::User;
namespace LibC = FeatherOS::LibC;

User::ProcessCredentials WithGroups(uint32_t count)
{
    User::ProcessCredentials credentials = {};
    credentials.group_count = count;
    for (uint32_t index = 0; index < User::MaximumGroups; ++index)
    {
        credentials.groups[index] = 10 + index;
    }
    return credentials;
}

} // namespace

TEST_CASE("issetugid is the arguments page's set-id flag", "[libc][identity]")
{
    User::ProgramArguments page;
    std::memset(&page, 0, sizeof(page));
    CHECK_FALSE(LibC::ProgramIsSetId(&page));
    page.flags = User::ProgramSetId;
    CHECK(LibC::ProgramIsSetId(&page));
    page.flags = ~User::ProgramSetId;
    CHECK_FALSE(LibC::ProgramIsSetId(&page));
    page.flags = ~0ULL;
    CHECK(LibC::ProgramIsSetId(&page));
    CHECK_FALSE(LibC::ProgramIsSetId(nullptr));
}

TEST_CASE("getgroups counts, stores and refuses a list too small", "[libc][identity]")
{
    uint32_t list[8];
    std::memset(list, 0xFF, sizeof(list));

    const User::ProcessCredentials none = WithGroups(0);
    CHECK(LibC::CopyGroups(none, 0, nullptr) == 0);
    CHECK(LibC::CopyGroups(none, 8, list) == 0);
    CHECK(list[0] == 0xFFFFFFFF);

    const User::ProcessCredentials three = WithGroups(3);
    CHECK(LibC::CopyGroups(three, 0, nullptr) == 3);
    CHECK(LibC::CopyGroups(three, 2, list) == -1);
    CHECK(list[0] == 0xFFFFFFFF);
    CHECK(LibC::CopyGroups(three, -1, list) == -1);
    CHECK(LibC::CopyGroups(three, 3, list) == 3);
    CHECK(list[0] == 10);
    CHECK(list[2] == 12);
    CHECK(list[3] == 0xFFFFFFFF);
    CHECK(LibC::CopyGroups(three, 8, list) == 3);

    // A count past the maximum, which the kernel never stores, is cut.
    const User::ProcessCredentials wild = WithGroups(100);
    CHECK(LibC::CopyGroups(wild, 0, nullptr) == static_cast<int>(User::MaximumGroups));
}

TEST_CASE("setuid asks the kernel for POSIX's setuid and never for a keep", "[libc][identity]")
{
    uint64_t real = 0;
    CHECK(LibC::PosixSetArguments(1000, &real));
    CHECK(real == (User::SetIdsPosix | 1000));
    CHECK(LibC::PosixSetArguments(0, &real));
    CHECK(real == User::SetIdsPosix);
    real = 5;
    CHECK_FALSE(LibC::PosixSetArguments(User::KeepId, &real));
    CHECK(real == 5);
    // The mode bit is above every id, so no id can be taken for it.
    CHECK((User::SetIdsPosix & 0xFFFFFFFFULL) == 0);
}
