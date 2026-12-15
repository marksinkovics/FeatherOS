#ifndef FEATHEROS_AUDIO_BACKEND_H
#define FEATHEROS_AUDIO_BACKEND_H

#include <stdint.h>

namespace FeatherOS::Audio
{

// One playback stream on a device, fed PeriodSamples at a time. The engine keeps at most
// PeriodCount periods with the device.
class Backend
{
public:
    // Called with the first periods already submitted.
    virtual bool Start() = 0;
    // Stops the DMA; every submitted period counts as returned afterwards.
    virtual void Stop() = 0;
    virtual bool Submit(const int16_t* samples) = 0;
    // The periods the device finished since the last call.
    virtual uint32_t Reclaim() = 0;

protected:
    Backend() = default;
    ~Backend() = default;
    Backend(const Backend&) = default;
    Backend& operator=(const Backend&) = default;
};

} // namespace FeatherOS::Audio

#endif
