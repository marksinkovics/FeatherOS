#ifndef FEATHEROS_AUDIO_MIXER_H
#define FEATHEROS_AUDIO_MIXER_H

#include "kernel/audio/format.h"
#include "kernel/sync/spinlock.h"

#include <stdint.h>

namespace FeatherOS::Audio
{

// Up to MaxStreams byte rings of whole frames, summed with saturation into one period at a time.
// Volumes are linear, 0 to MaxVolume; the master applies after the streams are summed.
class Mixer
{
public:
    // A stream index, or -1 when every slot is taken.
    int32_t Open();
    // Discards whatever the stream still holds.
    void Close(int32_t stream);
    // Plays out what the stream holds, then frees its slot; it takes no more writes.
    void CloseWhenDrained(int32_t stream);
    // Takes whole frames only; returns the bytes taken.
    uint32_t Write(int32_t stream, const uint8_t* data, uint32_t bytes);
    uint32_t Free(int32_t stream);
    uint32_t Queued(int32_t stream);
    // Running dry after a drain request is the expected end, not an underrun; a write ends it.
    void BeginDrain(int32_t stream);
    bool SetStreamVolume(int32_t stream, uint32_t volume);
    uint32_t StreamVolume(int32_t stream);
    uint32_t Underruns(int32_t stream);
    uint32_t TotalUnderruns();
    void SetMaster(uint32_t volume);
    uint32_t Master();
    void SetMuted(bool muted);
    bool Muted();
    bool HasQueued();
    // Some stream has data, and no playing stream holds less than a period (it may be empty while
    // its writer is one write behind a sibling): mixing early would be an underrun.
    bool Ready();
    // Fills PeriodSamples interleaved samples; silence where the streams run short.
    void MixPeriod(int16_t* out);

private:
    struct Stream
    {
        bool open = false;
        bool started = false;
        bool draining = false;
        bool closing = false;
        uint32_t volume = MaxVolume;
        uint32_t head = 0;
        uint32_t count = 0;
        uint32_t underruns = 0;
        uint8_t data[StreamRingBytes] = {};
    };

    bool ValidLocked(int32_t stream) REQUIRES(lock);
    bool WritableLocked(int32_t stream) REQUIRES(lock);

    Sync::SpinLock lock;
    Stream streams[MaxStreams] GUARDED_BY(lock);
    uint32_t master GUARDED_BY(lock) = MaxVolume;
    bool muted GUARDED_BY(lock) = false;
    uint32_t total_underruns GUARDED_BY(lock) = 0;
};

} // namespace FeatherOS::Audio

#endif
