#include "command_line.h"

#include <errno.h>
#include <fcntl.h>
#include <featheros/audio.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

namespace
{

constexpr uint32_t OutputRate = 48000;
constexpr size_t ChunkFrames = 480;

struct Format
{
    uint32_t rate;
    uint16_t channels;
};

uint32_t Little32(const uint8_t* bytes)
{
    return static_cast<uint32_t>(bytes[0]) | (static_cast<uint32_t>(bytes[1]) << 8) |
           (static_cast<uint32_t>(bytes[2]) << 16) | (static_cast<uint32_t>(bytes[3]) << 24);
}

uint16_t Little16(const uint8_t* bytes)
{
    return static_cast<uint16_t>(bytes[0] | (bytes[1] << 8));
}

bool ReadExact(int descriptor, void* buffer, size_t bytes)
{
    auto* out = static_cast<uint8_t*>(buffer);
    while (bytes > 0)
    {
        const ssize_t got = read(descriptor, out, bytes);
        if (got <= 0)
        {
            return false;
        }
        out += got;
        bytes -= static_cast<size_t>(got);
    }
    return true;
}

bool Skip(int descriptor, uint32_t bytes)
{
    uint8_t scratch[256];
    while (bytes > 0)
    {
        const uint32_t piece = bytes < sizeof(scratch) ? bytes : sizeof(scratch);
        if (!ReadExact(descriptor, scratch, piece))
        {
            return false;
        }
        bytes -= piece;
    }
    return true;
}

// Leaves the file at the start of the samples; only 16-bit PCM with one or two channels.
const char* ReadHeader(int descriptor, Format* format)
{
    uint8_t riff[12];
    if (!ReadExact(descriptor, riff, sizeof(riff)) || memcmp(riff, "RIFF", 4) != 0 ||
        memcmp(riff + 8, "WAVE", 4) != 0)
    {
        return "not a WAV file";
    }
    bool have_format = false;
    for (;;)
    {
        uint8_t chunk[8];
        if (!ReadExact(descriptor, chunk, sizeof(chunk)))
        {
            return "no data chunk";
        }
        const uint32_t size = Little32(chunk + 4);
        if (memcmp(chunk, "fmt ", 4) == 0)
        {
            uint8_t body[16];
            if (size < sizeof(body) || !ReadExact(descriptor, body, sizeof(body)) ||
                !Skip(descriptor, size - sizeof(body) + (size & 1)))
            {
                return "bad fmt chunk";
            }
            format->channels = Little16(body + 2);
            format->rate = Little32(body + 4);
            if (Little16(body) != 1 || Little16(body + 14) != 16 || format->channels == 0 ||
                format->channels > 2 || format->rate < 1000 || format->rate > 192000)
            {
                return "only 16-bit PCM with one or two channels is supported";
            }
            have_format = true;
            continue;
        }
        if (memcmp(chunk, "data", 4) == 0)
        {
            return have_format ? nullptr : "data before fmt";
        }
        if (!Skip(descriptor, size + (size & 1)))
        {
            return "truncated chunk";
        }
    }
}

bool WriteAll(int descriptor, const int16_t* samples, size_t bytes)
{
    const auto* data = reinterpret_cast<const uint8_t*>(samples);
    while (bytes > 0)
    {
        const ssize_t written = write(descriptor, data, bytes);
        if (written < 0)
        {
            if (errno == EINTR)
            {
                continue;
            }
            return false;
        }
        data += written;
        bytes -= static_cast<size_t>(written);
    }
    return true;
}

// Linear interpolation from the file's rate to 48 kHz, one stereo frame at a time.
class Resampler
{
public:
    explicit Resampler(uint32_t rate) : step(static_cast<uint64_t>(rate) * 65536 / OutputRate) {}

    // Returns the output frames written to out (2 samples each, at most capacity frames).
    size_t Push(int16_t left, int16_t right, int16_t* out, size_t capacity)
    {
        size_t produced = 0;
        if (!primed)
        {
            previous_left = left;
            previous_right = right;
            primed = true;
            return 0;
        }
        while (position < 65536 && produced < capacity)
        {
            const auto fraction = static_cast<int64_t>(position);
            out[produced * 2] =
                static_cast<int16_t>(previous_left + ((left - previous_left) * fraction) / 65536);
            out[produced * 2 + 1] = static_cast<int16_t>(
                previous_right + ((right - previous_right) * fraction) / 65536);
            ++produced;
            position += step;
        }
        position -= 65536;
        previous_left = left;
        previous_right = right;
        return produced;
    }

private:
    uint64_t step;
    uint64_t position = 0;
    int64_t previous_left = 0;
    int64_t previous_right = 0;
    bool primed = false;
};

} // namespace

int main(int argc, char** argv)
{
    if (FeatherOS::User::HelpRequested(argc, argv) || argc != 2)
    {
        fprintf(argc == 2 ? stdout : stderr, "usage: play file.wav\n");
        return argc == 2 ? 0 : 2;
    }
    const char* path = argv[1];
    const int input = open(path, O_RDONLY | O_CLOEXEC);
    if (input < 0)
    {
        fprintf(stderr, "play: %s: %s\n", path, strerror(errno));
        return 1;
    }
    Format format = {};
    const char* problem = ReadHeader(input, &format);
    if (problem != nullptr)
    {
        fprintf(stderr, "play: %s: %s\n", path, problem);
        return 1;
    }
    const int output = open("/dev/audio", O_WRONLY | O_CLOEXEC);
    if (output < 0)
    {
        fprintf(stderr, "play: /dev/audio: %s\n", strerror(errno));
        return 1;
    }
    Resampler resampler(format.rate);
    // The rate is at least 1000 Hz, so each input frame makes at most 48 output frames.
    static int16_t in[ChunkFrames * 2];
    static int16_t out[(ChunkFrames * 48 + 1) * 2];
    const size_t frame_bytes = format.channels * sizeof(int16_t);
    for (;;)
    {
        const ssize_t got = read(input, in, sizeof(in) - sizeof(in) % frame_bytes);
        if (got < 0)
        {
            fprintf(stderr, "play: %s: %s\n", path, strerror(errno));
            return 1;
        }
        const size_t frames = static_cast<size_t>(got) / frame_bytes;
        if (frames == 0)
        {
            break;
        }
        size_t produced = 0;
        for (size_t frame = 0; frame < frames; ++frame)
        {
            const int16_t left = in[frame * format.channels];
            const int16_t right = in[frame * format.channels + format.channels - 1];
            produced += resampler.Push(left, right, out + produced * 2,
                                       sizeof(out) / sizeof(out[0]) / 2 - produced);
        }
        if (!WriteAll(output, out, produced * 2 * sizeof(int16_t)))
        {
            fprintf(stderr, "play: /dev/audio: %s\n", strerror(errno));
            return 1;
        }
    }
    ioctl(output, AUDIO_DRAIN, 0UL);
    close(output);
    close(input);
    return 0;
}
