import json
import os
import tempfile

from smoke.boot import DHCP_LEASED_MESSAGE, PANIC_MARKER
from smoke.cases.base import INPUT_TIMEOUT_SECONDS, Case
from smoke.qemu import OpenQmpChannel, SendQmpKeys
from smoke.terminal import SHELL_PROMPT

# QEMU's sendkey names are the US keys' positions; what they type is the
# layout's. UK: Shift+3 is the pound sign and Shift+' the at sign.
# Hungarian: the 0 key is o-umlaut, AltGr+V the at sign, AltGr+9 a dead acute
# that joins the next a, and the key at US Y's place is z.
LAYOUTS = {
    "gb": (("shift-3", "shift-apostrophe"), "\u00a3@"),
    "hu": (("0", "alt_r-v", "alt_r-9", "a", "y"), "\u00f6@\u00e1z"),
}
DONE = b"\r\ndone\r\n"


class Keymap(Case):
    """Types on QEMU's keyboard through QMP and reads what the shell echoes."""

    timeout = INPUT_TIMEOUT_SECONDS
    passed = "the layout's keys typed their characters at the shell"

    def __init__(self, args):
        super().__init__(args)
        self.directory = tempfile.TemporaryDirectory(prefix="fq-")
        self.socket_path = os.path.join(self.directory.name, "qmp.sock")
        self.connection = None
        self.channel = None
        self.command_id = 2
        self.sent = False
        self.redrawn = False
        self.error = None
        self.keys, self.expected = LAYOUTS.get(args.keymap, LAYOUTS["gb"])

    def QmpSocket(self):
        return self.socket_path

    def Markers(self):
        return (DONE, PANIC_MARKER.encode())

    def OnOutput(self, session, clean_output):
        try:
            lease = clean_output.find(DHCP_LEASED_MESSAGE)
            if not self.sent and lease >= 0:
                if self.channel is None:
                    self.connection, self.channel = OpenQmpChannel(
                        self.socket_path
                    )
                if SHELL_PROMPT.search(clean_output, lease):
                    self.sent = True
                    self.SendKeys(
                        ("e", "c", "h", "o", "spc", *self.keys, "ret")
                        + (
                            "e",
                            "c",
                            "h",
                            "o",
                            "spc",
                            "d",
                            "o",
                            "n",
                            "e",
                            "ret",
                        )
                    )
                elif not self.redrawn and SHELL_PROMPT.search(clean_output):
                    self.SendKeys(("ret",))
                    self.redrawn = True
        except (OSError, RuntimeError, json.JSONDecodeError) as error:
            self.error = str(error)
            self.sent = True

    def SendKeys(self, keys):
        self.command_id = SendQmpKeys(self.channel, self.command_id, keys)

    def Stop(self):
        if self.channel is not None:
            self.channel.close()
        if self.connection is not None:
            self.connection.close()
        self.directory.cleanup()

    def Check(self, result):
        if self.error is not None:
            return f"could not inject QEMU keyboard input: {self.error}"
        lines = [line.rstrip("\r") for line in result.output.split("\n")]
        if lines.count(self.expected) != 1:
            return f"the shell did not echo {self.expected!r} on its own line"
        return None
