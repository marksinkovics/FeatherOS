#ifndef FEATHEROS_USER_DESKTOP_SOUND_DEVICE_H
#define FEATHEROS_USER_DESKTOP_SOUND_DEVICE_H

#include <stdint.h>

#include <string>

namespace FeatherOS::Desktop
{

// The sound card's master as the menu bar and the Sound pane show it; `reason` says why there is
// none.
struct SoundState
{
    bool present = false;
    uint32_t volume = 0;
    bool muted = false;
    std::string reason = "No sound device";
    bool operator==(const SoundState&) const = default;
};

SoundState ReadSoundDevice();
bool WriteSoundDevice(uint32_t volume, bool muted);

} // namespace FeatherOS::Desktop

#endif
