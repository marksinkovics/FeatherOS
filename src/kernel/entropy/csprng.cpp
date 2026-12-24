#include "csprng.h"

#include "blake2s.h"
#include "chacha20.h"

namespace FeatherOS::Entropy
{
namespace
{

void Wipe(void* data, size_t length)
{
    volatile uint8_t* bytes = static_cast<volatile uint8_t*>(data);
    for (size_t index = 0; index < length; ++index)
    {
        bytes[index] = 0;
    }
}

} // namespace

void Csprng::AddEntropy(uint32_t source, const void* data, size_t length, uint32_t credit_bits)
{
    Blake2s hash(pool, sizeof(pool));
    const uint8_t header[8] = {static_cast<uint8_t>(source),
                               static_cast<uint8_t>(length),
                               static_cast<uint8_t>(length >> 8),
                               0,
                               0,
                               0,
                               0,
                               0};
    hash.Update(header, sizeof(header));
    hash.Update(data, length);
    hash.Final(pool);
    if (credit_bits > 0)
    {
        credited =
            credited + credit_bits > MaximumCreditBits ? MaximumCreditBits : credited + credit_bits;
        sources |= 1U << source;
    }
    // Until the estimate reaches the threshold every input is folded in at once, so the key
    // changes with each source and the first output after any of them already depends on it.
    if (credited < SeededBits || credit_bits > 0)
    {
        Reseed();
    }
}

void Csprng::Reseed()
{
    ++reseeds;
    uint8_t count[8];
    for (uint32_t index = 0; index < 8; ++index)
    {
        count[index] = static_cast<uint8_t>(reseeds >> (8 * index));
    }
    Blake2s next_key(pool, sizeof(pool));
    next_key.Update("key", 3);
    next_key.Update(key, sizeof(key));
    next_key.Update(count, sizeof(count));
    next_key.Final(key);
    Blake2s next_pool(pool, sizeof(pool));
    next_pool.Update("pool", 4);
    next_pool.Update(count, sizeof(count));
    next_pool.Final(pool);
}

void Csprng::Generate(void* output, size_t length)
{
    auto* bytes = static_cast<uint8_t*>(output);
    const uint8_t nonce[12] = {};
    uint8_t block[ChaChaBlockBytes];
    ChaCha20Block(key, 0, nonce, block);
    for (uint32_t index = 0; index < sizeof(key); ++index)
    {
        key[index] = block[index];
    }
    // The first half of block 0 became the next key; the second half is output.
    size_t available = ChaChaBlockBytes - sizeof(key);
    size_t offset = sizeof(key);
    uint32_t counter = 1;
    while (length > 0)
    {
        if (available == 0)
        {
            ChaCha20Block(key, counter++, nonce, block);
            available = ChaChaBlockBytes;
            offset = 0;
        }
        const size_t count = length < available ? length : available;
        for (size_t index = 0; index < count; ++index)
        {
            bytes[index] = block[offset + index];
        }
        bytes += count;
        offset += count;
        available -= count;
        length -= count;
    }
    Wipe(block, sizeof(block));
}

bool Csprng::Seeded() const
{
    return credited >= SeededBits;
}

uint32_t Csprng::CreditedBits() const
{
    return credited;
}

uint32_t Csprng::CreditedSources() const
{
    return sources;
}

uint64_t Csprng::Reseeds() const
{
    return reseeds;
}

} // namespace FeatherOS::Entropy
