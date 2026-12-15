import math
import os
import struct

from smoke.boot import PANIC_MARKER
from smoke.cases.base import Case
from smoke.script import Lines

DONE = "SOUND-DONE"
FULL_INFO = "beep: 48000 Hz, 2 channels, master 100, underruns 0 of 0"
NO_UNDERRUNS = "underruns 0 of 0"
SOUND_INPUT = (
    b"beep -f 440 -d 400 -i\n"
    b"beep -f 660 -d 400 -v 50 -i\n"
    b"beep -f 880 -d 400 -M mute -i\n"
    b"beep -M 100 -f 523 -f 1000 -d 400 -i\n"
    b"beep -f 300 -d 300\n"
    b"sleep 1\n"
    b"beep -M 100 -d 1\n"
    b"beep -w /tmp/tone.wav -f 750 -d 400\n"
    b"play /tmp/tone.wav\n"
    b"sleep 1\n"
    b"echo sound-done | upper\n"
)
AMPLITUDE = 16000
WINDOW = 960
MINIMUM_WINDOWS = 8


def ReadWav(path):
    """Returns the left channel; QEMU may die before it fixes the header's
    sizes, so the data chunk runs to the end of the file."""
    with open(path, "rb") as stream:
        data = stream.read()
    if data[:4] != b"RIFF" or data[8:12] != b"WAVE":
        return None
    offset = 12
    while offset + 8 <= len(data):
        kind, size = struct.unpack_from("<4sI", data, offset)
        if kind == b"fmt ":
            channels, rate = struct.unpack_from("<HI", data, offset + 10)
            bits = struct.unpack_from("<H", data, offset + 22)[0]
            if (channels, rate, bits) != (2, 48000, 16):
                return None
        if kind == b"data":
            body = data[offset + 8 :]
            count = len(body) // 4
            frames = struct.unpack_from(f"<{count * 2}h", body)
            return frames[0::2]
        offset += 8 + size
    return None


def Amplitude(samples, frequency):
    coefficient = 2 * math.cos(2 * math.pi * frequency / 48000)
    previous = before = 0.0
    for sample in samples:
        previous, before = sample + coefficient * previous - before, previous
    power = (
        previous * previous + before * before - coefficient * previous * before
    )
    return 2 * math.sqrt(max(power, 0.0)) / len(samples)


def Near(value, expected):
    return abs(value - expected) <= expected * 0.15


class Sound(Case):
    """beep through virtio-sound into QEMU's wav audiodev: tones at stream
    volume 100 and 50, a muted master, two streams mixed, and `play` on a
    22050 Hz mono file."""

    serial_input = True
    timeout = 120
    passed = (
        "full, half, muted, mixed and played-file tones reached the wav file"
    )

    def WavPath(self):
        return os.path.join(self.args.build_dir, "sound-output.wav")

    def Start(self):
        if os.path.exists(self.WavPath()):
            os.remove(self.WavPath())

    def QemuArguments(self):
        return [
            "-audiodev",
            f"wav,id=sound0,path={self.WavPath()},out.frequency=48000"
            ",out.channels=2,out.format=s16",
            "-device",
            "virtio-sound-pci,audiodev=sound0,streams=1",
        ]

    def Script(self, session):
        return Lines(SOUND_INPUT)

    def Markers(self):
        return (DONE.encode(), PANIC_MARKER.encode())

    def Check(self, result):
        output = result.output
        if "Audio: virtio-sound output ready" not in output:
            return "the kernel did not find the virtio-sound device"
        if output.count(FULL_INFO) < 3 or output.count(NO_UNDERRUNS) < 4:
            return f"expected '{FULL_INFO}' three times and no underruns"
        if "\nplay: " in output:
            return "play did not play the generated wav file"
        if DONE not in output:
            return "the beep session did not finish"
        if not os.path.exists(self.WavPath()):
            return "QEMU wrote no wav file"
        left = ReadWav(self.WavPath())
        if left is None:
            return "the wav file is not 48 kHz stereo 16-bit"
        counts = {"full": 0, "half": 0, "muted": 0, "mixed": 0, "file": 0}
        for start in range(0, len(left) - WINDOW, WINDOW):
            window = left[start : start + WINDOW]
            levels = {
                f: Amplitude(window, f)
                for f in (440, 523, 660, 750, 880, 1000)
            }
            if Near(levels[440], AMPLITUDE):
                counts["full"] += 1
            if Near(levels[660], AMPLITUDE / 2):
                counts["half"] += 1
            if Near(levels[750], AMPLITUDE):
                counts["file"] += 1
            if levels[880] > AMPLITUDE / 4:
                counts["muted"] += 1
            if Near(levels[523], AMPLITUDE) and Near(levels[1000], AMPLITUDE):
                counts["mixed"] += 1
        if counts["muted"] != 0:
            return f"the muted tone is audible in {counts['muted']} windows"
        for kind in ("full", "half", "mixed", "file"):
            if counts[kind] < MINIMUM_WINDOWS:
                return f"too few {kind} tone windows: {counts}"
        return None
