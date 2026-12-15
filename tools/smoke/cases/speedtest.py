import re

from smoke.boot import PANIC_MARKER
from smoke.cases.base import SHELL_TIMEOUT_SECONDS, Case
from smoke.hosts.http import HTTP_LINES, HttpServer
from smoke.script import Lines, WaitFor

SPEEDTEST_INPUT = (
    "speedtest http://10.0.2.2:{port}/lines\n"
    "speedtest -6 http://[fec0::2]:{port}/chunked\n"
    "speedtest -4 10.0.2.2:{port}/moved\n"
    "speedtest -t 2.5 http://10.0.2.2:{port}/stream\n"
    "speedtest http://10.0.2.2:{port}/missing\n"
    "speedtest -h\n"
    "echo speedtest-done\n"
)
RATE = r" bytes in (\d+\.\d\d) s, \d+\.\d\d MB/s, \d+\.\d\d Mb/s"
FINAL = re.compile(r"^speedtest: (\d+)" + RATE + r"\r?$", re.MULTILINE)
PROGRESS = re.compile(r"^(\d+)" + RATE + r"\r?$", re.MULTILINE)


class Speedtest(Case):
    timeout = SHELL_TIMEOUT_SECONDS
    serial_input = True
    passed = "speedtest downloaded over IPv4 and IPv6 and stopped on time"

    def Start(self):
        self.http_server = HttpServer()

    def Script(self, session):
        text = SPEEDTEST_INPUT.replace("{port}", str(self.http_server.port))
        return [WaitFor("dhcp: leased")] + Lines(text.encode())

    def Markers(self):
        return (b"\nspeedtest-done", PANIC_MARKER.encode())

    def Stop(self):
        self.http_server.Close()

    def Check(self, result):
        output = result.output
        finals = FINAL.findall(output)
        sizes = [int(size) for size, _ in finals]
        chunked = len("chunks arrive in order\n")
        landed = len("landed via moved\n")
        if sizes[:3] != [len(HTTP_LINES), chunked, landed] or len(sizes) != 4:
            return f"speedtest sizes {sizes}"
        stream_size, seconds = sizes[3], float(finals[3][1])
        if stream_size == 0 or not 2.5 <= seconds < 10:
            return f"speedtest -t: {stream_size} bytes in {seconds} s"
        progress = PROGRESS.findall(output)
        if len(progress) < 2:
            return f"speedtest progress lines {progress}"
        for line in (
            "speedtest: 404 Not Found",
            "usage: speedtest [-4 | -6] [-t seconds] url",
        ):
            if line not in output:
                return f"missing output: {line}"
        return None
