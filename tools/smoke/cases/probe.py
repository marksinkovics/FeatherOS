import os
import threading

from probe_server import LoadSecret, ProbeServer

from smoke.boot import PANIC_MARKER
from smoke.cases.base import SHELL_TIMEOUT_SECONDS, Case

COMMAND = "nicdbg stats"
EXPECTED = "interrupts="
KERNEL_NOTICE = "remote probe active"


class Probe(Case):
    """The probe init starts from /system/probe.conf (build.sh: PROBE_PORT,
    PROBE_SECRET_FILE) reaches the harness's server and runs one command."""

    timeout = SHELL_TIMEOUT_SECONDS
    serial_input = True
    passed = "the started probe ran a command for the host's probe server"

    def Start(self):
        port = int(os.environ["PROBE_PORT"])
        secret = LoadSecret(os.environ["PROBE_SECRET_FILE"])
        self.server = ProbeServer("127.0.0.1", port, secret)
        self.result = None
        self.error = None
        self.done = threading.Event()
        threading.Thread(target=self.Drive, daemon=True).start()

    def Drive(self):
        try:
            self.result = self.server.Run(COMMAND, timeout=120, wait=200)
        except (ConnectionError, ValueError) as error:
            self.error = str(error)
        self.done.set()

    def Markers(self):
        return (PANIC_MARKER.encode(),)

    def Finished(self, clean_output):
        return self.done.is_set()

    def Stop(self):
        self.server.Close()

    def Check(self, result):
        if KERNEL_NOTICE not in result.output:
            return f"no {KERNEL_NOTICE!r} line in the boot log"
        if self.error is not None:
            return f"probe server: {self.error}"
        if self.result is None:
            return "the probe never answered"
        status, output = self.result
        text = output.decode("utf-8", "replace")
        if status != 0 or EXPECTED not in text:
            return f"probe: {COMMAND!r} gave {status}: {text[:300]!r}"
        return None
