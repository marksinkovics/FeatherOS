import os
import re
import struct
import tempfile

from smoke.cases.shell.part import Part
from smoke.qemu import NETDEV, OpenQmpChannel, SendQmpCommand
from smoke.script import WaitFor, WaitUntil

# The guest's NIC takes QEMU's default address.
GUEST_MAC = bytes.fromhex("525400123456")
BROADCAST = b"\xff" * 6
WRITTEN_BYTES = 2097152

SHOW = "cat /proc/diskstats"
SHOW_NET = "cat /proc/netstat"
DISK_LINE = re.compile(r"^(\w+) (\d+) (\d+) (\d+)\r?$", re.MULTILINE)
NET_LINE = re.compile(
    r"^eth0 ([01]) (\d+) (\d+) (\d+) (\d+) (\d+)\r?$", re.MULTILINE
)


def ReadCapture(data, limit):
    """The frames whose records end at or before limit bytes of a pcap file
    QEMU's filter-dump writes, with the offset each ends at."""
    data = data[:limit]
    if len(data) < 24:
        return []
    magic = struct.unpack_from("<I", data, 0)[0]
    order = "<" if magic == 0xA1B2C3D4 else ">"
    frames = []
    offset = 24
    while offset + 16 <= len(data):
        length = struct.unpack_from(order + "I", data, offset + 8)[0]
        end = offset + 16 + length
        if end > len(data):
            break
        frames.append((end, data[offset + 16 : end]))
        offset = end
    return frames


def Window(frames, first, last):
    return [frame for end, frame in frames if first < end <= last]


def Accepted(frame):
    destination = frame[:6]
    return (
        destination == GUEST_MAC
        or destination == BROADCAST
        or destination[:2] == b"\x33\x33"
    )


class Counters:
    """T45: the guest's counters against what QEMU saw. The disk's written
    sectors times its sector size equal the growth of the drive's wr_bytes
    (QMP query-blockstats); the packet and byte counters equal the frames in
    the capture of the user network (filter-dump), as the guest sent them and
    accepted them."""

    def __init__(self):
        self.directory = tempfile.TemporaryDirectory(prefix="fq-")
        self.socket_path = os.path.join(self.directory.name, "qmp.sock")
        self.capture_path = os.path.join(self.directory.name, "net.pcap")
        self.connection = None
        self.channel = None
        self.next_id = 2
        self.samples = []
        self.capture = b""
        self.error = None
        self.part = Part(
            self.Script(),
            ("4 packets transmitted, 4 received, 0% packet loss",),
            check=self.Check,
        )

    def Script(self):
        return [
            b"sleep 1\n",
            f"{SHOW}\n".encode(),
            f"{SHOW_NET}\n".encode(),
            WaitFor("eth0 ", fresh=True),
            WaitUntil(self.Sample),
            b"cp /samples/extents.bin /samples/counters.bin\n",
            b"sync\n",
            b"ping -c 4 10.0.2.2\n",
            b"sleep 1\n",
            f"{SHOW}\n".encode(),
            f"{SHOW_NET}\n".encode(),
            WaitFor("eth0 ", fresh=True),
            WaitUntil(self.Sample),
            b"rm /samples/counters.bin\n",
        ]

    def QemuArguments(self):
        return [
            "-object",
            f"filter-dump,id=capture,netdev={NETDEV},file={self.capture_path}",
        ]

    def Stop(self):
        if self.channel is not None:
            self.channel.close()
        if self.connection is not None:
            self.connection.close()
        # The harness stops the case before Check runs.
        try:
            with open(self.capture_path, "rb") as capture:
                self.capture = capture.read()
        except OSError:
            pass
        self.directory.cleanup()

    def Request(self, execute):
        if self.channel is None:
            self.connection, self.channel = OpenQmpChannel(self.socket_path)
        self.next_id += 1
        return SendQmpCommand(self.channel, self.next_id, execute)["return"]

    def Sample(self):
        try:
            stats = [
                entry["stats"]["wr_bytes"]
                for entry in self.Request("query-blockstats")
                if entry.get("device") == "featheros_disk"
            ]
            if len(stats) != 1:
                raise RuntimeError("no statistics for featheros_disk")
            self.samples.append((stats[0], os.path.getsize(self.capture_path)))
        except (OSError, RuntimeError, KeyError, ValueError) as error:
            self.error = f"could not sample QEMU: {error}"
            self.samples.append((0, 0))
        return True

    def Check(self, result):
        if self.error is not None:
            return self.error
        sections = result.output.split(SHOW)[1:]
        if len(sections) < 2 or len(self.samples) != 2:
            return "the counters part did not show /proc twice"
        disks = [DISK_LINE.search(section) for section in sections[:2]]
        nets = [NET_LINE.search(section) for section in sections[:2]]
        if None in disks or None in nets:
            return "the counters part's diskstats or netstat is malformed"
        sector = int(disks[0].group(2))
        written = (int(disks[1].group(4)) - int(disks[0].group(4))) * sector
        wr_bytes = self.samples[1][0] - self.samples[0][0]
        if written != wr_bytes or written < WRITTEN_BYTES:
            return (
                f"written_sectors grew by {written} bytes and QEMU's wr_bytes "
                f"by {wr_bytes}, after writing at least {WRITTEN_BYTES}"
            )
        frames = Window(
            ReadCapture(self.capture, self.samples[1][1]),
            self.samples[0][1],
            self.samples[1][1],
        )
        sent = [frame for frame in frames if frame[6:12] == GUEST_MAC]
        received = [
            frame
            for frame in frames
            if frame[6:12] != GUEST_MAC and Accepted(frame)
        ]
        before = [int(value) for value in nets[0].groups()[1:]]
        after = [int(value) for value in nets[1].groups()[1:]]
        grown = [now - was for now, was in zip(after, before)]
        expected = [
            sum(len(frame) for frame in received),
            len(received),
            sum(len(frame) for frame in sent),
            len(sent),
        ]
        if grown[:4] != expected or len(sent) < 4:
            return (
                "netstat grew by rx_bytes, rx_packets, tx_bytes, tx_packets "
                f"{grown[:4]} and the capture shows {expected}"
            )
        return None
