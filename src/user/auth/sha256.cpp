#include "user/auth/sha256.h"

namespace FeatherOS::User::Auth
{
namespace
{

constexpr uint32_t RoundConstants[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
};

uint32_t RotateRight(uint32_t value, unsigned amount)
{
    return (value >> amount) | (value << (32 - amount));
}

void StoreBigEndian32(uint32_t value, uint8_t* out)
{
    out[0] = static_cast<uint8_t>(value >> 24);
    out[1] = static_cast<uint8_t>(value >> 16);
    out[2] = static_cast<uint8_t>(value >> 8);
    out[3] = static_cast<uint8_t>(value);
}

} // namespace

void SecureZero(void* data, size_t length)
{
    volatile uint8_t* bytes = static_cast<volatile uint8_t*>(data);
    for (size_t index = 0; index < length; ++index)
    {
        bytes[index] = 0;
    }
}

Sha256::Sha256() : state_{}, buffer_{}, buffered_(0), total_(0)
{
    static constexpr uint32_t Initial[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                                            0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    for (size_t index = 0; index < 8; ++index)
    {
        state_[index] = Initial[index];
    }
}

void Sha256::Compress(const uint8_t* block)
{
    uint32_t schedule[64];
    for (size_t index = 0; index < 16; ++index)
    {
        schedule[index] = static_cast<uint32_t>(block[index * 4]) << 24 |
                          static_cast<uint32_t>(block[index * 4 + 1]) << 16 |
                          static_cast<uint32_t>(block[index * 4 + 2]) << 8 |
                          static_cast<uint32_t>(block[index * 4 + 3]);
    }
    for (size_t index = 16; index < 64; ++index)
    {
        const uint32_t early = schedule[index - 15];
        const uint32_t late = schedule[index - 2];
        const uint32_t sigma0 = RotateRight(early, 7) ^ RotateRight(early, 18) ^ (early >> 3);
        const uint32_t sigma1 = RotateRight(late, 17) ^ RotateRight(late, 19) ^ (late >> 10);
        schedule[index] = schedule[index - 16] + sigma0 + schedule[index - 7] + sigma1;
    }
    uint32_t a = state_[0];
    uint32_t b = state_[1];
    uint32_t c = state_[2];
    uint32_t d = state_[3];
    uint32_t e = state_[4];
    uint32_t f = state_[5];
    uint32_t g = state_[6];
    uint32_t h = state_[7];
    for (size_t index = 0; index < 64; ++index)
    {
        const uint32_t sum1 = RotateRight(e, 6) ^ RotateRight(e, 11) ^ RotateRight(e, 25);
        const uint32_t choose = (e & f) ^ (~e & g);
        const uint32_t first = h + sum1 + choose + RoundConstants[index] + schedule[index];
        const uint32_t sum0 = RotateRight(a, 2) ^ RotateRight(a, 13) ^ RotateRight(a, 22);
        const uint32_t majority = (a & b) ^ (a & c) ^ (b & c);
        const uint32_t second = sum0 + majority;
        h = g;
        g = f;
        f = e;
        e = d + first;
        d = c;
        c = b;
        b = a;
        a = first + second;
    }
    state_[0] += a;
    state_[1] += b;
    state_[2] += c;
    state_[3] += d;
    state_[4] += e;
    state_[5] += f;
    state_[6] += g;
    state_[7] += h;
    SecureZero(schedule, sizeof(schedule));
}

void Sha256::Update(const uint8_t* data, size_t length)
{
    total_ += length;
    while (length > 0)
    {
        if (buffered_ == 0 && length >= Sha256BlockSize)
        {
            Compress(data);
            data += Sha256BlockSize;
            length -= Sha256BlockSize;
            continue;
        }
        size_t take = Sha256BlockSize - buffered_;
        if (take > length)
        {
            take = length;
        }
        for (size_t index = 0; index < take; ++index)
        {
            buffer_[buffered_ + index] = data[index];
        }
        buffered_ += take;
        data += take;
        length -= take;
        if (buffered_ == Sha256BlockSize)
        {
            Compress(buffer_);
            buffered_ = 0;
        }
    }
}

void Sha256::Finish(uint8_t digest[Sha256DigestSize])
{
    const uint64_t bits = total_ * 8;
    uint8_t padding[Sha256BlockSize * 2] = {0x80};
    const size_t used = buffered_ + 1;
    const size_t padded =
        used <= Sha256BlockSize - 8 ? Sha256BlockSize - buffered_ : 2 * Sha256BlockSize - buffered_;
    for (size_t index = 0; index < 8; ++index)
    {
        padding[padded - 1 - index] = static_cast<uint8_t>(bits >> (8 * index));
    }
    Update(padding, padded);
    for (size_t index = 0; index < 8; ++index)
    {
        StoreBigEndian32(state_[index], digest + index * 4);
    }
    // A hash that took a secret as its message holds a function of it; the object is spent.
    SecureZero(this, sizeof(*this));
}

bool Equal(const uint8_t* first, const uint8_t* second, size_t length)
{
    uint8_t difference = 0;
    for (size_t index = 0; index < length; ++index)
    {
        difference |= static_cast<uint8_t>(first[index] ^ second[index]);
    }
    return difference == 0;
}

HmacSha256Key::~HmacSha256Key()
{
    Wipe();
}

void HmacSha256Key::Set(const uint8_t* key, size_t key_length)
{
    uint8_t block[Sha256BlockSize] = {};
    if (key_length > Sha256BlockSize)
    {
        Sha256 hash;
        hash.Update(key, key_length);
        hash.Finish(block);
    }
    else
    {
        for (size_t index = 0; index < key_length; ++index)
        {
            block[index] = key[index];
        }
    }
    uint8_t pad[Sha256BlockSize];
    for (size_t index = 0; index < Sha256BlockSize; ++index)
    {
        pad[index] = block[index] ^ 0x36;
    }
    inner_ = Sha256();
    inner_.Update(pad, sizeof(pad));
    for (size_t index = 0; index < Sha256BlockSize; ++index)
    {
        pad[index] = block[index] ^ 0x5c;
    }
    outer_ = Sha256();
    outer_.Update(pad, sizeof(pad));
    SecureZero(block, sizeof(block));
    SecureZero(pad, sizeof(pad));
}

void HmacSha256Key::Sign(const uint8_t* message, size_t message_length,
                         uint8_t digest[Sha256DigestSize]) const
{
    uint8_t middle[Sha256DigestSize];
    Sha256 inner = inner_;
    inner.Update(message, message_length);
    inner.Finish(middle);
    Sha256 outer = outer_;
    outer.Update(middle, sizeof(middle));
    outer.Finish(digest);
    SecureZero(&inner, sizeof(inner));
    SecureZero(&outer, sizeof(outer));
    SecureZero(middle, sizeof(middle));
}

void HmacSha256Key::Wipe()
{
    SecureZero(&inner_, sizeof(inner_));
    SecureZero(&outer_, sizeof(outer_));
}

Pbkdf2Block::~Pbkdf2Block()
{
    Wipe();
}

bool Pbkdf2Block::Start(const uint8_t* password, size_t password_length, const uint8_t* salt,
                        size_t salt_length, uint32_t block, uint32_t iterations)
{
    Wipe();
    if (iterations == 0 || salt_length > MaximumSaltSize)
    {
        return false;
    }
    key_.Set(password, password_length);
    for (size_t index = 0; index < salt_length; ++index)
    {
        message_[index] = salt[index];
    }
    StoreBigEndian32(block, message_ + salt_length);
    message_length_ = salt_length + 4;
    iterations_ = iterations;
    return true;
}

bool Pbkdf2Block::Run(uint32_t iterations)
{
    for (; iterations > 0 && done_ < iterations_; --iterations, ++done_)
    {
        if (done_ == 0)
        {
            key_.Sign(message_, message_length_, last_);
        }
        else
        {
            key_.Sign(last_, sizeof(last_), last_);
        }
        for (size_t index = 0; index < Sha256DigestSize; ++index)
        {
            total_[index] ^= last_[index];
        }
    }
    return done_ == iterations_;
}

void Pbkdf2Block::Wipe()
{
    key_.Wipe();
    SecureZero(message_, sizeof(message_));
    SecureZero(last_, sizeof(last_));
    SecureZero(total_, sizeof(total_));
    message_length_ = 0;
    done_ = 0;
    iterations_ = 0;
}

void HmacSha256(const uint8_t* key, size_t key_length, const uint8_t* message,
                size_t message_length, uint8_t digest[Sha256DigestSize])
{
    HmacSha256Key hmac;
    hmac.Set(key, key_length);
    hmac.Sign(message, message_length, digest);
}

bool Pbkdf2HmacSha256(const uint8_t* password, size_t password_length, const uint8_t* salt,
                      size_t salt_length, uint32_t iterations, uint8_t* output,
                      size_t output_length)
{
    if (iterations == 0 || salt_length > Pbkdf2Block::MaximumSaltSize ||
        output_length / Sha256DigestSize >= 0xffffffffu)
    {
        return false;
    }
    Pbkdf2Block derivation;
    for (uint32_t block = 1; output_length > 0; ++block)
    {
        if (!derivation.Start(password, password_length, salt, salt_length, block, iterations))
        {
            return false;
        }
        derivation.Run(iterations);
        const size_t take = output_length < Sha256DigestSize ? output_length : Sha256DigestSize;
        for (size_t index = 0; index < take; ++index)
        {
            output[index] = derivation.Result()[index];
        }
        output += take;
        output_length -= take;
    }
    return true;
}

} // namespace FeatherOS::User::Auth
