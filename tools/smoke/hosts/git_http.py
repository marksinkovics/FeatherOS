import os
import shutil
import ssl
import subprocess
import tempfile
import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

from smoke.hosts.tls import MakeChain

GIT_HOST_NAME = "repo.featheros.test"
GIT_USER = "feather"
GIT_PASSWORD = "s3cret"
GIT_FIRST_FILE = "hello.txt"
GIT_FIRST_TEXT = "hello from the host\n"
GIT_ENVIRONMENT = {
    "GIT_CONFIG_GLOBAL": os.devnull,
    "GIT_CONFIG_SYSTEM": os.devnull,
    "GIT_AUTHOR_NAME": "Host",
    "GIT_AUTHOR_EMAIL": "host@example.org",
    "GIT_COMMITTER_NAME": "Host",
    "GIT_COMMITTER_EMAIL": "host@example.org",
}


def RunGit(*arguments, directory):
    environment = {**os.environ, **GIT_ENVIRONMENT}
    return subprocess.run(
        ["git", *arguments],
        cwd=directory,
        env=environment,
        check=True,
        capture_output=True,
        text=True,
    ).stdout


def MakeRepository(root, relative):
    """A bare repository at root/relative with two commits on main."""
    bare = os.path.join(root, relative)
    os.makedirs(bare)
    RunGit("init", "-q", "--bare", "-b", "main", ".", directory=bare)
    work = tempfile.mkdtemp(prefix="featheros-gitwork-")
    try:
        RunGit("init", "-q", "-b", "main", ".", directory=work)
        with open(os.path.join(work, GIT_FIRST_FILE), "w") as file:
            file.write(GIT_FIRST_TEXT)
        RunGit("add", GIT_FIRST_FILE, directory=work)
        RunGit("commit", "-q", "-m", "first from host", directory=work)
        with open(os.path.join(work, "second.txt"), "w") as file:
            file.write("second\n")
        RunGit("add", "second.txt", directory=work)
        RunGit("commit", "-q", "-m", "second from host", directory=work)
        RunGit("push", "-q", bare, "main", directory=work)
    finally:
        shutil.rmtree(work, ignore_errors=True)
    return bare


class GitHttpServer:
    """Serves bare repositories over smart HTTP by running `git http-backend`
    for each request: /repo.git (open), /private/repo.git (Basic auth with
    GIT_USER and GIT_PASSWORD) and /moved/repo.git (a redirect to /repo.git),
    over TLS on tls_port with a certificate for GIT_HOST_NAME from a
    throwaway CA and in plain HTTP on plain_port, which also serves the CA as
    /ca.pem. Every request is kept in requests as (method, path, status,
    authorized, protocol header)."""

    def __init__(self):
        self.directory = tempfile.mkdtemp(prefix="featheros-githttp-")
        self.root = os.path.join(self.directory, "root")
        self.requests = []
        MakeChain(self.directory, "good", GIT_HOST_NAME)
        with open(os.path.join(self.directory, "good-ca.pem"), "rb") as file:
            self.ca = file.read()
        self.open_repository = MakeRepository(self.root, "repo.git")
        self.private_repository = MakeRepository(self.root, "private/repo.git")
        context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        context.load_cert_chain(
            os.path.join(self.directory, "good-leaf.pem"),
            os.path.join(self.directory, "good-leaf.key"),
        )
        self.servers = []
        self.plain_port = self.Listen(None)
        self.tls_port = self.Listen(context)

    def Listen(self, context):
        owner = self

        class Handler(BaseHTTPRequestHandler):
            protocol_version = "HTTP/1.1"

            def setup(self):
                if context is not None:
                    self.request = context.wrap_socket(
                        self.request, server_side=True
                    )
                self.request.settimeout(60)
                super().setup()

            def log_message(self, *arguments):
                pass

            def do_GET(self):
                owner.Handle(self, context is not None)

            def do_POST(self):
                owner.Handle(self, context is not None)

        class Server(ThreadingHTTPServer):
            daemon_threads = True

            def handle_error(self, request, client_address):
                pass

        server = Server(("127.0.0.1", 0), Handler)
        self.servers.append(server)
        threading.Thread(target=server.serve_forever, daemon=True).start()
        return server.server_address[1]

    def Reply(self, handler, status, headers, body):
        handler.send_response(status)
        for name, value in headers:
            handler.send_header(name, value)
        handler.send_header("Content-Length", str(len(body)))
        handler.send_header("Connection", "close")
        handler.end_headers()
        handler.wfile.write(body)
        handler.close_connection = True

    def Handle(self, handler, secure):
        path, _, query = handler.path.partition("?")
        length = int(handler.headers.get("Content-Length") or 0)
        body = handler.rfile.read(length) if length else b""
        authorized = False
        protocol = handler.headers.get("Git-Protocol")
        record = [handler.command, handler.path, 0, False, protocol]
        self.requests.append(record)
        if path == "/ca.pem" and not secure:
            record[2] = 200
            return self.Reply(handler, 200, [], self.ca)
        if path.startswith("/moved/"):
            target = "/" + path[len("/moved/") :]
            if query:
                target += "?" + query
            record[2] = 301
            return self.Reply(handler, 301, [("Location", target)], b"")
        if path.startswith("/private/"):
            import base64

            expected = base64.b64encode(
                f"{GIT_USER}:{GIT_PASSWORD}".encode()
            ).decode()
            authorized = (
                handler.headers.get("Authorization") == f"Basic {expected}"
            )
            record[3] = authorized
            if not authorized:
                record[2] = 401
                return self.Reply(
                    handler,
                    401,
                    [("WWW-Authenticate", 'Basic realm="git"')],
                    b"authentication required\n",
                )
        environment = {
            "PATH": os.environ["PATH"],
            **GIT_ENVIRONMENT,
            "GIT_PROJECT_ROOT": self.root,
            "GIT_HTTP_EXPORT_ALL": "1",
            "REQUEST_METHOD": handler.command,
            "PATH_INFO": path,
            "QUERY_STRING": query,
            "CONTENT_TYPE": handler.headers.get("Content-Type", ""),
            "CONTENT_LENGTH": str(length),
            "REMOTE_USER": GIT_USER,
            "REMOTE_ADDR": "127.0.0.1",
            "SERVER_PROTOCOL": "HTTP/1.1",
        }
        if protocol:
            environment["HTTP_GIT_PROTOCOL"] = protocol
        result = subprocess.run(
            ["git", "http-backend"],
            input=body,
            env=environment,
            capture_output=True,
            check=False,
        )
        head, _, payload = result.stdout.partition(b"\r\n\r\n")
        status = 200
        headers = []
        for line in head.decode("latin-1").split("\r\n"):
            name, _, value = line.partition(":")
            if name.lower() == "status":
                status = int(value.split()[0])
            elif name:
                headers.append((name, value.strip()))
        record[2] = status
        self.Reply(handler, status, headers, payload)

    def Log(self, repository, branch="main"):
        return RunGit(
            "log", "--format=%s", branch, directory=repository
        ).splitlines()

    def Close(self):
        for server in self.servers:
            server.shutdown()
            server.server_close()
        shutil.rmtree(self.directory, ignore_errors=True)
