#include "blake2s.h"

namespace FeatherOS::Entropy
{
namespace
{

constexpr uint32_t Iv[8] = {0x6A09E667, 0xBB67AE85, 0x3C6EF372, 0xA54FF53A,
                            0x510E527F, 0x9B05688C, 0x1F83D9AB, 0x5BE0CD19};
constexpr uint8_t Sigma[10][16] = {{0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15},
                                   {14, 10, 4, 8, 9, 15, 13, 6, 1, 12, 0, 2, 11, 7, 5, 3},
                                   {11, 8, 12, 0, 5, 2, 15, 13, 10, 14, 3, 6, 7, 1, 9, 4},
                                   {7, 9, 3, 1, 13, 12, 11, 14, 2, 6, 5, 10, 4, 0, 15, 8},
                                   {9, 0, 5, 7, 2, 4, 10, 15, 14, 1, 11, 12, 6, 8, 3, 13},
                                   {2, 12, 6, 10, 0, 11, 8, 3, 4, 13, 7, 5, 15, 14, 1, 9},
                                   {12, 5, 1, 15, 14, 13, 4, 10, 0, 7, 6, 3, 9, 2, 8, 11},
                                   {13, 11, 7, 14, 12, 1, 3, 9, 5, 0, 15, 4, 8, 6, 2, 10},
                                   {6, 15, 14, 9, 11, 3, 0, 8, 12, 2, 13, 7, 1, 4, 10, 5},
                                   {10, 2, 8, 4, 7, 6, 1, 5, 15, 11, 9, 14, 3, 12, 13, 0}};

uint32_t Rotate(uint32_t value, uint32_t count)
{
    return (value >> count) | (value << (32 - count));
}

void Mix(uint32_t* v, uint32_t a, uint32_t b, uint32_t c, uint32_t d, uint32_t x, uint32_t y)
{
    v[a] = v[a] + v[b] + x;
    v[d] = Rotate(v[d] ^ v[a], 16);
    v[c] = v[c] + v[d];
    v[b] = Rotate(v[b] ^ v[c], 12);
    v[a] = v[a] + v[b] + y;
    v[d] = Rotate(v[d] ^ v[a], 8);
    v[c] = v[c] + v[d];
    v[b] = Rotate(v[b] ^ v[c], 7);
}

} // namespace

Blake2s::Blake2s(const uint8_t* key, size_t key_length)
{
    for (size_t index = 0; index < 8; ++index)
    {
        h[index] = Iv[index];
    }
    if (key_length > 32)
    {
        key_length = 32;
    }
    h[0] ^= 0x01010000U ^ (static_cast<uint32_t>(key_length) << 8) ^ Blake2sDigestBytes;
    for (uint8_t& byte : buffer)
    {
        byte = 0;
    }
    if (key_length > 0)
    {
        for (size_t index = 0; index < key_length; ++index)
        {
            buffer[index] = key[index];
        }
        buffered = 64;
    }
}

void Blake2s::Compress(bool last)
{
    uint32_t m[16];
    for (size_t index = 0; index < 16; ++index)
    {
        m[index] = static_cast<uint32_t>(buffer[4 * index]) |
                   (static_cast<uint32_t>(buffer[4 * index + 1]) << 8) |
                   (static_cast<uint32_t>(buffer[4 * index + 2]) << 16) |
                   (static_cast<uint32_t>(buffer[4 * index + 3]) << 24);
    }
    uint32_t v[16];
    for (size_t index = 0; index < 8; ++index)
    {
        v[index] = h[index];
        v[index + 8] = Iv[index];
    }
    v[12] ^= static_cast<uint32_t>(counter);
    v[13] ^= static_cast<uint32_t>(counter >> 32);
    if (last)
    {
        v[14] = ~v[14];
    }
    for (const auto& s : Sigma)
    {
        Mix(v, 0, 4, 8, 12, m[s[0]], m[s[1]]);
        Mix(v, 1, 5, 9, 13, m[s[2]], m[s[3]]);
        Mix(v, 2, 6, 10, 14, m[s[4]], m[s[5]]);
        Mix(v, 3, 7, 11, 15, m[s[6]], m[s[7]]);
        Mix(v, 0, 5, 10, 15, m[s[8]], m[s[9]]);
        Mix(v, 1, 6, 11, 12, m[s[10]], m[s[11]]);
        Mix(v, 2, 7, 8, 13, m[s[12]], m[s[13]]);
        Mix(v, 3, 4, 9, 14, m[s[14]], m[s[15]]);
    }
    for (size_t index = 0; index < 8; ++index)
    {
        h[index] ^= v[index] ^ v[index + 8];
    }
}

void Blake2s::Update(const void* data, size_t length)
{
    const auto* bytes = static_cast<const uint8_t*>(data);
    for (size_t index = 0; index < length; ++index)
    {
        // The last block is compressed only in Final, so a full buffer waits for the next byte.
        if (buffered == 64)
        {
            counter += 64;
            Compress(false);
            buffered = 0;
        }
        buffer[buffered++] = bytes[index];
    }
}

void Blake2s::Final(uint8_t digest[Blake2sDigestBytes])
{
    counter += buffered;
    for (size_t index = buffered; index < 64; ++index)
    {
        buffer[index] = 0;
    }
    Compress(true);
    for (size_t index = 0; index < Blake2sDigestBytes; ++index)
    {
        digest[index] = static_cast<uint8_t>(h[index / 4] >> (8 * (index % 4)));
    }
    for (uint8_t& byte : buffer)
    {
        byte = 0;
    }
    for (uint32_t& word : h)
    {
        word = 0;
    }
}

} // namespace FeatherOS::Entropy
