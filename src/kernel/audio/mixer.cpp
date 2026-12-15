#include "mixer.h"

namespace FeatherOS::Audio
{
namespace
{

int16_t SampleAt(const uint8_t* data, uint32_t offset)
{
    const auto low = static_cast<uint16_t>(data[offset % StreamRingBytes]);
    const auto high = static_cast<uint16_t>(data[(offset + 1) % StreamRingBytes]);
    return static_cast<int16_t>(static_cast<uint16_t>(low | (high << 8)));
}

int16_t Saturate(int64_t value)
{
    if (value > INT16_MAX)
    {
        return INT16_MAX;
    }
    if (value < INT16_MIN)
    {
        return INT16_MIN;
    }
    return static_cast<int16_t>(value);
}

} // namespace

bool Mixer::ValidLocked(int32_t stream)
{
    return stream >= 0 && static_cast<uint32_t>(stream) < MaxStreams && streams[stream].open;
}

bool Mixer::WritableLocked(int32_t stream)
{
    return ValidLocked(stream) && !streams[stream].closing;
}

int32_t Mixer::Open()
{
    Sync::SpinLockGuard guard(lock);
    for (uint32_t index = 0; index < MaxStreams; ++index)
    {
        Stream& stream = streams[index];
        if (!stream.open)
        {
            stream.open = true;
            stream.started = false;
            stream.draining = false;
            stream.closing = false;
            stream.volume = MaxVolume;
            stream.head = 0;
            stream.count = 0;
            stream.underruns = 0;
            return static_cast<int32_t>(index);
        }
    }
    return -1;
}

void Mixer::Close(int32_t stream)
{
    Sync::SpinLockGuard guard(lock);
    if (ValidLocked(stream))
    {
        streams[stream].open = false;
        streams[stream].count = 0;
    }
}

void Mixer::CloseWhenDrained(int32_t stream)
{
    Sync::SpinLockGuard guard(lock);
    if (ValidLocked(stream))
    {
        streams[stream].closing = true;
        streams[stream].draining = true;
        streams[stream].open = streams[stream].count != 0;
    }
}

uint32_t Mixer::Write(int32_t stream, const uint8_t* data, uint32_t bytes)
{
    Sync::SpinLockGuard guard(lock);
    if (!WritableLocked(stream))
    {
        return 0;
    }
    Stream& target = streams[stream];
    uint32_t taken = StreamRingBytes - target.count;
    if (bytes < taken)
    {
        taken = bytes;
    }
    taken -= taken % FrameBytes;
    uint32_t tail = (target.head + target.count) % StreamRingBytes;
    for (uint32_t index = 0; index < taken; ++index)
    {
        target.data[tail] = data[index];
        tail = (tail + 1) % StreamRingBytes;
    }
    target.count += taken;
    if (taken != 0)
    {
        target.started = true;
        target.draining = false;
    }
    return taken;
}

uint32_t Mixer::Free(int32_t stream)
{
    Sync::SpinLockGuard guard(lock);
    return WritableLocked(stream) ? StreamRingBytes - streams[stream].count : 0;
}

uint32_t Mixer::Queued(int32_t stream)
{
    Sync::SpinLockGuard guard(lock);
    return ValidLocked(stream) ? streams[stream].count : 0;
}

void Mixer::BeginDrain(int32_t stream)
{
    Sync::SpinLockGuard guard(lock);
    if (ValidLocked(stream))
    {
        streams[stream].draining = true;
    }
}

bool Mixer::SetStreamVolume(int32_t stream, uint32_t volume)
{
    Sync::SpinLockGuard guard(lock);
    if (!ValidLocked(stream) || volume > MaxVolume)
    {
        return false;
    }
    streams[stream].volume = volume;
    return true;
}

uint32_t Mixer::StreamVolume(int32_t stream)
{
    Sync::SpinLockGuard guard(lock);
    return ValidLocked(stream) ? streams[stream].volume : 0;
}

uint32_t Mixer::Underruns(int32_t stream)
{
    Sync::SpinLockGuard guard(lock);
    return ValidLocked(stream) ? streams[stream].underruns : 0;
}

uint32_t Mixer::TotalUnderruns()
{
    Sync::SpinLockGuard guard(lock);
    return total_underruns;
}

void Mixer::SetMaster(uint32_t volume)
{
    Sync::SpinLockGuard guard(lock);
    master = volume > MaxVolume ? MaxVolume : volume;
}

uint32_t Mixer::Master()
{
    Sync::SpinLockGuard guard(lock);
    return master;
}

void Mixer::SetMuted(bool value)
{
    Sync::SpinLockGuard guard(lock);
    muted = value;
}

bool Mixer::Muted()
{
    Sync::SpinLockGuard guard(lock);
    return muted;
}

bool Mixer::HasQueued()
{
    Sync::SpinLockGuard guard(lock);
    for (const Stream& stream : streams)
    {
        if (stream.open && stream.count != 0)
        {
            return true;
        }
    }
    return false;
}

bool Mixer::Ready()
{
    Sync::SpinLockGuard guard(lock);
    bool queued = false;
    for (const Stream& stream : streams)
    {
        if (!stream.open)
        {
            continue;
        }
        if (stream.count < PeriodBytes && stream.started && !stream.draining)
        {
            return false;
        }
        queued = queued || stream.count != 0;
    }
    return queued;
}

void Mixer::MixPeriod(int16_t* out)
{
    int32_t sums[PeriodSamples] = {};
    Sync::SpinLockGuard guard(lock);
    for (Stream& stream : streams)
    {
        if (!stream.open)
        {
            continue;
        }
        const uint32_t bytes = stream.count < PeriodBytes ? stream.count : PeriodBytes;
        if (bytes < PeriodBytes && stream.started && !stream.draining)
        {
            ++stream.underruns;
            ++total_underruns;
            stream.started = false;
        }
        const auto volume = static_cast<int32_t>(stream.volume);
        for (uint32_t sample = 0; sample < bytes / sizeof(int16_t); ++sample)
        {
            sums[sample] += SampleAt(stream.data, stream.head + sample * sizeof(int16_t)) * volume;
        }
        stream.head = (stream.head + bytes) % StreamRingBytes;
        stream.count -= bytes;
        if (stream.closing && stream.count == 0)
        {
            stream.open = false;
        }
    }
    const int64_t gain = muted ? 0 : static_cast<int64_t>(master);
    for (uint32_t sample = 0; sample < PeriodSamples; ++sample)
    {
        out[sample] = Saturate(static_cast<int64_t>(sums[sample]) * gain /
                               static_cast<int64_t>(MaxVolume * MaxVolume));
    }
}

} // namespace FeatherOS::Audio
