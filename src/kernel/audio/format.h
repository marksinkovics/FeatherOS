#ifndef FEATHEROS_AUDIO_FORMAT_H
#define FEATHEROS_AUDIO_FORMAT_H

#include <stdint.h>

// The one format every backend plays: 48 kHz, stereo, signed 16-bit little-endian frames.
namespace FeatherOS::Audio
{

constexpr uint32_t SampleRate = 48000;
constexpr uint32_t Channels = 2;
constexpr uint32_t FrameBytes = Channels * sizeof(int16_t);
constexpr uint32_t PeriodFrames = SampleRate / 100;
constexpr uint32_t PeriodSamples = PeriodFrames * Channels;
constexpr uint32_t PeriodBytes = PeriodFrames * FrameBytes;
constexpr uint32_t PeriodCount = 4;
constexpr uint32_t MaxStreams = 8;
constexpr uint32_t MaxVolume = 100;
constexpr uint32_t StreamRingBytes = 8 * PeriodBytes;

} // namespace FeatherOS::Audio

#endif
