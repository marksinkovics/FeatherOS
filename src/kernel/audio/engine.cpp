#include "engine.h"

namespace FeatherOS::Audio
{

Engine::Engine(Mixer& mixer, Backend& backend) : mixer(mixer), backend(backend) {}

bool Engine::SubmitOne()
{
    int16_t samples[PeriodSamples];
    mixer.MixPeriod(samples);
    if (!backend.Submit(samples))
    {
        return false;
    }
    ++in_flight;
    return true;
}

void Engine::Pump()
{
    if (shut_down)
    {
        return;
    }
    const uint32_t done = backend.Reclaim();
    in_flight -= done < in_flight ? done : in_flight;
    // Once the device ran dry, a part is better than nothing.
    while (in_flight < PeriodCount &&
           (mixer.Ready() || (in_flight == 0 && running && mixer.HasQueued())))
    {
        if (!SubmitOne())
        {
            break;
        }
    }
    if (!running && in_flight != 0)
    {
        running = backend.Start();
        if (!running)
        {
            backend.Stop();
            in_flight = 0;
        }
    }
    else if (running && in_flight == 0)
    {
        backend.Stop();
        running = false;
    }
}

void Engine::Shutdown()
{
    if (running || in_flight != 0)
    {
        backend.Stop();
    }
    running = false;
    in_flight = 0;
    shut_down = true;
}

bool Engine::Running() const
{
    return running;
}

uint32_t Engine::InFlight() const
{
    return in_flight;
}

} // namespace FeatherOS::Audio
