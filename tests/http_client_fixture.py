# SPDX-License-Identifier: Apache-2.0
"""Drive the outbound client tests with disposable IPv4 loopback peers."""

import contextlib
import http.server
import os
from pathlib import Path
import select
import socketserver
import ssl
import subprocess
import sys
import tempfile
import threading
import time


def openssl(root, *args):
    subprocess.run(["openssl", *args], cwd=root, check=True, capture_output=True, timeout=5)


def credentials(root):
    for authority in ("ca", "untrusted"):
        openssl(root, "req", "-x509", "-newkey", "ec", "-pkeyopt", "ec_paramgen_curve:prime256v1",
                "-nodes", "-days", "1", "-subj", f"/CN={authority}",
                "-keyout", f"{authority}.key", "-out", f"{authority}.crt")
    for name, extensions in {
        "server": "subjectAltName=IP:127.0.0.1\nextendedKeyUsage=serverAuth\n",
        "wrong-ip": "subjectAltName=DNS:localhost\nextendedKeyUsage=serverAuth\n",
        "client": "extendedKeyUsage=clientAuth\n",
    }.items():
        config = root / f"{name}.ext"
        config.write_text(extensions, encoding="ascii")
        openssl(root, "req", "-new", "-newkey", "ec", "-pkeyopt", "ec_paramgen_curve:prime256v1",
                "-nodes", "-subj", f"/CN={name}", "-keyout", f"{name}.key", "-out", f"{name}.csr")
        openssl(root, "x509", "-req", "-in", f"{name}.csr", "-CA", "ca.crt", "-CAkey", "ca.key",
                "-CAcreateserial", "-days", "1", "-extfile", config, "-out", f"{name}.crt")


class Handler(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def handle(self):
        try:
            super().handle()
        except (ssl.SSLError, ConnectionResetError):
            # Negative TLS cases intentionally end before an HTTP request.
            pass

    def empty(self, status, headers=()):
        self.send_response(status)
        for name, value in headers:
            self.send_header(name, value)
        self.send_header("Content-Length", "0")
        self.end_headers()

    def do_GET(self):
        if self.path == "/missing":
            self.empty(404)
        elif self.path == "/redirect":
            self.empty(302, [("Location", "/missing")])
        elif self.path == "/identity" and self.connection.getpeercert():
            self.empty(200)
        elif self.path in ("/timeout", "/cancel"):
            self.close_connection = True
            self.send_response(200)
            self.send_header("Content-Length", "2")
            self.end_headers()
            self.wfile.write(b"a")
            marker = self.path[1:]
            (self.server.root / f"{marker}-arrived").touch()
            self.connection.settimeout(2)
            try:
                if self.connection.recv(1) == b"":
                    (self.server.root / f"{marker}-closed").touch()
            except (TimeoutError, ConnectionResetError):
                pass
        else:
            self.empty(500)

    def do_POST(self):
        if self.path == "/large-header":
            try:
                self.empty(200, [("Large", "x" * 32768)])
            except (BrokenPipeError, ConnectionResetError):
                pass
            return

        body = self.rfile.read(int(self.headers["Content-Length"]))
        if (self.path != "/echo" or self.headers["Authorization"] != "Bearer synthetic-fixture"
                or self.headers["Content-Type"] != "application/octet-stream"
                or self.headers["Mcp-Session-Id"] != "session-value"
                or self.headers["MCP-Protocol-Version"] != "2025-11-25"):
            self.empty(400)
            return
        self.wfile.write(b"HTTP/1.1 103 Early Hints\r\nInterim: irrelevant\r\n\r\n")
        self.send_response(200)
        self.send_header("Transfer-Encoding", "chunked")
        self.send_header("Repeated", "first")
        self.send_header("Repeated", "second")
        self.end_headers()
        try:
            self.wfile.write(b"3\r\n" + body + b"\r\n0\r\nTrailer-Value: end\r\n\r\n")
        except (BrokenPipeError, ConnectionResetError):
            pass

    def log_message(self, *_args):
        pass


@contextlib.contextmanager
def stalled_handshake(root):
    class WaitForClose(socketserver.BaseRequestHandler):
        def handle(self):
            self.request.settimeout(2)
            try:
                while self.request.recv(4096):
                    pass
                (root / "handshake-closed").touch()
            except (TimeoutError, ConnectionResetError):
                pass

    with socketserver.ThreadingTCPServer(("127.0.0.1", 0), WaitForClose) as server:
        with serving(server):
            yield f"https://127.0.0.1:{server.server_address[1]}"


@contextlib.contextmanager
def serving(server):
    worker = threading.Thread(target=server.serve_forever, kwargs={"poll_interval": 0.05})
    worker.start()
    try:
        yield
    finally:
        server.shutdown()
        worker.join()


@contextlib.contextmanager
def listener(root, certificate=None, tls_version=ssl.TLSVersion.TLSv1_3):
    with http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler) as server:
        server.root = root
        scheme = "http"
        if certificate:
            # Wrap accepted sockets so an incomplete TLS handshake cannot block
            # the fixture's listener thread or shutdown.
            context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
            context.minimum_version = tls_version
            context.maximum_version = tls_version
            context.set_ecdh_curve("prime256v1")
            context.load_cert_chain(root / f"{certificate}.crt", root / f"{certificate}.key")
            context.load_verify_locations(root / "ca.crt")
            context.verify_mode = ssl.CERT_REQUIRED
            server.socket = context.wrap_socket(server.socket, server_side=True, do_handshake_on_connect=False)
            scheme = "https"
        with serving(server):
            yield f"{scheme}://127.0.0.1:{server.server_port}"


@contextlib.contextmanager
def hybrid_listener(root, openssl_executable):
    (root / "hybrid-response.txt").write_text("hybrid fixture", encoding="ascii")
    command = [
        openssl_executable, "s_server", "-accept", "127.0.0.1:0", "-tls1_3", "-groups", "X25519MLKEM768",
        "-cert", "server.crt", "-key", "server.key", "-CAfile", "ca.crt", "-Verify", "1",
        "-verify_return_error", "-WWW",
    ]
    with subprocess.Popen(command, cwd=root, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL) as server:
        try:
            pending = b""
            deadline = time.monotonic() + 4
            while time.monotonic() < deadline:
                readable, _, _ = select.select([server.stdout], [], [], max(0, deadline - time.monotonic()))
                if not readable:
                    break
                data = os.read(server.stdout.fileno(), 1024)
                if not data:
                    break
                pending += data
                while b"\n" in pending:
                    line, pending = pending.split(b"\n", 1)
                    if line.startswith(b"ACCEPT 127.0.0.1:"):
                        yield "https://" + line.removeprefix(b"ACCEPT ").decode("ascii")
                        return
            raise RuntimeError("hybrid TLS fixture did not start")
        finally:
            server.terminate()
            try:
                server.wait(timeout=2)
            except subprocess.TimeoutExpired:
                server.kill()
                server.wait(timeout=1)


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="pipeserve-client-") as directory:
        root = Path(directory)
        credentials(root)
        with contextlib.ExitStack() as peers:
            plain_origin = peers.enter_context(listener(root))
            https = peers.enter_context(listener(root, "server"))
            wrong_ip = peers.enter_context(listener(root, "wrong-ip"))
            stalled = peers.enter_context(stalled_handshake(root))
            tls12 = peers.enter_context(listener(root, "server", ssl.TLSVersion.TLSv1_2))
            hybrid = ""
            if os.environ.get("PIPE_SERVE_TEST_PQ_OPENSSL"):
                hybrid = peers.enter_context(hybrid_listener(root, os.environ["PIPE_SERVE_TEST_PQ_OPENSSL"]))
            # A working request demonstrates that proxy environment variables were ignored.
            env = dict(os.environ, http_proxy="http://127.0.0.1:1", https_proxy="http://127.0.0.1:1",
                       NO_PROXY="", no_proxy="")
            command = [sys.argv[1], plain_origin, https, wrong_ip, stalled, tls12, hybrid, root]
            subprocess.run(command, env=env, check=True, timeout=12)
