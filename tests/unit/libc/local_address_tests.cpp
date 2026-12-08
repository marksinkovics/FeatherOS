#include <catch2/catch_test_macros.hpp>

#include "libc/local_address.h"
#include "user/syscall_abi.h"

#include <cstring>
#include <string>

namespace
{

namespace LibC = FeatherOS::LibC;
namespace User = FeatherOS::User;

// A struct sockaddr_un as bytes: the family, then the path.
std::string Address(const std::string& path, uint16_t family = 1)
{
    std::string bytes(reinterpret_cast<const char*>(&family), sizeof(family));
    return bytes + path;
}

} // namespace

TEST_CASE("a sockaddr_un becomes a local address by the length it is given", "[local_address]")
{
    User::LocalSocketAddress result;
    const std::string name = std::string(1, '\0') + "job";
    const std::string bytes = Address(name);
    REQUIRE(LibC::ToLocalAddress(bytes.data(), bytes.size(), &result));
    REQUIRE(result.family == User::SocketFamilyLocal);
    REQUIRE(result.length == name.size());
    REQUIRE(std::string(result.name, result.length) == name);
    // Bytes past the length are not part of the name.
    std::string padded = bytes + "garbage";
    REQUIRE(LibC::ToLocalAddress(padded.data(), bytes.size(), &result));
    REQUIRE(result.length == name.size());
    // An embedded zero byte is part of the name.
    const std::string inner = Address(std::string(1, '\0') + "a" + std::string(1, '\0') + "b");
    REQUIRE(LibC::ToLocalAddress(inner.data(), inner.size(), &result));
    REQUIRE(result.length == 4);
    REQUIRE(result.name[2] == '\0');
    REQUIRE(result.name[3] == 'b');
}

TEST_CASE("a sockaddr_un without a path or beyond its size is passed on for the kernel to refuse",
          "[local_address]")
{
    User::LocalSocketAddress result;
    const std::string family_only = Address("");
    REQUIRE(LibC::ToLocalAddress(family_only.data(), family_only.size(), &result));
    REQUIRE(result.length == 0);
    REQUIRE_FALSE(LibC::ToLocalAddress(family_only.data(), 1, &result));
    REQUIRE_FALSE(LibC::ToLocalAddress(nullptr, 10, &result));
    // The whole 108-byte path, as sizeof(struct sockaddr_un) gives, is one byte too many.
    const std::string whole = Address(std::string(108, '\0'));
    REQUIRE(LibC::ToLocalAddress(whole.data(), whole.size(), &result));
    REQUIRE(result.length == 108);
    REQUIRE(result.length > User::MaximumLocalNameLength);
    // A length beyond the struct is cut at the path's size.
    std::string beyond = Address(std::string(200, 'x'));
    REQUIRE(LibC::ToLocalAddress(beyond.data(), beyond.size(), &result));
    REQUIRE(result.length == 108);
    // The longest name the kernel takes.
    const std::string longest = Address(std::string(1, '\0') + std::string(106, 'y'));
    REQUIRE(LibC::ToLocalAddress(longest.data(), longest.size(), &result));
    REQUIRE(result.length == User::MaximumLocalNameLength);
}

TEST_CASE("a local address becomes a sockaddr_un, truncated to the caller's buffer",
          "[local_address]")
{
    User::LocalSocketAddress source = {};
    source.family = 1;
    source.length = 4;
    memcpy(source.name, "\0abc", 4);
    char buffer[LibC::LocalAddressPathOffset + LibC::LocalAddressPathSize];
    memset(buffer, 'Z', sizeof(buffer));
    REQUIRE(LibC::FromLocalAddress(source, buffer, sizeof(buffer)) == 6);
    uint16_t family;
    memcpy(&family, buffer, 2);
    REQUIRE(family == 1);
    REQUIRE(std::string(buffer + 2, 4) == std::string("\0abc", 4));
    REQUIRE(buffer[6] == 'Z');
    // A buffer that is too small gets a prefix, and the size that was needed is reported.
    memset(buffer, 'Z', sizeof(buffer));
    REQUIRE(LibC::FromLocalAddress(source, buffer, 4) == 6);
    REQUIRE(buffer[3] == 'a');
    REQUIRE(buffer[4] == 'Z');
    memset(buffer, 'Z', sizeof(buffer));
    REQUIRE(LibC::FromLocalAddress(source, buffer, 1) == 6);
    REQUIRE(buffer[1] == 'Z');
    // An unnamed socket is just the family.
    source.length = 0;
    REQUIRE(LibC::FromLocalAddress(source, buffer, sizeof(buffer)) == 2);
    // A bad length from the kernel cannot overrun the path.
    source.length = 500;
    REQUIRE(LibC::FromLocalAddress(source, buffer, sizeof(buffer)) ==
            LibC::LocalAddressPathOffset + User::MaximumLocalNameLength);
}
