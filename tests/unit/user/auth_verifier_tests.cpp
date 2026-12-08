#include <catch2/catch_test_macros.hpp>

#include "user/auth/verifier.h"

#include <cstring>
#include <new>
#include <random>
#include <string>
#include <vector>

namespace
{

using namespace FeatherOS::User::Auth;

const uint8_t Salt[SaltSize] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15};
// hashlib.pbkdf2_hmac("sha256", b"hunter2", bytes(range(16)), 3000)
const char Hunter2[] = "$fp1$3000$000102030405060708090a0b0c0d0e0f$"
                       "5628624a13bf004e3ad33f30c86ced3735863d667516c7c8f50ca695eb4aef8d";

const uint8_t* Bytes(const std::string& text)
{
    return reinterpret_cast<const uint8_t*>(text.data());
}

bool Start(Verifier& verifier, const std::string& hash, const std::string& password)
{
    return verifier.Start(hash.c_str(), Bytes(password), password.size());
}

// Bounded, so that a check that never ends fails instead of hanging.
Verification InSlices(Verifier& verifier, const std::vector<uint32_t>& slices)
{
    Verification verdict = Verification::Pending;
    for (size_t call = 0; call < 4000 && verdict == Verification::Pending; ++call)
    {
        verdict = verifier.Step(slices[call % slices.size()]);
    }
    return verdict;
}

// A verifier in storage the test can read.
struct Watched
{
    Watched()
    {
        std::memset(storage, 0xaa, sizeof(storage));
        verifier = new (storage) Verifier;
    }
    ~Watched()
    {
        verifier->~Verifier();
    }
    Watched(const Watched&) = delete;
    Watched& operator=(const Watched&) = delete;

    bool Zero() const
    {
        for (const unsigned char byte : storage)
        {
            if (byte != 0)
            {
                return false;
            }
        }
        return true;
    }

    alignas(Verifier) unsigned char storage[sizeof(Verifier)];
    Verifier* verifier;
};

} // namespace

TEST_CASE("a check in slices of any size gives the one-shot result", "[auth]")
{
    std::mt19937 random(1);
    std::vector<uint32_t> mixed;
    for (int index = 0; index < 64; ++index)
    {
        mixed.push_back(random() % 40);
    }
    for (const std::vector<uint32_t>& slices :
         {std::vector<uint32_t>{1}, std::vector<uint32_t>{7}, std::vector<uint32_t>{256},
          std::vector<uint32_t>{3000}, std::vector<uint32_t>{0xffffffffu}, mixed})
    {
        Verifier verifier;
        REQUIRE(Start(verifier, Hunter2, "hunter2"));
        REQUIRE(InSlices(verifier, slices) == Verification::Right);
        REQUIRE(Start(verifier, Hunter2, "hunter3"));
        REQUIRE(InSlices(verifier, slices) == Verification::Wrong);
    }
}

TEST_CASE("the verdict comes with the last iteration and only once", "[auth]")
{
    Verifier verifier;
    REQUIRE(verifier.Step(1) == Verification::Malformed);
    REQUIRE(Start(verifier, Hunter2, "hunter2"));
    REQUIRE(verifier.Step(0) == Verification::Pending);
    REQUIRE(verifier.Step(2999) == Verification::Pending);
    REQUIRE(verifier.Step(1) == Verification::Right);
    REQUIRE(verifier.Step(1) == Verification::Malformed);
}

TEST_CASE("one iteration and a password at the length bound", "[auth]")
{
    for (const size_t length : {size_t{0}, size_t{64}, size_t{65}, MaximumPasswordLength})
    {
        const std::string password(length, 'p');
        char hash[MaximumHashTextLength + 1];
        REQUIRE(MakeHash(password.data(), password.size(), Salt, 1, hash));
        Verifier verifier;
        REQUIRE(Start(verifier, hash, password));
        REQUIRE(verifier.Step(1) == Verification::Right);
    }
    Verifier verifier;
    REQUIRE(Start(verifier, Hunter2, std::string(MaximumPasswordLength + 1, 'p')));
    REQUIRE(verifier.Step(1) == Verification::Wrong);
}

TEST_CASE("an empty field takes only an empty password", "[auth]")
{
    Verifier verifier;
    REQUIRE(Start(verifier, "", ""));
    REQUIRE(verifier.Step(1) == Verification::Right);
    for (const char* password : {"a", "hunter2", " "})
    {
        REQUIRE(Start(verifier, "", password));
        REQUIRE(verifier.Step(1) == Verification::Wrong);
    }
}

TEST_CASE("a star or a hash of another shape never gives Right", "[auth]")
{
    const std::string good = Hunter2;
    const std::string salt = good.substr(10, 32);
    const std::string key = good.substr(43);
    Verifier verifier;
    for (const std::string& bad :
         {std::string("*"), std::string("x"), std::string("!"), "$fp2$3000$" + salt + "$" + key,
          "$fp1$0$" + salt + "$" + key, "$fp1$03000$" + salt + "$" + key,
          "$fp1$1000001$" + salt + "$" + key, "$fp1$$" + salt + "$" + key,
          "$fp1$3000$" + salt.substr(1) + "$" + key, "$fp1$3000$" + salt + "$" + key.substr(1),
          good + "0", "$fp1$3000$" + salt + "x" + key,
          "$fp1$3000$" + std::string(32, 'A') + "$" + key, good + " "})
    {
        CAPTURE(bad);
        // A running check is dropped with it.
        REQUIRE(Start(verifier, good, "hunter2"));
        REQUIRE_FALSE(Start(verifier, bad, "hunter2"));
        REQUIRE(verifier.Step(0xffffffffu) == Verification::Malformed);
        REQUIRE_FALSE(Start(verifier, bad, ""));
        REQUIRE(verifier.Step(0xffffffffu) == Verification::Malformed);
    }
}

TEST_CASE("no mutated hash gives Right", "[auth]")
{
    const std::string password = "hunter2";
    char good[MaximumHashTextLength + 1];
    REQUIRE(MakeHash(password.data(), password.size(), Salt, 2, good));
    const std::string alphabet = "0123456789abcdefABCDEF$*fp: \n";
    std::mt19937 random(43);
    Verifier verifier;
    size_t right = 0;
    size_t started = 0;
    for (int round = 0; round < 100000; ++round)
    {
        std::string mutant = good;
        for (unsigned change = 1 + random() % 3; change > 0; --change)
        {
            const size_t at = mutant.empty() ? 0 : random() % mutant.size();
            const char other = alphabet[random() % alphabet.size()];
            switch (random() % 4)
            {
            case 0:
                mutant.insert(at, 1, other);
                break;
            case 1:
                mutant.erase(at, 1);
                break;
            case 2:
                mutant.resize(at);
                break;
            default:
                if (at < mutant.size())
                {
                    mutant[at] = other;
                }
                break;
            }
        }
        if (mutant == good || !Start(verifier, mutant, password))
        {
            continue;
        }
        ++started;
        // A count the mutation made large is not waited for.
        right += verifier.Step(16) == Verification::Right ? 1 : 0;
    }
    REQUIRE(right == 0);
    REQUIRE(started > 1000);
}

TEST_CASE("the verdict and an abort leave the verifier zero", "[auth]")
{
    Watched watched;
    Verifier& verifier = *watched.verifier;
    REQUIRE(watched.Zero());
    for (const char* password : {"hunter2", "hunter3"})
    {
        REQUIRE(Start(verifier, Hunter2, password));
        REQUIRE_FALSE(watched.Zero());
        REQUIRE(verifier.Step(1000) == Verification::Pending);
        REQUIRE_FALSE(watched.Zero());
        REQUIRE(verifier.Step(3000) != Verification::Pending);
        REQUIRE(watched.Zero());
    }
    REQUIRE(Start(verifier, Hunter2, "hunter2"));
    REQUIRE(verifier.Step(5) == Verification::Pending);
    verifier.Abort();
    REQUIRE(watched.Zero());
    REQUIRE(verifier.Step(0xffffffffu) == Verification::Malformed);
    REQUIRE(Start(verifier, "", ""));
    REQUIRE(verifier.Step(1) == Verification::Right);
    REQUIRE(watched.Zero());
    REQUIRE(Start(verifier, Hunter2, "hunter2"));
    REQUIRE_FALSE(Start(verifier, "*", "hunter2"));
    REQUIRE(watched.Zero());
}

TEST_CASE("Equal sees every single-bit difference", "[auth]")
{
    uint8_t first[HashSize];
    uint8_t second[HashSize];
    for (size_t index = 0; index < HashSize; ++index)
    {
        first[index] = second[index] = static_cast<uint8_t>(index * 7);
    }
    REQUIRE(Equal(first, second, HashSize));
    for (size_t bit = 0; bit < HashSize * 8; ++bit)
    {
        second[bit / 8] ^= static_cast<uint8_t>(1u << (bit % 8));
        REQUIRE_FALSE(Equal(first, second, HashSize));
        second[bit / 8] ^= static_cast<uint8_t>(1u << (bit % 8));
    }
}
