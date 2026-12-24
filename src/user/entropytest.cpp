#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/random.h>
#include <unistd.h>

namespace
{

constexpr size_t SampleBytes = 16384;
int failures = 0;

void Check(bool condition, const char* name)
{
    if (!condition)
    {
        printf("entropytest: FAIL %s\n", name);
        ++failures;
    }
}

bool ReadDevice(const char* path, unsigned char* buffer, size_t length)
{
    const int descriptor = open(path, O_RDONLY);
    if (descriptor < 0)
    {
        return false;
    }
    size_t done = 0;
    while (done < length)
    {
        const ssize_t count = read(descriptor, buffer + done, length - done);
        if (count <= 0)
        {
            break;
        }
        done += static_cast<size_t>(count);
    }
    close(descriptor);
    return done == length;
}

bool Repeats(const unsigned char* buffer, size_t length)
{
    for (size_t first = 0; first + 8 <= length; first += 8)
    {
        for (size_t second = first + 8; second + 8 <= length; second += 8)
        {
            if (memcmp(buffer + first, buffer + second, 8) == 0)
            {
                return true;
            }
        }
    }
    return false;
}

void CheckBits(const unsigned char* buffer, size_t length, const char* name)
{
    uint64_t ones = 0;
    uint32_t counts[256] = {};
    for (size_t index = 0; index < length; ++index)
    {
        ones += static_cast<uint64_t>(__builtin_popcount(buffer[index]));
        ++counts[buffer[index]];
    }
    const uint64_t bits = length * 8;
    char label[64];
    snprintf(label, sizeof(label), "%s monobit", name);
    Check(ones > bits * 48 / 100 && ones < bits * 52 / 100, label);
    // Chi-square over 255 degrees of freedom has mean 255 and deviation about 23.
    const double expected = static_cast<double>(length) / 256.0;
    double chi = 0;
    for (const uint32_t count : counts)
    {
        const double difference = static_cast<double>(count) - expected;
        chi += difference * difference / expected;
    }
    snprintf(label, sizeof(label), "%s byte distribution", name);
    Check(chi > 150.0 && chi < 400.0, label);
}

void PrintFile(const char* path)
{
    char text[512];
    const int descriptor = open(path, O_RDONLY);
    if (descriptor < 0)
    {
        printf("entropytest: FAIL cannot open %s\n", path);
        ++failures;
        return;
    }
    const ssize_t count = read(descriptor, text, sizeof(text) - 1);
    close(descriptor);
    if (count <= 0)
    {
        printf("entropytest: FAIL empty %s\n", path);
        ++failures;
        return;
    }
    text[count] = '\0';
    printf("entropytest: %s\n%s", path, text);
}

} // namespace

int main()
{
    static unsigned char sample[SampleBytes];
    static unsigned char other[SampleBytes];

    Check(getrandom(sample, 1024, 0) == 1024, "getrandom 1024");
    Check(!Repeats(sample, 1024), "getrandom has no repeated word");
    Check(getrandom(other, 1024, GRND_NONBLOCK | GRND_RANDOM) == 1024, "getrandom flags");
    Check(memcmp(sample, other, 1024) != 0, "getrandom differs between calls");
    Check(getrandom(other, 8, 0x80) == -1 && errno == EINVAL, "getrandom unknown flag");
    Check(getrandom(nullptr, 8, 0) == -1 && errno == EFAULT, "getrandom bad buffer");
    Check(getrandom(other, 0, 0) == 0, "getrandom zero length");

    Check(getentropy(other, 256) == 0, "getentropy 256");
    Check(getentropy(other, 257) == -1 && errno == EIO, "getentropy 257");

    Check(ReadDevice("/dev/urandom", sample, 1024), "read /dev/urandom");
    Check(ReadDevice("/dev/random", other, 1024), "read /dev/random");
    Check(!Repeats(sample, 1024) && !Repeats(other, 1024), "devices have no repeated word");
    Check(memcmp(sample, other, 1024) != 0, "the two devices differ");

    Check(ReadDevice("/dev/urandom", sample, SampleBytes), "read /dev/urandom 16 KiB");
    CheckBits(sample, SampleBytes, "device");
    Check(getrandom(other, 4096, 0) == 4096 && getrandom(other + 4096, 4096, 0) == 4096 &&
              getrandom(other + 8192, 4096, 0) == 4096 && getrandom(other + 12288, 4096, 0) == 4096,
          "getrandom 4096 x 4");
    CheckBits(other, SampleBytes, "getrandom");
    Check(memcmp(sample, other, SampleBytes) != 0, "sample differs");

    uint32_t seen = 0;
    bool in_range = true;
    for (uint32_t draw = 0; draw < 600; ++draw)
    {
        const uint32_t value = arc4random_uniform(6);
        in_range = in_range && value < 6;
        seen |= 1U << (value < 32 ? value : 31);
    }
    Check(in_range && seen == 0x3F, "arc4random_uniform(6) covers 0..5");
    Check(arc4random_uniform(0) == 0 && arc4random_uniform(1) == 0, "arc4random_uniform bound");
    unsigned char first[16];
    unsigned char second[16];
    arc4random_buf(first, sizeof(first));
    arc4random_buf(second, sizeof(second));
    Check(memcmp(first, second, sizeof(first)) != 0, "arc4random_buf differs");

    PrintFile("/proc/entropy");
    PrintFile("/proc/clock");

    printf("entropytest: sample ");
    for (unsigned index = 0; index < 16; ++index)
    {
        printf("%02x", first[index] ^ sample[index]);
    }
    printf("\n");
    if (failures == 0)
    {
        printf("entropytest: ok\n");
    }
    return failures == 0 ? 0 : 1;
}
