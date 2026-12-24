#include "kernel/entropy/blake2s.h"
#include "kernel/entropy/chacha20.h"
#include "kernel/entropy/csprng.h"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstdio>
#include <cstring>
#include <set>
#include <string>
#include <vector>

using namespace FeatherOS::Entropy;

namespace
{

std::string Hex(const uint8_t* bytes, size_t length)
{
    std::string text;
    char pair[3];
    for (size_t index = 0; index < length; ++index)
    {
        std::snprintf(pair, sizeof(pair), "%02x", bytes[index]);
        text += pair;
    }
    return text;
}

std::string Digest(const uint8_t* key, size_t key_length, const std::vector<uint8_t>& message,
                   size_t step)
{
    Blake2s hash(key, key_length);
    for (size_t offset = 0; offset < message.size(); offset += step)
    {
        const size_t count = std::min(step, message.size() - offset);
        hash.Update(message.data() + offset, count);
    }
    uint8_t digest[Blake2sDigestBytes];
    hash.Final(digest);
    return Hex(digest, sizeof(digest));
}

std::vector<uint8_t> Sequence(size_t count)
{
    std::vector<uint8_t> bytes(count);
    for (size_t index = 0; index < count; ++index)
    {
        bytes[index] = static_cast<uint8_t>(index);
    }
    return bytes;
}

} // namespace

TEST_CASE("chacha20: RFC 8439 2.1.1 quarter round", "[entropy][chacha20]")
{
    uint32_t a = 0x11111111;
    uint32_t b = 0x01020304;
    uint32_t c = 0x9b8d6f43;
    uint32_t d = 0x01234567;
    ChaCha20QuarterRound(&a, &b, &c, &d);
    CHECK(a == 0xea2a92f4);
    CHECK(b == 0xcb1cf8ce);
    CHECK(c == 0x4581472e);
    CHECK(d == 0x5881c4bb);
}

TEST_CASE("chacha20: RFC 8439 2.3.2 block", "[entropy][chacha20]")
{
    uint8_t key[32];
    for (uint32_t index = 0; index < 32; ++index)
    {
        key[index] = static_cast<uint8_t>(index);
    }
    const uint8_t nonce[12] = {0, 0, 0, 9, 0, 0, 0, 0x4a, 0, 0, 0, 0};
    uint8_t block[64];
    ChaCha20Block(key, 1, nonce, block);
    CHECK(Hex(block, 64) == "10f1e7e4d13b5915500fdd1fa32071c4c7d1f4c733c068030422aa9ac3d46c4e"
                            "d2826446079faa0914c2d705d98b02a2b5129cd1de164eb9cbd083e8a2503c4e");
}

TEST_CASE("blake2s: RFC 7693 and keyed vectors", "[entropy][blake2s]")
{
    const std::vector<uint8_t> abc = {'a', 'b', 'c'};
    CHECK(Digest(nullptr, 0, abc, 3) ==
          "508c5e8c327c14e2e1a72ba34eeb452f37458b209ed63a294d999b4c86675982");
    CHECK(Digest(nullptr, 0, {}, 1) ==
          "69217a3079908094e11121d042354a7c1f55b6482ca1a51e1b250dfd1ed0eef9");
    const std::vector<uint8_t> key = Sequence(32);
    // 200 bytes cross three block boundaries, and any split gives the same digest.
    for (const size_t step : {size_t{1}, size_t{7}, size_t{64}, size_t{200}})
    {
        CHECK(Digest(key.data(), 32, Sequence(200), step) ==
              "13c88480a5d00d6c8c7ad2110d76a82d9b70f4fa6696d4e5dd42a066dcaf9920");
    }
    CHECK(Digest(key.data(), 32, {}, 1) ==
          "48a8997da407876b3d79c0d92325ad3b89cbb754d86ab71aee047ad345fd2c49");
    CHECK(Digest(key.data(), 7, Sequence(64), 64) ==
          "ae43b3a0f4d811c6e60202b206b4b83533d1375754bd39f4d8c745a4c3a19005");
    std::vector<uint8_t> pattern(128);
    for (size_t index = 0; index < pattern.size(); ++index)
    {
        pattern[index] = static_cast<uint8_t>(index % 251);
    }
    CHECK(Digest(nullptr, 0, pattern, 64) ==
          "1fa877de67259d19863a2a34bcc6962a2b25fcbf5cbecd7ede8f1fa36688a796");
}

TEST_CASE("csprng: credit decides seeded, input is always mixed", "[entropy][csprng]")
{
    Csprng generator;
    const uint8_t data[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    CHECK_FALSE(generator.Seeded());
    generator.AddEntropy(2, data, sizeof(data), 0);
    CHECK(generator.CreditedBits() == 0);
    CHECK(generator.CreditedSources() == 0);
    generator.AddEntropy(2, data, sizeof(data), 64);
    CHECK(generator.CreditedBits() == 64);
    CHECK_FALSE(generator.Seeded());
    generator.AddEntropy(1, data, sizeof(data), 64);
    CHECK(generator.Seeded());
    CHECK(generator.CreditedSources() == ((1U << 1) | (1U << 2)));
    generator.AddEntropy(0, data, sizeof(data), 1000);
    CHECK(generator.CreditedBits() == MaximumCreditBits);
}

TEST_CASE("csprng: same input same stream, any change differs", "[entropy][csprng]")
{
    const uint8_t seed[4] = {9, 8, 7, 6};
    const uint8_t other[4] = {9, 8, 7, 7};
    Csprng first;
    Csprng second;
    Csprng third;
    first.AddEntropy(0, seed, sizeof(seed), 256);
    second.AddEntropy(0, seed, sizeof(seed), 256);
    third.AddEntropy(0, other, sizeof(other), 256);
    uint8_t a[100];
    uint8_t b[100];
    uint8_t c[100];
    first.Generate(a, sizeof(a));
    second.Generate(b, sizeof(b));
    third.Generate(c, sizeof(c));
    CHECK(std::memcmp(a, b, sizeof(a)) == 0);
    CHECK(std::memcmp(a, c, sizeof(a)) != 0);
    first.Generate(a, sizeof(a));
    CHECK(std::memcmp(a, b, sizeof(a)) != 0);
}

TEST_CASE("csprng: a request's length does not change its start", "[entropy][csprng]")
{
    const uint8_t seed[4] = {1, 1, 2, 3};
    Csprng short_request;
    Csprng long_request;
    short_request.AddEntropy(0, seed, sizeof(seed), 256);
    long_request.AddEntropy(0, seed, sizeof(seed), 256);
    uint8_t small[16];
    uint8_t large[300];
    short_request.Generate(small, sizeof(small));
    long_request.Generate(large, sizeof(large));
    CHECK(std::memcmp(small, large, sizeof(small)) == 0);
}

TEST_CASE("csprng: reseed changes the stream and counts", "[entropy][csprng]")
{
    const uint8_t seed[4] = {5, 5, 5, 5};
    Csprng plain;
    Csprng reseeded;
    plain.AddEntropy(0, seed, sizeof(seed), 256);
    reseeded.AddEntropy(0, seed, sizeof(seed), 256);
    const uint64_t before = reseeded.Reseeds();
    reseeded.Reseed();
    CHECK(reseeded.Reseeds() == before + 1);
    uint8_t a[32];
    uint8_t b[32];
    plain.Generate(a, sizeof(a));
    reseeded.Generate(b, sizeof(b));
    CHECK(std::memcmp(a, b, sizeof(a)) != 0);
}

TEST_CASE("csprng: output has no repeats and balanced bits", "[entropy][csprng]")
{
    const uint8_t seed[4] = {4, 3, 2, 1};
    Csprng generator;
    generator.AddEntropy(0, seed, sizeof(seed), 256);
    std::set<std::string> blocks;
    uint64_t ones = 0;
    uint64_t total = 0;
    std::array<uint32_t, 256> counts{};
    for (uint32_t round = 0; round < 512; ++round)
    {
        uint8_t block[32];
        generator.Generate(block, sizeof(block));
        blocks.insert(Hex(block, sizeof(block)));
        for (const uint8_t byte : block)
        {
            ones += static_cast<uint64_t>(__builtin_popcount(byte));
            ++counts[byte];
        }
        total += 8 * sizeof(block);
    }
    CHECK(blocks.size() == 512);
    // 131072 bits: a fair coin stays within 1% of half far beyond 6 standard deviations.
    CHECK(ones > total * 49 / 100);
    CHECK(ones < total * 51 / 100);
    for (const uint32_t count : counts)
    {
        CHECK(count > 16384 / 256 / 2);
        CHECK(count < 16384 / 256 * 2);
    }
}
