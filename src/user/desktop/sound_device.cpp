#include "sound_device.h"

#include <errno.h>
#include <fcntl.h>
#include <featheros/audio.h>
#include <sys/ioctl.h>
#include <unistd.h>

namespace FeatherOS::Desktop
{

// Each open takes one of the mixer's streams, so the device is held only for the request.
SoundState ReadSoundDevice()
{
    SoundState state;
    const int device = open("/dev/audio", O_WRONLY | O_CLOEXEC);
    if (device < 0)
    {
        if (errno == EACCES || errno == EPERM)
        {
            state.reason = "Only the person at the computer can use sound";
        }
        else if (errno == EBUSY)
        {
            state.reason = "Sound is busy";
        }
        return state;
    }
    const int master = ioctl(device, AUDIO_GET_MASTER, 0UL);
    close(device);
    if (master >= 0)
    {
        const auto value = static_cast<unsigned long>(master);
        state = {true, static_cast<uint32_t>(value & 0xFFUL), (value & AUDIO_MUTED) != 0, {}};
    }
    return state;
}

bool WriteSoundDevice(uint32_t volume, bool muted)
{
    const int device = open("/dev/audio", O_WRONLY | O_CLOEXEC);
    if (device < 0)
    {
        return false;
    }
    const unsigned long value = volume | (muted ? AUDIO_MUTED : 0UL);
    const bool done = ioctl(device, AUDIO_SET_MASTER, value) == 0;
    close(device);
    return done;
}

} // namespace FeatherOS::Desktop
