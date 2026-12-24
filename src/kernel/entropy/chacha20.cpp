#include "chacha20.h"

namespace FeatherOS::Entropy
{
namespace
{

uint32_t Rotate(uint32_t value, uint32_t count)
{
    return (value << count) | (value >> (32 - count));
}

uint32_t Load(const uint8_t* bytes)
{
    return static_cast<uint32_t>(bytes[0]) | (static_cast<uint32_t>(bytes[1]) << 8) |
           (static_cast<uint32_t>(bytes[2]) << 16) | (static_cast<uint32_t>(bytes[3]) << 24);
}

void Store(uint8_t* bytes, uint32_t value)
{
    for (size_t index = 0; index < 4; ++index)
    {
        bytes[index] = static_cast<uint8_t>(value >> (8 * index));
    }
}

} // namespace

void ChaCha20QuarterRound(uint32_t* a, uint32_t* b, uint32_t* c, uint32_t* d)
{
    *a += *b;
    *d = Rotate(*d ^ *a, 16);
    *c += *d;
    *b = Rotate(*b ^ *c, 12);
    *a += *b;
    *d = Rotate(*d ^ *a, 8);
    *c += *d;
    *b = Rotate(*b ^ *c, 7);
}

void ChaCha20Block(const uint8_t key[ChaChaKeyBytes], uint32_t counter, const uint8_t nonce[12],
                   uint8_t out[ChaChaBlockBytes])
{
    uint32_t initial[16] = {0x61707865, 0x3320646e, 0x79622d32, 0x6b206574};
    for (size_t index = 0; index < 8; ++index)
    {
        initial[4 + index] = Load(key + 4 * index);
    }
    initial[12] = counter;
    for (size_t index = 0; index < 3; ++index)
    {
        initial[13 + index] = Load(nonce + 4 * index);
    }
    uint32_t state[16];
    for (size_t index = 0; index < 16; ++index)
    {
        state[index] = initial[index];
    }
    for (uint32_t round = 0; round < 10; ++round)
    {
        ChaCha20QuarterRound(&state[0], &state[4], &state[8], &state[12]);
        ChaCha20QuarterRound(&state[1], &state[5], &state[9], &state[13]);
        ChaCha20QuarterRound(&state[2], &state[6], &state[10], &state[14]);
        ChaCha20QuarterRound(&state[3], &state[7], &state[11], &state[15]);
        ChaCha20QuarterRound(&state[0], &state[5], &state[10], &state[15]);
        ChaCha20QuarterRound(&state[1], &state[6], &state[11], &state[12]);
        ChaCha20QuarterRound(&state[2], &state[7], &state[8], &state[13]);
        ChaCha20QuarterRound(&state[3], &state[4], &state[9], &state[14]);
    }
    for (size_t index = 0; index < 16; ++index)
    {
        Store(out + 4 * index, state[index] + initial[index]);
    }
}

} // namespace FeatherOS::Entropy
