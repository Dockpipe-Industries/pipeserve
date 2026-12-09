# SPDX-License-Identifier: Apache-2.0
"""Adapter for the pinned MCP fixture's urllib response interface."""

import contextlib
import http.client
import io
import os
from pathlib import Path
import ssl
import subprocess
import tempfile
import time
import urllib.parse
import urllib.request


def context(cafile):
    result = ssl.create_default_context(cafile=cafile)
    result.fixture_authority = str(cafile)
    result.fixture_certificate = ""
    result.fixture_key = ""
    return result


def load_identity(tls, certfile, keyfile):
    tls.load_cert_chain(certfile, keyfile)
    tls.fixture_certificate = str(certfile)
    tls.fixture_key = str(keyfile)


class WireFailure(OSError):
    pass


class Response(io.BytesIO):
    def __init__(self, status, headers, body):
        super().__init__(body)
        self.status = status
        self.headers = http.client.parse_headers(io.BytesIO(headers + b"\r\n"))


# Keep the legacy harness response shape while routing requests through the installed client.
class Opener:
    def __init__(self, tls, preview_bounds=True, stream=False):
        self.tls = tls
        self.addheaders = []
        self.bounds = "preview" if preview_bounds else "full"
        if stream:
            self.bounds = "stream"

    def open(self, request, timeout):
        if timeout != 8:
            raise ValueError("Pinned MCP wire deadline has changed")

        address = urllib.parse.urlsplit(request.full_url)
        origin = f"{address.scheme}://{address.netloc}"
        target = urllib.parse.urlunsplit(("", "", address.path or "/", address.query, address.fragment))
        credentials = ["", "", ""]
        if address.scheme == "https":
            credentials = [self.tls.fixture_authority, self.tls.fixture_certificate, self.tls.fixture_key]

        headers = {name.lower(): value for name, value in self.addheaders}
        headers.update((name.lower(), value) for name, value in request.header_items())
        encoded_headers = b"".join(f"{name}:{value}\n".encode("ascii") for name, value in headers.items())

        with tempfile.TemporaryDirectory(prefix="pipeserve-mcp-request-") as directory:
            transfer = Path(directory)
            (transfer / "request.headers").write_bytes(encoded_headers)
            (transfer / "request.body").write_bytes(request.data or b"")
            invocation = [
                os.environ["PIPE_SERVE_MCP_REQUEST"], request.get_method(), origin, target,
                self.bounds, directory, *credentials,
            ]
            result = subprocess.run(invocation, capture_output=True, timeout=10)

            if result.returncode:
                diagnostic = result.stderr.decode("ascii").strip() or f"fixture exited {result.returncode}"
                raise WireFailure(diagnostic)
            if self.bounds == "stream":
                count = int((transfer / "response.parts").read_text(encoding="ascii"))
                body = b"".join((transfer / f"response.body.{part}").read_bytes() for part in range(count))
            else:
                body = (transfer / "response.body").read_bytes()
            return Response(int(result.stdout), (transfer / "response.headers").read_bytes(), body)


@contextlib.contextmanager
def browser_fixture_page():
    with tempfile.TemporaryDirectory(prefix="pipeserve-browser-peer-") as directory:
        ready = Path(directory) / "listener"
        with subprocess.Popen([os.environ["PIPE_SERVE_BROWSER_PEER"], ready], stdout=subprocess.DEVNULL) as peer:
            try:
                deadline = time.monotonic() + 5
                while not ready.is_file():
                    if peer.poll() is not None or time.monotonic() >= deadline:
                        raise WireFailure("native browser fixture did not publish its listener")
                    time.sleep(0.02)
                yield ready.read_text(encoding="ascii")
            finally:
                if peer.poll() is None:
                    peer.terminate()
                try:
                    peer.wait(timeout=3)
                except subprocess.TimeoutExpired:
                    peer.kill()
                    peer.wait(timeout=2)


@contextlib.contextmanager
def catalog_peer(store, credentials, archive_name):
    ready = store / "port"
    command = [os.environ["PIPE_SERVE_CATALOG_PEER"], store, credentials, archive_name]
    with subprocess.Popen(command, stdout=subprocess.DEVNULL) as peer:
        try:
            deadline = time.monotonic() + 5
            while not ready.is_file():
                if peer.poll() is not None or time.monotonic() >= deadline:
                    raise WireFailure("native HTTPS catalog did not publish its listener")
                time.sleep(0.02)

            port = int(ready.read_text(encoding="ascii"))
            if not 1 <= port <= 65535:
                raise WireFailure("native HTTPS catalog published an invalid port")

            yield f"https://127.0.0.1:{port}/catalog.json"
            if peer.wait(timeout=5) != 0:
                raise WireFailure("native HTTPS catalog failed to serve the package")
        finally:
            if peer.poll() is None:
                peer.kill()
                peer.wait(timeout=5)


# The native descriptor program validates the same raw pages consumed by the harness.
def descriptor_digests(client):
    executable = os.environ["PIPE_SERVE_MCP_DESCRIPTORS"]
    client.connect()
    digests = {}
    parameters = {}
    with tempfile.TemporaryDirectory(prefix="pipeserve-mcp-discovery-") as directory:
        for page_number in range(16):
            tools, cursor = client.tool_page(parameters)
            page = Path(directory) / str(page_number)
            page.mkdir()
            response = page / "response.json"
            response.write_bytes(client.discovery_payload)
            count = subprocess.check_output([executable, response, page], timeout=10, text=True)
            if int(count) != len(tools) or len(tools) > 129:
                raise WireFailure("native descriptor count differs from the discovery response")
            if (page / "cursor").read_bytes() != (cursor or "").encode():
                raise WireFailure("native descriptor cursor differs from the discovery response")
            for index, tool in enumerate(tools):
                result = subprocess.check_output([executable, response, page, str(index)], timeout=10, text=True)
                if int(result) != 0:
                    raise WireFailure("native descriptor validation failed")
                name = (page / f"{index}.name").read_text(encoding="utf-8")
                if name != tool["name"] or name in digests:
                    raise WireFailure(f"unexpected or duplicate descriptor name: {name}")
                digests[name] = (page / f"{index}.sha256").read_text(encoding="ascii")
            if not cursor:
                return digests
            parameters = {"cursor": cursor}
    raise WireFailure("tool discovery exceeded the fixture page limit")


def browser_reference_opener():
    return Opener(None, preview_bounds=False, stream=True)


def require_certificate(origin, authority):
    try:
        with Opener(context(authority)).open(urllib.request.Request(origin + "/mcp"), timeout=8):
            pass
    except WireFailure as error:
        if str(error) not in ("http.tls_handshake", "http.tls_peer_verification", "http.transport_failure"):
            raise
        return
    raise AssertionError("PipeServe accepted TLS without a client certificate")
