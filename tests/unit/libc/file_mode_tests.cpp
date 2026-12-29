#include <catch2/catch_test_macros.hpp>

#include "libc/file_mode.h"
#include "user/syscall_abi.h"

#include <fcntl.h>

namespace
{

namespace LibC = FeatherOS::LibC;
namespace User = FeatherOS::User;

} // namespace

TEST_CASE("open passes ModeGiven with the permission bits when it creates", "[libc][file_mode]")
{
    CHECK(LibC::OpenModeArgument(true, 0644) == (User::ModeGiven | 0644));
    CHECK(LibC::OpenModeArgument(true, 0666) == (User::ModeGiven | 0666));
    CHECK(LibC::OpenModeArgument(true, 04755) == (User::ModeGiven | 04755));
}

TEST_CASE("a mode of 0 that was given is not the kernel's 0", "[libc][file_mode]")
{
    CHECK(LibC::OpenModeArgument(true, 0) == User::ModeGiven);
    CHECK(LibC::OpenModeArgument(true, 0) != 0);
    CHECK(LibC::DirectoryModeArgument(0) == User::ModeGiven);
}

TEST_CASE("type bits of a mode are cut before the kernel sees them", "[libc][file_mode]")
{
    CHECK(LibC::OpenModeArgument(true, 0100000 | 0640) == (User::ModeGiven | 0640));
    CHECK(LibC::DirectoryModeArgument(0040000 | 0750) == (User::ModeGiven | 0750));
    CHECK(LibC::ChangeModeArgument(0100644) == 0644);
    CHECK(LibC::ChangeModeArgument(0xFFFFFFFF) == 07777);
}

TEST_CASE("open without O_CREAT reads no mode", "[libc][file_mode]")
{
    // The variadic open leaves mode at 0 then, but a stale value must not get through either.
    CHECK(LibC::OpenModeArgument(false, 0) == 0);
    CHECK(LibC::OpenModeArgument(false, 0644) == 0);
    CHECK(LibC::OpenModeArgument(false, 0xFFFFFFFF) == 0);
}

TEST_CASE("O_EXCL means OpenExclusive only with O_CREAT", "[libc][file_mode]")
{
    CHECK(LibC::CreateFlags(true, false) == User::OpenCreate);
    CHECK(LibC::CreateFlags(true, true) == (User::OpenCreate | User::OpenExclusive));
    CHECK(LibC::CreateFlags(false, true) == 0);
    CHECK(LibC::CreateFlags(false, false) == 0);
}

TEST_CASE("umask passes the low nine bits", "[libc][file_mode]")
{
    CHECK(LibC::FileMaskArgument(022) == 022);
    CHECK(LibC::FileMaskArgument(0) == 0);
    CHECK(LibC::FileMaskArgument(07777) == 0777);
    CHECK(LibC::FileMaskArgument(0xFFFFFFFF) == 0777);
}

TEST_CASE("dup3 flags replace exactly the target and honour O_CLOEXEC", "[libc][file_mode]")
{
    uint64_t flags = 0;
    CHECK(LibC::DuplicateThreeFlags(3, 5, 0, &flags));
    CHECK(flags == User::DuplicateExact);
    CHECK(LibC::DuplicateThreeFlags(3, 5, O_CLOEXEC, &flags));
    CHECK(flags == (User::DuplicateExact | User::DuplicateCloseOnExec));
    CHECK_FALSE(LibC::DuplicateThreeFlags(3, 3, 0, &flags));
    CHECK_FALSE(LibC::DuplicateThreeFlags(3, -1, 0, &flags));
    CHECK_FALSE(LibC::DuplicateThreeFlags(3, 5, O_NONBLOCK, &flags));
}

TEST_CASE("fchownat takes only AT_SYMLINK_NOFOLLOW", "[libc][file_mode]")
{
    bool no_follow = true;
    CHECK(LibC::OwnerAtFlags(0, &no_follow));
    CHECK_FALSE(no_follow);
    CHECK(LibC::OwnerAtFlags(AT_SYMLINK_NOFOLLOW, &no_follow));
    CHECK(no_follow);
    CHECK_FALSE(LibC::OwnerAtFlags(AT_SYMLINK_NOFOLLOW | 0x1000000, &no_follow));
}

TEST_CASE("st_blksize is 64 KiB for regular files and block devices, 4096 otherwise",
          "[libc][file_mode]")
{
    CHECK(LibC::PreferredBlockSize(User::ModeRegular | 0644) == 65536);
    CHECK(LibC::PreferredBlockSize(User::ModeBlockDevice | 0660) == 65536);
    CHECK(LibC::PreferredBlockSize(User::ModeDirectory | 0755) == 4096);
    CHECK(LibC::PreferredBlockSize(User::ModeFifo) == 4096);
    CHECK(LibC::PreferredBlockSize(User::ModeCharacterDevice) == 4096);
    CHECK(LibC::PreferredBlockSize(User::ModeSymbolicLink) == 4096);
}
