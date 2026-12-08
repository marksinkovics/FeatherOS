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
    // Clears the whole object: it takes no more data.
    void Finish(uint8_t digest[Sha256DigestSize]);

private:
    void Compress(const uint8_t* block);

    uint32_t state_[8];
    uint8_t buffer_[Sha256BlockSize];
    size_t buffered_;
    uint64_t total_;
};

// The two hash states after the key's pads, so each signature costs two compressions, not four.
// As good as the key to whoever reads it; the destructor and Wipe clear it.
class HmacSha256Key
{
public:
    HmacSha256Key() = default;
    ~HmacSha256Key();
    HmacSha256Key(const HmacSha256Key&) = delete;
    HmacSha256Key& operator=(const HmacSha256Key&) = delete;

    void Set(const uint8_t* key, size_t key_length);
    // digest may be the message.
    void Sign(const uint8_t* message, size_t message_length,
              uint8_t digest[Sha256DigestSize]) const;
    void Wipe();

private:
    Sha256 inner_;
    Sha256 outer_;
};

// One 32-byte block of PBKDF2-HMAC-SHA256, in as many calls as the caller likes. It keeps no copy
// of the password, only the key states made from it.
class Pbkdf2Block
{
public:
    // A longer salt would need the heap; the callers use 16 bytes.
    static constexpr size_t MaximumSaltSize = 64;

    Pbkdf2Block() = default;
    ~Pbkdf2Block();
    Pbkdf2Block(const Pbkdf2Block&) = delete;
    Pbkdf2Block& operator=(const Pbkdf2Block&) = delete;

    // block counts from 1. False for 0 iterations or a salt past MaximumSaltSize.
    bool Start(const uint8_t* password, size_t password_length, const uint8_t* salt,
               size_t salt_length, uint32_t block, uint32_t iterations);
    // At most `iterations` more; true once all are done.
    bool Run(uint32_t iterations);
    // The block, once Run has returned true.
    const uint8_t* Result() const
    {
        return total_;
    }
    void Wipe();

private:
    HmacSha256Key key_;
    uint8_t message_[MaximumSaltSize + 4] = {};
    uint8_t last_[Sha256DigestSize] = {};
    uint8_t total_[Sha256DigestSize] = {};
    size_t message_length_ = 0;
    uint32_t done_ = 0;
    uint32_t iterations_ = 0;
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

// Reads every byte of both, whatever differs, so the time tells nothing of where.
bool Equal(const uint8_t* first, const uint8_t* second, size_t length);

} // namespace FeatherOS::User::Auth

#endif
