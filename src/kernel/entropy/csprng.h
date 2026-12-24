#ifndef FEATHEROS_ENTROPY_CSPRNG_H
#define FEATHEROS_ENTROPY_CSPRNG_H

#include <stddef.h>
#include <stdint.h>

namespace FeatherOS::Entropy
{

// Bits of credited entropy at which the generator counts as seeded.
constexpr uint32_t SeededBits = 128;
constexpr uint32_t MaximumCreditBits = 256;

// A ChaCha20 generator with fast key erasure (each request replaces its own key from the first
// keystream block) fed by a BLAKE2s pool. Not thread-safe: the caller holds a lock. Input data is
// always mixed; `credit_bits` is what the caller is willing to count as unpredictable, and only
// credited bits move the estimate.
class Csprng
{
public:
    void AddEntropy(uint32_t source, const void* data, size_t length, uint32_t credit_bits);
    // Folds the pool into the key.
    void Reseed();
    void Generate(void* output, size_t length);

    bool Seeded() const;
    uint32_t CreditedBits() const;
    // Bit mask of the source numbers that were credited.
    uint32_t CreditedSources() const;
    uint64_t Reseeds() const;

private:
    uint8_t key[32] = {};
    uint8_t pool[32] = {};
    uint32_t credited = 0;
    uint32_t sources = 0;
    uint64_t reseeds = 0;
};

} // namespace FeatherOS::Entropy

#endif
