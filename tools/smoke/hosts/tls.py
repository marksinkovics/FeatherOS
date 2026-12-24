import os
import shutil
import socket
import ssl
import subprocess
import tempfile
import threading

TLS_HELLO = "hello over tls\n"
TLS_BIG_SIZE = 200000
TLS_NAME = "good.featheros.test"
TLS_OTHER_NAME = "other.featheros.test"


def TlsBig():
    block = "0123456789abcdef" * 4
    return (block * (TLS_BIG_SIZE // len(block) + 1))[:TLS_BIG_SIZE]


def Openssl(*arguments, directory):
    subprocess.run(
        ["openssl", *arguments],
        cwd=directory,
        check=True,
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
    )


EC_KEY = (
    "-newkey",
    "ec",
    "-pkeyopt",
    "ec_paramgen_curve:prime256v1",
    "-nodes",
)


def MakeChain(directory, prefix, name):
    """A throwaway CA and a leaf certificate it signs for name, as
    <prefix>-ca.pem, <prefix>-leaf.pem and <prefix>-leaf.key."""
    ca = f"{prefix}-ca"
    leaf = f"{prefix}-leaf"
    Openssl(
        "req", "-x509", *EC_KEY, "-keyout", f"{ca}.key", "-out", f"{ca}.pem",
        "-days", "30", "-subj", f"/CN=FeatherOS test CA {prefix}",
        "-addext", "basicConstraints=critical,CA:TRUE",
        "-addext", "keyUsage=critical,keyCertSign,cRLSign",
        directory=directory,
    )  # fmt: skip
    Openssl(
        "req", *EC_KEY, "-keyout", f"{leaf}.key", "-out", f"{leaf}.csr",
        "-subj", f"/CN={name}",
        directory=directory,
    )  # fmt: skip
    with open(os.path.join(directory, f"{leaf}.ext"), "w") as extension:
        extension.write(
            f"subjectAltName=DNS:{name}\nbasicConstraints=CA:FALSE\n"
            "extendedKeyUsage=serverAuth\nkeyUsage=digitalSignature\n"
        )
    Openssl(
        "x509", "-req", "-in", f"{leaf}.csr", "-CA", f"{ca}.pem",
        "-CAkey", f"{ca}.key", "-CAcreateserial", "-days", "30",
        "-out", f"{leaf}.pem", "-extfile", f"{leaf}.ext",
        directory=directory,
    )  # fmt: skip


class TlsServer:
    """Serves GET /hello (a short body), /big (TLS_BIG_SIZE bytes), /moved
    (a redirect to /hello) and /downgrade (a redirect to plain http) over TLS
    on trusted_port (TLS 1.3 or 1.2) and trusted12_port (1.2 only) with a
    certificate for TLS_NAME from a throwaway CA, and
    on rogue_port with one for TLS_NAME from another CA; serves the first
    CA's certificate in plain HTTP as /ca.pem on plain_port. All on the
    host's 127.0.0.1, which the guest reaches as 10.0.2.2. Counts the
    handshakes that failed."""

    def __init__(self):
        self.directory = tempfile.mkdtemp(prefix="featheros-tls-")
        self.failed_handshakes = 0
        self.sockets = []
        MakeChain(self.directory, "good", TLS_NAME)
        MakeChain(self.directory, "rogue", TLS_NAME)
        with open(os.path.join(self.directory, "good-ca.pem"), "rb") as file:
            self.ca = file.read()
        self.plain_port = self.Listen(None)
        self.trusted_port = self.Listen("good")
        self.trusted12_port = self.Listen(
            "good", version=ssl.TLSVersion.TLSv1_2
        )
        self.rogue_port = self.Listen("rogue")

    def Listen(self, prefix, version=None):
        context = None
        if prefix is not None:
            context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
            if version is not None:
                context.maximum_version = version
            context.load_cert_chain(
                os.path.join(self.directory, f"{prefix}-leaf.pem"),
                os.path.join(self.directory, f"{prefix}-leaf.key"),
            )
        listener = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        listener.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        listener.bind(("127.0.0.1", 0))
        listener.listen()
        self.sockets.append(listener)
        threading.Thread(
            target=self.Serve, args=(listener, context), daemon=True
        ).start()
        return listener.getsockname()[1]

    def Serve(self, listener, context):
        while True:
            try:
                connection, _ = listener.accept()
            except OSError:
                return
            threading.Thread(
                target=self.Handle, args=(connection, context), daemon=True
            ).start()

    def Handle(self, connection, context):
        try:
            connection.settimeout(20)
            if context is not None:
                try:
                    connection = context.wrap_socket(
                        connection, server_side=True
                    )
                except (ssl.SSLError, OSError):
                    self.failed_handshakes += 1
                    return
            request = b""
            while b"\r\n\r\n" not in request:
                chunk = connection.recv(4096)
                if not chunk:
                    return
                request += chunk
            path = request.split(b" ")[1].decode()
            status, headers, body = "200 OK", "", b""
            if path == "/hello":
                body = TLS_HELLO.encode()
            elif path == "/big":
                body = TlsBig().encode()
            elif path == "/ca.pem" and context is None:
                body = self.ca
            elif path == "/moved":
                status, headers = "302 Found", "Location: /hello\r\n"
            elif path == "/downgrade":
                status, headers = (
                    "302 Found",
                    "Location: http://10.0.2.2/hello\r\n",
                )
            else:
                status = "404 Not Found"
            head = (
                f"HTTP/1.1 {status}\r\n{headers}"
                f"Content-Length: {len(body)}\r\nConnection: close\r\n\r\n"
            )
            connection.sendall(head.encode() + body)
            try:
                if context is not None:
                    connection = connection.unwrap()
            except (ssl.SSLError, OSError):
                pass
        except (ssl.SSLError, OSError):
            pass
        finally:
            connection.close()

    def Close(self):
        for listener in self.sockets:
            listener.close()
        shutil.rmtree(self.directory, ignore_errors=True)
