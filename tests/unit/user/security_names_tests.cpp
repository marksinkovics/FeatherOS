#include <catch2/catch_test_macros.hpp>

#include "user/desktop/session/registry.h"
#include "user/security_names.h"
#include "user/syscall_abi.h"

#include <string>

namespace
{

using namespace FeatherOS::User;

const char* const Names[] = {"identity",   "elevate",    "signal",     "mount",
                             "net-admin",  "net-client", "net-server", "time",
                             "power",      "seat",       "service",    "ipc"};

bool Rights(const std::string& text, uint64_t* rights)
{
    return ParseRights(text.data(), text.size(), rights);
}

bool View(const std::string& text)
{
    return ValidView(text.data(), text.size());
}

} // namespace

TEST_CASE("session.names: each right's name is its bit, in the order of the design", "[session]")
{
    REQUIRE(sizeof(Names) / sizeof(Names[0]) == RightCount);
    uint64_t all = 0;
    for (uint64_t bit = 0; bit < RightCount; ++bit)
    {
        INFO(Names[bit]);
        REQUIRE(std::string(RightName(bit)) == Names[bit]);
        uint64_t rights = 0;
        REQUIRE(Rights(Names[bit], &rights));
        REQUIRE(rights == 1ULL << bit);
        all |= rights;
    }
    REQUIRE(all == RightsAll);
    REQUIRE(RightName(RightCount) == nullptr);
    REQUIRE(RightIdentity == 1ULL << 0);
    REQUIRE(RightIpc == 1ULL << 11);
}

TEST_CASE("session.names: rights lists", "[session]")
{
    uint64_t rights = 42;
    REQUIRE(Rights("all", &rights));
    REQUIRE(rights == RightsAll);
    REQUIRE(Rights("none", &rights));
    REQUIRE(rights == 0);
    REQUIRE(Rights("signal,ipc,signal", &rights));
    REQUIRE(rights == (RightSignal | RightIpc));

    for (const char* bad : {"", ",", "signal,", ",signal", "signal,,ipc", "all,signal", "none,ipc",
                            "signal ipc", "Signal", "signa", "signall", "everything"})
    {
        INFO(bad);
        rights = 42;
        REQUIRE_FALSE(Rights(bad, &rights));
        REQUIRE(rights == 42);
    }
}

TEST_CASE("session.names: the registry and init read the same table", "[session]")
{
    using namespace FeatherOS::Desktop::Session;
    REQUIRE(sizeof(AppEntry::rights) == sizeof(uint64_t));
    AppEntry entry;
    std::string why;
    for (uint64_t bit = 0; bit < RightCount; ++bit)
    {
        INFO(Names[bit]);
        REQUIRE(ParseAppEntry("a", std::string("name=A\ncommand=/x\nrights=") + Names[bit] + "\n",
                              &entry, &why));
        REQUIRE(entry.rights == 1ULL << bit);
    }
}

TEST_CASE("session.names: the view grammar", "[session]")
{
    REQUIRE(View(""));
    REQUIRE(View("/system:rx"));
    REQUIRE(View("/a:r,/b:w,/c:x,/d:rwx,/e:xwr"));
    REQUIRE(View("/home/feather/Library/app:rw"));

    for (const char* bad : {"/home", "home:r", ":r", "/home:", "/home:rwxr", "/home:rr", "/home:q",
                            "/home:R", "/home/../etc:r", "/..:r", "/a:r,", ",/a:r", "/a:r,,/b:r"})
    {
        INFO(bad);
        REQUIRE_FALSE(View(bad));
    }
}

TEST_CASE("session.names: a view has at most MaximumViewEntries entries", "[session]")
{
    REQUIRE(MaximumViewEntries == 16);
    std::string view;
    for (uint32_t count = 1; count <= MaximumViewEntries + 1; ++count)
    {
        view += (count > 1 ? ",/p" : "/p") + std::to_string(count) + ":r";
        INFO(count);
        REQUIRE(View(view) == (count <= MaximumViewEntries));
    }
}

TEST_CASE("session.names: the rights mask is 64 bits wide", "[session]")
{
    static_assert(sizeof(RightsAll) == sizeof(uint64_t));
    REQUIRE(RightsAll == (1ULL << RightCount) - 1);
    REQUIRE((RightsAll & (1ULL << RightCount)) == 0);
}
