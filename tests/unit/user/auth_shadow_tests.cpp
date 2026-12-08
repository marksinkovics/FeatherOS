#include <catch2/catch_test_macros.hpp>

#include "user/auth/attempts.h"
#include "user/auth/shadow.h"

#include <string>

namespace
{

using namespace FeatherOS::User::Auth;

const uint8_t Salt[SaltSize] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15};
// hashlib.pbkdf2_hmac("sha256", b"hunter2", bytes(range(16)), 1000)
const char Hunter2[] = "$fp1$1000$000102030405060708090a0b0c0d0e0f$"
                       "f5550e89119f593cd3662c6d7da5bd3f7a90e25cd2dc221f58a6166c772753d3";

Check Verdict(const std::string& stored, const std::string& password)
{
    return CheckPassword(stored.c_str(), password.data(), password.size());
}

} // namespace

TEST_CASE("a hash is made in the stored format and checks", "[auth]")
{
    char hash[MaximumHashTextLength + 1];
    REQUIRE(MakeHash("hunter2", 7, Salt, 1000, hash));
    REQUIRE(std::string(hash) == Hunter2);
    REQUIRE(Verdict(hash, "hunter2") == Check::Match);
    REQUIRE(Verdict(hash, "hunter3") == Check::Mismatch);
    REQUIRE(Verdict(hash, "") == Check::Mismatch);
    REQUIRE(Verdict(hash, "hunter2 ") == Check::Mismatch);
    REQUIRE(Verdict(hash, std::string(MaximumPasswordLength + 1, 'x')) == Check::Mismatch);
}

TEST_CASE("an empty password is a password when the hash says so", "[auth]")
{
    char hash[MaximumHashTextLength + 1];
    REQUIRE(MakeHash("", 0, Salt, 3, hash));
    REQUIRE(Verdict(hash, "") == Check::Match);
    REQUIRE(Verdict(hash, "x") == Check::Mismatch);
}

TEST_CASE("an empty hash is no password and a star is no login", "[auth]")
{
    REQUIRE(Verdict("", "anything") == Check::NoPassword);
    REQUIRE(Verdict("*", "") == Check::NoLogin);
    REQUIRE(Verdict("*", "*") == Check::NoLogin);
}

TEST_CASE("a hash of another shape is malformed", "[auth]")
{
    const std::string salt = "000102030405060708090a0b0c0d0e0f";
    const std::string digest = std::string(64, 'a');
    const std::string good = "$fp1$5$" + salt + "$" + digest;
    REQUIRE(Verdict(good, "x") == Check::Mismatch);
    for (const std::string& bad : std::initializer_list<std::string>{
             "x", "$fp2$5$" + salt + "$" + digest, "$fp1$0$" + salt + "$" + digest,
          "$fp1$05$" + salt + "$" + digest, "$fp1$1000001$" + salt + "$" + digest,
          "$fp1$99999999$" + salt + "$" + digest, "$fp1$$" + salt + "$" + digest,
          "$fp1$5$" + salt.substr(1) + "$" + digest, "$fp1$5$" + salt + "$" + digest.substr(1),
          "$fp1$5$" + salt + "$" + digest + "a", "$fp1$5$" + salt + "x" + digest,
          "$fp1$5$" + std::string(32, 'A') + "$" + digest, "$fp1$5$" + salt + "$" + digest + " "})
    {
        INFO(bad);
        REQUIRE(Verdict(bad, "x") == Check::Malformed);
    }
}

TEST_CASE("MakeHash refuses a count outside 1 to the maximum", "[auth]")
{
    char hash[MaximumHashTextLength + 1];
    REQUIRE_FALSE(MakeHash("x", 1, Salt, 0, hash));
    REQUIRE_FALSE(MakeHash("x", 1, Salt, MaximumIterations + 1, hash));
    REQUIRE(MakeHash("x", 1, Salt, 1, hash));
    REQUIRE(std::string(hash).rfind("$fp1$1$", 0) == 0);
    REQUIRE_FALSE(MakeHash("x", MaximumPasswordLength + 1, Salt, 1, hash));
}

TEST_CASE("shadow lines parse, with their limits", "[auth]")
{
    const std::string text = std::string("root:*\nfeather:") + Hunter2 +
                             "\nnopass:\n_dhcp:*\n";
    ShadowEntry entry;
    REQUIRE(FindShadowByName(text.data(), text.size(), "feather", &entry));
    REQUIRE(std::string(entry.hash) == Hunter2);
    REQUIRE(FindShadowByName(text.data(), text.size(), "root", &entry));
    REQUIRE(std::string(entry.hash) == "*");
    REQUIRE(FindShadowByName(text.data(), text.size(), "nopass", &entry));
    REQUIRE(std::string(entry.hash).empty());
    REQUIRE_FALSE(FindShadowByName(text.data(), text.size(), "alice", &entry));

    for (const char* bad : {"root\n", "Root:*\n", "root:*:\n", "root:x\n", "root:$fp1$1$00\n",
                            "root:*\n:*\n"})
    {
        INFO(bad);
        const char* cursor = bad;
        size_t lines = 0;
        Next result = Next::Entry;
        while (result == Next::Entry)
        {
            result = NextShadow(&cursor, bad + std::string(bad).size(), &lines, &entry);
        }
        REQUIRE(result == Next::Malformed);
    }
}

TEST_CASE("only 64 lines of shadow are read", "[auth]")
{
    std::string text;
    for (int index = 0; index < 64; ++index)
    {
        text += "u" + std::to_string(index) + ":*\n";
    }
    ShadowEntry entry;
    REQUIRE(FindShadowByName(text.data(), text.size(), "u63", &entry));
    text += "late:*\n";
    REQUIRE_FALSE(FindShadowByName(text.data(), text.size(), "late", &entry));
    const char* cursor = text.data();
    size_t lines = 0;
    Next result = Next::Entry;
    while (result == Next::Entry)
    {
        result = NextShadow(&cursor, text.data() + text.size(), &lines, &entry);
    }
    REQUIRE(result == Next::TooMany);
}

TEST_CASE("the wait before a guess grows with the wrong ones", "[auth]")
{
    REQUIRE(DelayBefore(0) == 0);
    REQUIRE(DelayBefore(1) == 1);
    REQUIRE(DelayBefore(2) == 2);
    REQUIRE(DelayBefore(3) == 4);
    REQUIRE(DelayBefore(4) == 8);
    REQUIRE(DelayBefore(5) == 16);
    REQUIRE(DelayBefore(6) == 30);
    REQUIRE(DelayBefore(7) == 30);
    REQUIRE(DelayBefore(0xffffffffu) == 30);
}

TEST_CASE("a guess is counted before it is checked", "[auth]")
{
    uint32_t stored = 0;
    stored = CountedBeforeCheck(stored);
    REQUIRE(stored == 1);
    // A killed guess leaves the count where it was written: the next one waits.
    REQUIRE(DelayBefore(stored) == 1);
    REQUIRE(CountedBeforeCheck(0xffffffffu) == 0xffffffffu);
}

TEST_CASE("the counter file reads and writes", "[auth]")
{
    char text[CountTextSize];
    REQUIRE(std::string(text, FormatCount(0, text)) == "0\n");
    REQUIRE(std::string(text, FormatCount(4294967295u, text)) == "4294967295\n");
    bool valid = false;
    REQUIRE(ParseCount("7\n", 2, &valid) == 7);
    REQUIRE(valid);
    REQUIRE(ParseCount("12", 2, &valid) == 12);
    REQUIRE(valid);
    for (const char* bad : {"", "\n", "a", "1a", "-1", " 1", "12345678901"})
    {
        INFO(bad);
        REQUIRE(ParseCount(bad, std::string(bad).size(), &valid) == 0);
        REQUIRE_FALSE(valid);
    }
    REQUIRE(ParseCount("9999999999", 10, &valid) == 0xffffffffu);
    REQUIRE(valid);
}

namespace
{

Replace Rewrite(const std::string& text, const char* name, const char* hash, std::string* result)
{
    std::string out(MaximumShadowSize, '\0');
    size_t length = 0;
    const Replace verdict =
        ReplaceShadowHash(text.data(), text.size(), name, hash, out.data(), out.size(), &length);
    if (verdict == Replace::Done)
    {
        out.resize(length);
        *result = out;
    }
    return verdict;
}

} // namespace

TEST_CASE("passwd rewrites one line of shadow and keeps the rest", "[auth]")
{
    std::string result;
    REQUIRE(Rewrite("root:*\nfeather:\n\n_dhcp:*\n", "feather", Hunter2, &result) == Replace::Done);
    REQUIRE(result == std::string("root:*\nfeather:") + Hunter2 + "\n\n_dhcp:*\n");
    // The last line may lack its newline, and gets one.
    REQUIRE(Rewrite("root:*\nfeather:*", "feather", "", &result) == Replace::Done);
    REQUIRE(result == "root:*\nfeather:\n");
    // The first line of the name is the one that counts, as for a lookup.
    REQUIRE(Rewrite("a:*\na:*\n", "a", "", &result) == Replace::Done);
    REQUIRE(result == "a:\na:*\n");
}

TEST_CASE("passwd leaves a shadow it cannot read whole alone", "[auth]")
{
    std::string result;
    REQUIRE(Rewrite("root:*\n", "feather", "", &result) == Replace::NoUser);
    // A malformed line anywhere, even after the match, refuses.
    REQUIRE(Rewrite("feather:*\nBad Name:*\n", "feather", "", &result) == Replace::Malformed);
    REQUIRE(Rewrite("feather:$fp1$nope\n", "feather", "", &result) == Replace::Malformed);
    std::string many = "feather:*\n";
    for (size_t line = 1; line < MaximumLines; ++line)
    {
        many += "a" + std::to_string(line) + ":*\n";
    }
    REQUIRE(Rewrite(many, "feather", "", &result) == Replace::Done);
    REQUIRE(Rewrite(many + "extra:*\n", "feather", "", &result) == Replace::Malformed);
    REQUIRE(Rewrite(many + "\n", "feather", "", &result) == Replace::Malformed);
}

TEST_CASE("passwd reports an output that is too small", "[auth]")
{
    char out[8];
    size_t length = 0;
    const std::string text = "feather:*\n";
    REQUIRE(ReplaceShadowHash(text.data(), text.size(), "feather", "", out, sizeof(out),
                              &length) == Replace::TooSmall);
    REQUIRE(ReplaceShadowHash(text.data(), text.size(), "root", "", out, sizeof(out), &length) ==
            Replace::TooSmall);
}

TEST_CASE("a ticket name is the uid, a dot and a session", "[auth]")
{
    REQUIRE(IsTicketOf("1000.42", 1000));
    REQUIRE(IsTicketOf("0.1", 0));
    for (const char* other : {"1000", "1000.", "1000.0", "1000.07", "1000.4a", "100.42", "10000.42",
                              "1000.42.1", "shadow", "", ".42", "1001.42"})
    {
        INFO(other);
        REQUIRE_FALSE(IsTicketOf(other, 1000));
    }
}

TEST_CASE("a NUL in the hash field is malformed, not an empty hash", "[auth]")
{
    for (const std::string& text : {std::string("feather:\0junk\n", 14), std::string("feather:\0\n", 10),
                                    std::string("feather:*\0\n", 11)})
    {
        const char* cursor = text.data();
        size_t lines = 0;
        ShadowEntry entry;
        REQUIRE(NextShadow(&cursor, text.data() + text.size(), &lines, &entry) == Next::Malformed);
        REQUIRE_FALSE(FindShadowByName(text.data(), text.size(), "feather", &entry));
    }
}
