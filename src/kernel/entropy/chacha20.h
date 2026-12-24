#ifndef FEATHEROS_ENTROPY_CHACHA20_H
#define FEATHEROS_ENTROPY_CHACHA20_H

#include <stddef.h>
#include <stdint.h>

namespace FeatherOS::Entropy
{

constexpr uint32_t ChaChaKeyBytes = 32;
constexpr uint32_t ChaChaBlockBytes = 64;

void ChaCha20QuarterRound(uint32_t* a, uint32_t* b, uint32_t* c, uint32_t* d);
// RFC 8439 2.3: one 64-byte keystream block for a 256-bit key, a 32-bit counter and a 96-bit nonce.
void ChaCha20Block(const uint8_t key[ChaChaKeyBytes], uint32_t counter, const uint8_t nonce[12],
                   uint8_t out[ChaChaBlockBytes]);

} // namespace FeatherOS::Entropy

#endif
