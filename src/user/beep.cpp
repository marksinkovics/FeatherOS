#include "command_line.h"

#include <errno.h>
#include <fcntl.h>
#include <featheros/audio.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

namespace
{

constexpr unsigned SampleRate = 48000;
constexpr unsigned ChunkFrames = 480;
constexpr unsigned MaximumTones = 2;
constexpr double Pi = 3.14159265358979323846;

void Usage(FILE* stream)
{
    fprintf(stream,
            "usage: beep [-f hz]... [-d ms] [-a amplitude] [-v volume] [-M volume|mute] "
            "[-i] [-w file]\n"
            "  -w  write the first tone to a 22050 Hz mono WAV file instead of playing it\n");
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

bool ParseMaster(const char* text, unsigned long* value)
{
    if (strcmp(text, "mute") == 0)
    {
        *value = AUDIO_MUTED;
        return true;
    }
    unsigned long long parsed;
    if (!FeatherOS::User::ParseUnsigned(text, &parsed) || parsed > AUDIO_MAX_VOLUME)
    {
        return false;
    }
    *value = static_cast<unsigned long>(parsed);
    return true;
}

constexpr uint32_t FileRate = 22050;

void Put32(uint8_t* bytes, uint32_t value)
{
    for (int index = 0; index < 4; ++index)
    {
        bytes[index] = static_cast<uint8_t>(value >> (8 * index));
    }
}

bool WriteWav(const char* path, double frequency, unsigned long long duration,
              unsigned long long amplitude)
{
    const auto frames = static_cast<uint32_t>(duration * FileRate / 1000);
    const uint32_t data = frames * sizeof(int16_t);
    // PCM, one channel, 16 bits.
    uint8_t header[44] = {'R', 'I', 'F', 'F', 0,  0, 0,   0,   'W', 'A', 'V', 'E', 'f', 'm', 't',
                          ' ', 16,  0,   0,   0,  1, 0,   1,   0,   0,   0,   0,   0,   0,   0,
                          0,   0,   2,   0,   16, 0, 'd', 'a', 't', 'a', 0,   0,   0,   0};
    Put32(header + 4, data + 36);
    Put32(header + 24, FileRate);
    Put32(header + 28, FileRate * sizeof(int16_t));
    Put32(header + 40, data);
    const int output = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (output < 0)
    {
        return false;
    }
    bool good = write(output, header, sizeof(header)) == static_cast<ssize_t>(sizeof(header));
    int16_t block[256];
    const double step = 2.0 * Pi * frequency / FileRate;
    for (uint32_t start = 0; good && start < frames;)
    {
        uint32_t count = 0;
        for (; count < 256 && start < frames; ++count, ++start)
        {
            block[count] = static_cast<int16_t>(static_cast<double>(amplitude) *
                                                sin(step * static_cast<double>(start)));
        }
        good = WriteAll(output, block, count * sizeof(int16_t));
    }
    return close(output) == 0 && good;
}

} // namespace

int main(int argc, char** argv)
{
    if (FeatherOS::User::HelpRequested(argc, argv))
    {
        Usage(stdout);
        return 0;
    }
    unsigned long long tones[MaximumTones] = {};
    unsigned tone_count = 0;
    unsigned long long duration = 500;
    unsigned long long amplitude = 16000;
    unsigned long long volume = AUDIO_MAX_VOLUME;
    unsigned long master = 0;
    bool set_master = false;
    bool info = false;
    const char* file = nullptr;
    for (int index = 1; index < argc; ++index)
    {
        const char* option = argv[index];
        const bool takes_value = strcmp(option, "-f") == 0 || strcmp(option, "-d") == 0 ||
                                 strcmp(option, "-a") == 0 || strcmp(option, "-v") == 0 ||
                                 strcmp(option, "-M") == 0 || strcmp(option, "-w") == 0;
        if (strcmp(option, "-i") == 0)
        {
            info = true;
            continue;
        }
        if (!takes_value || index + 1 >= argc)
        {
            Usage(stderr);
            return 2;
        }
        const char* value = argv[++index];
        bool good = true;
        if (strcmp(option, "-w") == 0)
        {
            file = value;
        }
        else if (strcmp(option, "-f") == 0)
        {
            good = tone_count < MaximumTones &&
                   FeatherOS::User::ParseUnsigned(value, &tones[tone_count]) &&
                   tones[tone_count] > 0 && tones[tone_count] < SampleRate / 2;
            ++tone_count;
        }
        else if (strcmp(option, "-d") == 0)
        {
            good = FeatherOS::User::ParseUnsigned(value, &duration) && duration <= 10000;
        }
        else if (strcmp(option, "-a") == 0)
        {
            good = FeatherOS::User::ParseUnsigned(value, &amplitude) && amplitude <= INT16_MAX;
        }
        else if (strcmp(option, "-v") == 0)
        {
            good = FeatherOS::User::ParseUnsigned(value, &volume) && volume <= AUDIO_MAX_VOLUME;
        }
        else
        {
            good = ParseMaster(value, &master);
            set_master = true;
        }
        if (!good)
        {
            fprintf(stderr, "beep: bad value for %s: %s\n", option, value);
            return 2;
        }
    }
    if (tone_count == 0)
    {
        tones[tone_count++] = 440;
    }

    if (file != nullptr)
    {
        if (!WriteWav(file, static_cast<double>(tones[0]), duration, amplitude))
        {
            fprintf(stderr, "beep: %s: %s\n", file, strerror(errno));
            return 1;
        }
        return 0;
    }

    int streams[MaximumTones];
    for (unsigned tone = 0; tone < tone_count; ++tone)
    {
        streams[tone] = open("/dev/audio", O_WRONLY | O_CLOEXEC);
        if (streams[tone] < 0)
        {
            fprintf(stderr, "beep: /dev/audio: %s\n", strerror(errno));
            return 1;
        }
        if (ioctl(streams[tone], AUDIO_SET_STREAM_VOLUME, static_cast<unsigned long>(volume)) != 0)
        {
            fprintf(stderr, "beep: volume: %s\n", strerror(errno));
            return 1;
        }
    }
    if (set_master && ioctl(streams[0], AUDIO_SET_MASTER, master) != 0)
    {
        fprintf(stderr, "beep: master: %s\n", strerror(errno));
        return 1;
    }

    // Computed before the first write, so the writes keep ahead of the device.
    const unsigned long long total_frames = duration * SampleRate / 1000;
    int16_t* signals[MaximumTones] = {};
    for (unsigned tone = 0; tone < tone_count; ++tone)
    {
        signals[tone] = static_cast<int16_t*>(malloc(total_frames * 4 + 4));
        if (signals[tone] == nullptr)
        {
            fprintf(stderr, "beep: %s\n", strerror(ENOMEM));
            free(signals[0]);
            return 1;
        }
        const double step = 2.0 * Pi * static_cast<double>(tones[tone]) / SampleRate;
        for (unsigned long long frame = 0; frame < total_frames; ++frame)
        {
            const auto sample = static_cast<int16_t>(static_cast<double>(amplitude) *
                                                     sin(step * static_cast<double>(frame)));
            signals[tone][frame * 2] = sample;
            signals[tone][frame * 2 + 1] = sample;
        }
    }
    for (unsigned long long start = 0; start < total_frames; start += ChunkFrames)
    {
        const unsigned long long frames =
            total_frames - start < ChunkFrames ? total_frames - start : ChunkFrames;
        for (unsigned tone = 0; tone < tone_count; ++tone)
        {
            if (!WriteAll(streams[tone], signals[tone] + start * 2, frames * 4))
            {
                fprintf(stderr, "beep: /dev/audio: %s\n", strerror(errno));
                for (int16_t* signal : signals)
                {
                    free(signal);
                }
                return 1;
            }
        }
    }
    for (int16_t* signal : signals)
    {
        free(signal);
    }
    for (unsigned tone = 0; tone < tone_count; ++tone)
    {
        if (ioctl(streams[tone], AUDIO_DRAIN, 0UL) != 0)
        {
            fprintf(stderr, "beep: drain: %s\n", strerror(errno));
            return 1;
        }
    }
    if (info)
    {
        audio_info details = {};
        if (ioctl(streams[0], AUDIO_GET_INFO, &details) != 0)
        {
            fprintf(stderr, "beep: info: %s\n", strerror(errno));
            return 1;
        }
        printf("beep: %u Hz, %u channels, master %u%s, underruns %u of %u\n", details.sample_rate,
               details.channels, details.master_volume, details.muted != 0 ? " muted" : "",
               details.underruns, details.total_underruns);
    }
    for (unsigned tone = 0; tone < tone_count; ++tone)
    {
        close(streams[tone]);
    }
    return 0;
}
