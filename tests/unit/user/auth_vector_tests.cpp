#include <catch2/catch_test_macros.hpp>

#include "user/auth/sha256.h"

#include <fstream>
#include <sstream>
#include <string>

namespace
{

using namespace FeatherOS::User::Auth;

std::string Hex(const uint8_t* bytes, size_t length)
{
    std::string text;
    for (size_t index = 0; index < length; ++index)
    {
        text += "0123456789abcdef"[bytes[index] >> 4];
        text += "0123456789abcdef"[bytes[index] & 15];
    }
    return text;
}

std::string Hmac(const std::string& key, const std::string& message)
{
    uint8_t digest[Sha256DigestSize];
    HmacSha256(reinterpret_cast<const uint8_t*>(key.data()), key.size(),
               reinterpret_cast<const uint8_t*>(message.data()), message.size(), digest);
    return Hex(digest, sizeof(digest));
}

} // namespace

TEST_CASE("HMAC-SHA-256 matches RFC 4231", "[auth]")
{
    REQUIRE(Hmac(std::string(20, '\x0b'), "Hi There") ==
            "b0344c61d8db38535ca8afceaf0bf12b881dc200c9833da726e9376c2e32cff7");
    REQUIRE(Hmac("Jefe", "what do ya want for nothing?") ==
            "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843");
    REQUIRE(Hmac(std::string(20, '\xaa'), std::string(50, '\xdd')) ==
            "773ea91e36800e46854db8ebd09181a72959098b3ef8c122d9635514ced565fe");
    std::string counting;
    for (char byte = 1; byte <= 25; ++byte)
    {
        counting += byte;
    }
    REQUIRE(Hmac(counting, std::string(50, '\xcd')) ==
            "82558a389a443c0ea4cc819899f2083a85f0faa3e578f8077a2e3ff46729665b");
    // Case 5 publishes the first 128 bits only.
    REQUIRE(Hmac(std::string(20, '\x0c'), "Test With Truncation").substr(0, 32) ==
            "a3b6167473100ee06e0c796c2955552b");
    REQUIRE(Hmac(std::string(131, '\xaa'),
                 "Test Using Larger Than Block-Size Key - Hash Key First") ==
            "60e431591ee0b67f0d8a26aacbf5b77f8e0bc6213728c5140546040f0ee37f54");
    REQUIRE(Hmac(std::string(131, '\xaa'),
                 "This is a test using a larger than block-size key and a larger than "
                 "block-size data. The key needs to be hashed before being used by the HMAC "
                 "algorithm.") == "9b09ffa71b942fcb27635fbcd5b0e944bfdc63644f0713938a7f51535c3a35e2");
}

TEST_CASE("lengths 0 to 130 and long passwords match hashlib's table", "[auth]")
{
    // Written by auth_hash_vectors.py beside the table.
    std::ifstream file(std::string(FEATHEROS_TREE_DIRECTORY) + "/auth_hash_vectors.txt");
    REQUIRE(file.good());
    uint8_t salt[16];
    for (uint8_t index = 0; index < 16; ++index)
    {
        salt[index] = index;
    }
    size_t hashes = 0;
    size_t keys = 0;
    std::string kind;
    size_t length = 0;
    while (file >> kind >> length)
    {
        CAPTURE(kind, length);
        std::string input(length, '\0');
        uint8_t out[32];
        std::string expected;
        if (kind == "sha256")
        {
            for (size_t index = 0; index < length; ++index)
            {
                input[index] = static_cast<char>(index);
            }
            Sha256 hash;
            hash.Update(reinterpret_cast<const uint8_t*>(input.data()), length);
            hash.Finish(out);
            ++hashes;
        }
        else
        {
            for (size_t index = 0; index < length; ++index)
            {
                input[index] = static_cast<char>('a' + index % 26);
            }
            uint32_t iterations = 0;
            file >> iterations;
            REQUIRE(Pbkdf2HmacSha256(reinterpret_cast<const uint8_t*>(input.data()), length, salt,
                                     sizeof(salt), iterations, out, sizeof(out)));
            ++keys;
        }
        file >> expected;
        REQUIRE(Hex(out, sizeof(out)) == expected);
    }
    REQUIRE(hashes == 131);
    REQUIRE(keys == 4);
}
