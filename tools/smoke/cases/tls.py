from smoke.boot import PANIC_MARKER
from smoke.cases.base import SHELL_TIMEOUT_SECONDS, Case
from smoke.hosts.tls import TLS_HELLO, TLS_NAME, TlsServer
from smoke.script import Lines, WaitFor

BUNDLE_SIZE = 189475

TLS_INPUT = (
    "wc -c /system/etc/ssl/cert.pem\n"
    "echo 10.0.2.2 good.featheros.test other.featheros.test >> /etc/hosts\n"
    "fetch -o /tmp/ca.pem http://10.0.2.2:{plain}/ca.pem\n"
    "fetch --cacert /tmp/ca.pem https://good.featheros.test:{trusted}/hello\n"
    "fetch --cacert /tmp/ca.pem https://good.featheros.test:{trusted12}/hello\n"
    "fetch --cacert /tmp/ca.pem https://good.featheros.test:{trusted}/moved\n"
    "fetch --cacert /tmp/ca.pem -o /tmp/big https://good.featheros.test:{trusted}/big\n"
    "fetch -o /tmp/big.plain http://10.0.2.2:{plain}/big\n"
    "cmp /tmp/big /tmp/big.plain\necho big-compared\n"
    "fetch https://good.featheros.test:{trusted}/hello\n"
    "fetch --cacert /tmp/ca.pem https://good.featheros.test:{rogue}/hello\n"
    "fetch --cacert /tmp/ca.pem https://other.featheros.test:{trusted}/hello\n"
    "fetch --cacert /tmp/ca.pem https://good.featheros.test:{trusted}/downgrade\n"
    "fetch --cacert /tmp/nothing https://good.featheros.test:{trusted}/hello\n"
    "fetch --cacert /tmp/ca.pem https://good.featheros.test:{plain}/hello\n"
    "fetch -k https://good.featheros.test:{rogue}/hello\n"
    "echo tls-done\n"
)


class Tls(Case):
    timeout = SHELL_TIMEOUT_SECONDS
    serial_input = True
    passed = (
        "fetch read https over TLS 1.3 and 1.2 against a throwaway CA, and "
        "refused an unknown root, a wrong host name, a downgrade redirect "
        "and a missing bundle"
    )

    def Start(self):
        self.server = TlsServer()

    def Script(self, session):
        text = (
            TLS_INPUT.replace("{plain}", str(self.server.plain_port))
            .replace("{trusted}", str(self.server.trusted_port))
            .replace("{trusted12}", str(self.server.trusted12_port))
            .replace("{rogue}", str(self.server.rogue_port))
        )
        return [WaitFor("dhcp: leased")] + Lines(text.encode())

    def Markers(self):
        return (b"\ntls-done", PANIC_MARKER.encode())

    def Stop(self):
        self.server.Close()

    def Check(self, result):
        output = result.output
        if f"{BUNDLE_SIZE} /system/etc/ssl/cert.pem" not in output:
            return f"the system bundle is not {BUNDLE_SIZE} bytes" + (
                result.limit_note
            )
        if "tls-done" not in output:
            return f"the script did not finish{result.limit_note}"
        lines = [line.rstrip("\r") for line in output.splitlines()]
        hello = TLS_HELLO.strip()
        if lines.count(hello) != 4:
            return f"expected 4 bodies of {hello!r}, saw {lines.count(hello)}"
        compared = (
            lines.index("big-compared") if "big-compared" in lines else 2
        )
        if not lines[compared - 2].endswith("cmp /tmp/big /tmp/big.plain"):
            between = lines[compared - 2 : compared]
            return f"cmp of the two copies printed {between}"
        prefix = f"fetch: certificate for {TLS_NAME} refused: "
        refused = [line for line in lines if line.startswith(prefix)]
        if sum("not correctly signed" in line for line in refused) != 2:
            return f"expected 2 unknown-root refusals, saw {refused}"
        if sum("does not match" in line for line in refused) != 0:
            return (
                f"unexpected host name refusal for the right name: {refused}"
            )
        wrong_host = [
            line
            for line in lines
            if line.startswith(
                "fetch: certificate for other.featheros.test refused: "
            )
        ]
        if len(wrong_host) != 1 or "does not match" not in wrong_host[0]:
            return f"expected one wrong-host refusal, saw {wrong_host}"
        for expected in (
            "fetch: refusing a redirect from https to http",
            "fetch: /tmp/nothing: ",
        ):
            if not any(line.startswith(expected) for line in lines):
                return f"missing output: {expected}"
        if not any(line.startswith("fetch: handshake: ") for line in lines):
            return "no handshake error for an http server on the TLS client"
        return None
