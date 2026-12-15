#ifndef FEATHEROS_AUDIO_AUDIO_H
#define FEATHEROS_AUDIO_AUDIO_H

namespace FeatherOS::Audio
{

// Probes PCI for a sound device and starts the player task; false when there is none.
bool Initialize(const void* platform_data);
// Stops the device's DMA for good, before power-off or restart.
void Shutdown();

} // namespace FeatherOS::Audio

#endif
