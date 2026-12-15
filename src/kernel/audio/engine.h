#ifndef FEATHEROS_AUDIO_ENGINE_H
#define FEATHEROS_AUDIO_ENGINE_H

#include "kernel/audio/backend.h"
#include "kernel/audio/mixer.h"

#include <stdint.h>

namespace FeatherOS::Audio
{

// Moves mixed periods into a backend. Not locked: one task calls Pump, and Shutdown runs after
// that task stopped or from it.
class Engine
{
public:
    Engine(Mixer& mixer, Backend& backend);
    // Starts the device when a stream has data and stops it once everything played out.
    void Pump();
    // Stops the DMA for good.
    void Shutdown();
    bool Running() const;
    uint32_t InFlight() const;

private:
    bool SubmitOne();

    Mixer& mixer;
    Backend& backend;
    uint32_t in_flight = 0;
    bool running = false;
    bool shut_down = false;
};

} // namespace FeatherOS::Audio

#endif
