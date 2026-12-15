#ifndef FEATHEROS_LIBC_FEATHEROS_AUDIO_H
#define FEATHEROS_LIBC_FEATHEROS_AUDIO_H

#include <stdint.h>
#include <sys/cdefs.h>

// /dev/audio plays sound: each open (write-only) is one stream of 48 kHz stereo signed 16-bit
// little-endian frames, written whole with write, which blocks while the stream is full unless
// O_NONBLOCK is set (EAGAIN). poll reports POLLOUT when a frame fits. Up to eight streams are
// mixed. Only the console session's user and root may open it. ioctl requests:
//   AUDIO_GET_INFO          (struct audio_info*) the format, volumes and underrun counts.
//   AUDIO_SET_STREAM_VOLUME (unsigned long 0-100) this stream's volume.
//   AUDIO_GET_MASTER        returns the master volume, plus AUDIO_MUTED when muted.
//   AUDIO_SET_MASTER        (unsigned long 0-100, plus AUDIO_MUTED) the master volume.
//   AUDIO_DRAIN             (0) waits until the stream has played out.
#define AUDIO_GET_INFO 0x4100UL
#define AUDIO_SET_STREAM_VOLUME 0x4101UL
#define AUDIO_GET_MASTER 0x4102UL
#define AUDIO_SET_MASTER 0x4103UL
#define AUDIO_DRAIN 0x4104UL
#define AUDIO_MAX_VOLUME 100UL
#define AUDIO_MUTED 0x100UL

struct audio_info
{
    uint32_t sample_rate;
    uint32_t channels;
    uint32_t period_frames;
    uint32_t stream_volume;
    uint32_t master_volume;
    uint32_t muted;
    uint32_t underruns;
    uint32_t total_underruns;
};

#endif
