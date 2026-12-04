# SPDX-License-Identifier: Apache-2.0
"""Adapter for the pinned MCP fixture's urllib response interface."""

import http.client
import io
import os
import ssl
import subprocess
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
    def __init__(self, wire):
        status, remaining = wire.split(b"\n", 1)
        if remaining.startswith(b"\r\n"):
            headers, body = b"", remaining[2:]
        else:
            headers, body = remaining.split(b"\r\n\r\n", 1)
        super().__init__(body)
        self.status = int(status)
        self.headers = http.client.parse_headers(io.BytesIO(headers + b"\r\n\r\n"))


class Opener:
    def __init__(self, tls, preview_bounds=True):
        self.tls = tls
        self.addheaders = []
        self.bounds = "preview" if preview_bounds else "full"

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
        encoded_headers = [f"{name}:{value}\n".encode("ascii") for name, value in headers.items()]
        payload = b"".join(encoded_headers) + b"\n" + (request.data or b"")
        invocation = [
            os.environ["PIPE_SERVE_MCP_REQUEST"], request.get_method(), origin, target, self.bounds, *credentials,
        ]
        result = subprocess.run(invocation, input=payload, capture_output=True, timeout=10)
        if result.returncode:
            diagnostic = result.stderr.decode("ascii").strip() or f"fixture exited {result.returncode}"
            raise WireFailure(diagnostic)
        return Response(result.stdout)


def browser_reference_opener():
    # The independent REST reference returns a full PNG in one JSON body.
    # The tested MCP path and paged REST reads use the installed client.
    from mcp_contract import RejectRedirects
    return urllib.request.build_opener(urllib.request.ProxyHandler({}), RejectRedirects())


def require_certificate(origin, authority):
    try:
        with Opener(context(authority)).open(urllib.request.Request(origin + "/mcp"), timeout=8):
            pass
    except WireFailure as error:
        if str(error) != "http.tls_handshake":
            raise
        return
    raise AssertionError("PipeServe accepted TLS without a client certificate")
