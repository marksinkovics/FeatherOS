#ifndef FEATHEROS_ENTROPY_BLAKE2S_H
#define FEATHEROS_ENTROPY_BLAKE2S_H

#include <stddef.h>
#include <stdint.h>

namespace FeatherOS::Entropy
{

constexpr uint32_t Blake2sDigestBytes = 32;

// RFC 7693 BLAKE2s-256, optionally keyed (key of at most 32 bytes).
class Blake2s
{
public:
    Blake2s(const uint8_t* key = nullptr, size_t key_length = 0);
    void Update(const void* data, size_t length);
    void Final(uint8_t digest[Blake2sDigestBytes]);

private:
    void Compress(bool last);

    uint32_t h[8];
    uint8_t buffer[64];
    size_t buffered = 0;
    uint64_t counter = 0;
};

} // namespace FeatherOS::Entropy

#endif
