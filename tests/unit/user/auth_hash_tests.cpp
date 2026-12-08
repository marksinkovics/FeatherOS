#include <catch2/catch_test_macros.hpp>

#include "user/auth/sha256.h"

#include <algorithm>
#include <cstring>
#include <new>
#include <string>

namespace
{

using namespace FeatherOS::User::Auth;

std::string Hex(const uint8_t* data, size_t length)
{
    static constexpr char Digits[] = "0123456789abcdef";
    std::string text;
    for (size_t index = 0; index < length; ++index)
    {
        text += Digits[data[index] >> 4];
        text += Digits[data[index] & 15];
    }
    return text;
}

const uint8_t* Bytes(const std::string& text)
{
    return reinterpret_cast<const uint8_t*>(text.data());
}

std::string Sha(const std::string& message)
{
    Sha256 hash;
    hash.Update(Bytes(message), message.size());
    uint8_t digest[Sha256DigestSize];
    hash.Finish(digest);
    return Hex(digest, sizeof(digest));
}

std::string Pbkdf2(const std::string& password, const std::string& salt, uint32_t iterations,
                   size_t length)
{
    std::string out(length, '\0');
    REQUIRE(Pbkdf2HmacSha256(Bytes(password), password.size(), Bytes(salt), salt.size(), iterations,
                             reinterpret_cast<uint8_t*>(out.data()), length));
    return Hex(Bytes(out), out.size());
}

} // namespace

// Oracle for every expected value: Python's hashlib (sha256, hmac, pbkdf2_hmac), and RFC 7914
// section 11 for the first two PBKDF2 vectors.
TEST_CASE("SHA-256 matches the FIPS 180 vectors", "[auth]")
{
    REQUIRE(Sha("") == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    REQUIRE(Sha("abc") == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    REQUIRE(Sha("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq") ==
            "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
    REQUIRE(Sha(std::string(1000000, 'a')) ==
            "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
}

TEST_CASE("SHA-256 pads across the block boundary", "[auth]")
{
    // 55 bytes fit with the length in one block, 56 need a second one.
    REQUIRE(Sha(std::string(55, 'a')) ==
            "9f4390f8d30c2dd92ec9f095b65e2b9ae9b0a925a5258e241c9f1e910f734318");
    REQUIRE(Sha(std::string(56, 'a')) ==
            "b35439a4ac6f0948b6d6f9e3c6af0f5f590ce20f1bde7090ef7970686ec6738a");
    REQUIRE(Sha(std::string(64, 'a')) ==
            "ffe054fe7ae0cb6dc65c3af9b61d5209f439851db43d0ba5997337df154668eb");
}

TEST_CASE("SHA-256 gives the same digest in pieces", "[auth]")
{
    const std::string message(1000, 'q');
    Sha256 hash;
    for (size_t at = 0; at < message.size(); at += 7)
    {
        hash.Update(Bytes(message) + at, std::min<size_t>(7, message.size() - at));
    }
    uint8_t digest[Sha256DigestSize];
    hash.Finish(digest);
    REQUIRE(Hex(digest, sizeof(digest)) == Sha(message));
}

TEST_CASE("HMAC-SHA-256 matches the oracle, with a short and a long key", "[auth]")
{
    uint8_t digest[Sha256DigestSize];
    const std::string key = "key";
    const std::string message = "The quick brown fox jumps over the lazy dog";
    HmacSha256(Bytes(key), key.size(), Bytes(message), message.size(), digest);
    REQUIRE(Hex(digest, sizeof(digest)) ==
            "f7bc83f430538424b13298e6aa6fb143ef4d59a14946175997479dbc2d1a3cd8");

    const std::string long_key(100, 'k');
    const std::string long_message(65, 'm');
    HmacSha256(Bytes(long_key), long_key.size(), Bytes(long_message), long_message.size(), digest);
    REQUIRE(Hex(digest, sizeof(digest)) ==
            "95bf6621be067b8b36349b21a071c011623084c9431676c3030a902e53291740");
}

TEST_CASE("PBKDF2-HMAC-SHA256 matches RFC 7914 section 11", "[auth]")
{
    REQUIRE(Pbkdf2("passwd", "salt", 1, 64) ==
            "55ac046e56e3089fec1691c22544b605f94185216dde0465e68b9d57c20dacbc"
            "49ca9cccf179b645991664b39d77ef317c71b845b1e30bd509112041d3a19783");
    REQUIRE(Pbkdf2("Password", "NaCl", 80000, 64) ==
            "4ddcd8f60b98be21830cee5ef22701f9641a4418d04c0414aeff08876b34ab56"
            "a1d425a1225833549adb841b51c9b3176a272bdebba1d078478f62b397f33c8d");
}

TEST_CASE("PBKDF2-HMAC-SHA256 matches hashlib for the shapes the files use", "[auth]")
{
    const std::string salt("\x00\x01\x02\x03\x04\x05\x06\x07\x08\x09\x0a\x0b\x0c\x0d\x0e\x0f", 16);
    REQUIRE(Pbkdf2("hunter2", salt, 1000, 32) ==
            "f5550e89119f593cd3662c6d7da5bd3f7a90e25cd2dc221f58a6166c772753d3");
    REQUIRE(Pbkdf2("", salt, 3, 32) ==
            "f826e75fcd86ff4fd3471c1737c7cfe3313fd8c73d9487f14f5225e9897dfb83");
    REQUIRE(Pbkdf2(std::string(100, 'x'), salt, 2, 32) ==
            "37f9dc085e56c79aa9d4e1a6f60003558f6690cfd5b48273d0d00e5c3ef0f645");
    // 70 bytes take three blocks, the last one partial.
    REQUIRE(Pbkdf2("pw", salt, 2, 70) ==
            "caabf3c21ad71127580ffda18b97f0dcde5d380e4ce1d9cafb5adfc0e2f5fa03"
            "f4f3eaa6b990f7447404d53928e879c9c1bcc73539a7b2f280df69ba7eae3f67a1b182fe7d71");
    const std::string binary_salt("\x00\x11\x22\x33\x44\x55\x66\x77\x88\x99\xaa\xbb\xcc\xdd\xee\xff",
                                  16);
    REQUIRE(Pbkdf2("secret", binary_salt, 10000, 32) ==
            "59171411b5aeefff64a9d8b33b2b4fee2d5ba877e0d31e8e9466b67850a35d51");
}

TEST_CASE("PBKDF2 refuses what it cannot do", "[auth]")
{
    uint8_t out[32];
    const uint8_t salt[16] = {};
    REQUIRE_FALSE(Pbkdf2HmacSha256(salt, 1, salt, sizeof(salt), 0, out, sizeof(out)));
    uint8_t long_salt[65] = {};
    REQUIRE_FALSE(Pbkdf2HmacSha256(salt, 1, long_salt, sizeof(long_salt), 1, out, sizeof(out)));
}

TEST_CASE("SecureZero clears the buffer", "[auth]")
{
    uint8_t secret[5] = {1, 2, 3, 4, 5};
    SecureZero(secret, sizeof(secret));
    for (uint8_t byte : secret)
    {
        REQUIRE(byte == 0);
    }
}

TEST_CASE("a finished hash holds nothing of its message", "[auth]")
{
    alignas(Sha256) unsigned char storage[sizeof(Sha256)];
    std::memset(storage, 0xaa, sizeof(storage));
    Sha256* hash = new (storage) Sha256;
    const std::string message = "secret";
    hash->Update(Bytes(message), message.size());
    uint8_t digest[Sha256DigestSize];
    hash->Finish(digest);
    REQUIRE(Hex(digest, sizeof(digest)) == Sha(message));
    for (const unsigned char byte : storage)
    {
        REQUIRE(byte == 0);
    }
    hash->~Sha256();
}
