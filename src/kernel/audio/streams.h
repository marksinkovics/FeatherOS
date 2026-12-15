#ifndef FEATHEROS_AUDIO_STREAMS_H
#define FEATHEROS_AUDIO_STREAMS_H

#include "kernel/audio/mixer.h"
#include "kernel/pipe.h"
#include "user/syscall_abi.h"

#include <stdint.h>

// The /dev/audio side of the sound stack: one mixer stream per open file.
namespace FeatherOS::Audio::Streams
{

Mixer& SharedMixer();
// Set once a backend plays the mixer; until then opens fail with NoDevice.
void SetPlayer(void (*wake)());
bool Present();
// A stream index, or a syscall error.
uint64_t Open();
// Whatever the stream still holds plays out before its slot frees.
void Close(int32_t stream);
uint64_t Write(int32_t stream, const void* buffer, uint64_t length,
               Pipes::InterruptCheck interrupted, bool nonblocking);
int16_t PollEvents(int32_t stream);
// The argument is the request's own value; GetInfo fills info instead.
uint64_t Control(int32_t stream, uint64_t request, uint64_t argument, User::AudioInfo* info,
                 Pipes::InterruptCheck interrupted);
// The player calls this after each period it mixed.
void Played();

} // namespace FeatherOS::Audio::Streams

#endif
