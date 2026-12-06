#include <catch2/catch_test_macros.hpp>

#include "user/auth/ticket.h"

#include <string>

namespace
{

using namespace FeatherOS::User::Auth;

bool Valid(const std::string& text, uint64_t now)
{
    return TicketValid(text.data(), text.size(), now);
}

} // namespace

TEST_CASE("a sudo ticket stands for five minutes", "[auth][ticket]")
{
    char text[TicketTextSize];
    const std::string ticket(text, FormatTicket(1000, text));
    CHECK(ticket == "1000\n");
    CHECK(Valid(ticket, 1000));
    CHECK(Valid(ticket, 1000 + 5 * 60 * 1000 - 1));
    CHECK_FALSE(Valid(ticket, 1000 + 5 * 60 * 1000));
    // From before a reboot.
    CHECK_FALSE(Valid(ticket, 999));
    CHECK(FormatTicket(0, text) == 2);
    CHECK(FormatTicket(UINT64_MAX, text) == TicketTextSize - 1);
    CHECK(Valid(text, UINT64_MAX));
}

TEST_CASE("a damaged ticket stands for nothing", "[auth][ticket]")
{
    for (const char* text : {"", "\n", "1000", "1000\n\n", "-1\n", "10a\n", " 10\n",
                             "99999999999999999999\n"})
    {
        INFO(text);
        CHECK_FALSE(Valid(text, 2000));
    }
}

TEST_CASE("only ticket names parse as tickets", "[auth][ticket]")
{
    uint32_t uid = 0;
    uint64_t session = 0;
    REQUIRE(ParseTicketName("1000.42", &uid, &session));
    CHECK(uid == 1000);
    CHECK(session == 42);
    REQUIRE(ParseTicketName("0.7", &uid, &session));
    CHECK(uid == 0);
    for (const char* name : {"shadow", "1000", "1000.", ".42", "1000.0", "1000.042", "01000.42",
                             "1000.42x", "1000.42.1", "4294967296.1", "1.2147483648", ".", ".."})
    {
        INFO(name);
        CHECK_FALSE(ParseTicketName(name, &uid, &session));
    }
}
