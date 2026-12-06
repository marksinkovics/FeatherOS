#ifndef FEATHEROS_USER_AUTH_SHA256_H
#define FEATHEROS_USER_AUTH_SHA256_H

#include <stddef.h>
#include <stdint.h>

// SHA-256 (FIPS 180-4), HMAC (RFC 2104) and PBKDF2 (RFC 8018) over it. No heap, no system calls.
namespace FeatherOS::User::Auth
{

constexpr size_t Sha256DigestSize = 32;
constexpr size_t Sha256BlockSize = 64;

class Sha256
{
public:
    Sha256();
    void Update(const uint8_t* data, size_t length);
    void Finish(uint8_t digest[Sha256DigestSize]);

private:
    void Compress(const uint8_t* block);

    uint32_t state_[8];
    uint8_t buffer_[Sha256BlockSize];
    size_t buffered_;
    uint64_t total_;
};

void HmacSha256(const uint8_t* key, size_t key_length, const uint8_t* message,
                size_t message_length, uint8_t digest[Sha256DigestSize]);

// iterations of at least 1; an output of any length. Returns false for 0 iterations or an output
// longer than the 2^32 - 1 blocks the standard allows.
bool Pbkdf2HmacSha256(const uint8_t* password, size_t password_length, const uint8_t* salt,
                      size_t salt_length, uint32_t iterations, uint8_t* output,
                      size_t output_length);

// A write the compiler may not drop, for secrets in buffers that go out of scope.
void SecureZero(void* data, size_t length);

} // namespace FeatherOS::User::Auth

#endif
