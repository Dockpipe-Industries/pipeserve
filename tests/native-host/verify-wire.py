# SPDX-License-Identifier: Apache-2.0
"""Exercise the installed PipeServe host over synthetic loopback mTLS."""

import argparse
import contextlib
import hashlib
import os
from pathlib import Path
import socket
import ssl
import subprocess
import tempfile
import time


SAME_LISTENER_REQUESTS = 1024
BODY = b"\x00\xff\xc3\r\n"
HEAD = b"POST /echo HTTP/1.1\r\nHost: localhost\r\n"
REQUEST = HEAD + b"Content-Length: 5\r\n\r\n" + BODY


def openssl(directory, *args):
    subprocess.run(["openssl", *args], cwd=directory, stdout=subprocess.DEVNULL,
                   stderr=subprocess.PIPE, check=True, timeout=10)


def credentials(directory):
    for authority in ("ca", "foreign"):
        openssl(directory, "req", "-x509", "-newkey", "ec", "-pkeyopt", "ec_paramgen_curve:prime256v1",
                "-nodes", "-days", "1", "-subj", f"/CN={authority}",
                "-keyout", f"{authority}.key", "-out", f"{authority}.crt")

    for identity, authority in (("server", "ca"), ("client", "ca"), ("denied", "ca"), ("untrusted", "foreign")):
        extensions = "extendedKeyUsage=clientAuth\n"
        if identity == "server":
            extensions = "subjectAltName=IP:127.0.0.1\nextendedKeyUsage=serverAuth\n"
        (directory / f"{identity}.ext").write_text(extensions, encoding="ascii")
        openssl(directory, "req", "-new", "-newkey", "ec", "-pkeyopt", "ec_paramgen_curve:prime256v1",
                "-nodes", "-subj", f"/CN={identity}", "-keyout", f"{identity}.key", "-out", f"{identity}.csr")
        openssl(directory, "x509", "-req", "-days", "1", "-in", f"{identity}.csr", "-CA",
                f"{authority}.crt", "-CAkey", f"{authority}.key", "-CAcreateserial",
                "-extfile", f"{identity}.ext", "-out", f"{identity}.crt")

    openssl(directory, "x509", "-req", "-days", "-1", "-in", "client.csr", "-CA", "ca.crt",
            "-CAkey", "ca.key", "-CAcreateserial", "-extfile", "client.ext", "-out", "expired.crt")
    pem = (directory / "client.crt").read_text(encoding="ascii")
    return hashlib.sha256(ssl.PEM_cert_to_DER_cert(pem)).hexdigest()


@contextlib.contextmanager
def host(binary, directory, fingerprint, mode, cancel=False):
    ready = directory / "listener.port"
    ready.unlink(missing_ok=True)
    (directory / "mode").write_text(mode, encoding="ascii")
    (directory / "allowed-fingerprint").write_text(fingerprint, encoding="ascii")
    inherited = ()
    if cancel:
        reader, writer = os.pipe()
        inherited = (reader,)
    else:
        reader = writer = None

    command = [binary]
    if cancel:
        command.append(f"--cancel-body-on-readable-fd={reader}")
    try:
        with subprocess.Popen(command, cwd=directory, pass_fds=inherited, stdout=subprocess.PIPE,
                              stderr=subprocess.PIPE, text=True) as process:
            try:
                deadline = time.monotonic() + 5
                while not ready.is_file():
                    if process.poll() is not None or time.monotonic() >= deadline:
                        raise RuntimeError(f"{mode}: host did not publish readiness")
                    time.sleep(0.02)
                yield int(ready.read_text(encoding="ascii")), writer, Path(f"/proc/{process.pid}/fd")
                stdout, stderr = process.communicate(timeout=5)
                if process.returncode != 0 or stdout.strip() != "0":
                    raise RuntimeError(f"{mode}: host exited {process.returncode}: {stdout}{stderr}")
            except Exception as error:
                try:
                    stdout, stderr = process.communicate(timeout=0.3)
                except subprocess.TimeoutExpired:
                    process.kill()
                    stdout, stderr = process.communicate(timeout=3)
                raise RuntimeError(f"{mode}: {error}\n{stdout}{stderr}") from error
            finally:
                if process.poll() is None:
                    process.kill()
                    process.wait(timeout=3)
    finally:
        if reader is not None:
            os.close(reader)
            os.close(writer)


def tls_context(directory, identity, classical=False):
    context = ssl.create_default_context(cafile=directory / "ca.crt")
    if classical:
        context.maximum_version = ssl.TLSVersion.TLSv1_2
    else:
        context.minimum_version = ssl.TLSVersion.TLSv1_3
    if identity:
        key = "client" if identity == "expired" else identity
        context.load_cert_chain(directory / f"{identity}.crt", directory / f"{key}.key")
    return context


@contextlib.contextmanager
def tls_peer(directory, port, identity, classical=False):
    context = tls_context(directory, identity, classical)
    with socket.create_connection(("127.0.0.1", port), timeout=3) as stream:
        with context.wrap_socket(stream, server_hostname="127.0.0.1", suppress_ragged_eofs=False) as encrypted:
            yield encrypted


def require_response(stream, expected_status, expected_body):
    response = bytearray()
    while fragment := stream.recv(4096):
        response.extend(fragment)
        if len(response) > len(expected_body) + 4096:
            raise RuntimeError("fixture response exceeded its bound")
    head, separator, body = response.partition(b"\r\n\r\n")
    if not separator or not head.startswith(f"HTTP/1.1 {expected_status} ".encode("ascii")):
        raise RuntimeError(f"expected HTTP {expected_status}, got {head!r}")
    content_lengths = []
    for line in head.split(b"\r\n")[1:]:
        name, _, value = line.partition(b":")
        if name.lower() == b"content-length":
            content_lengths.append(value.strip())
    if content_lengths != [str(len(expected_body)).encode("ascii")] or body != expected_body:
        raise RuntimeError("response headers or bytes changed")


def require_refusal(directory, port, identity, classical=False):
    try:
        with tls_peer(directory, port, identity, classical) as stream:
            stream.sendall(REQUEST)
            if stream.recv(1):
                raise RuntimeError("refused peer received HTTP bytes")
    except (ssl.SSLError, ConnectionResetError, BrokenPipeError):
        return
    raise RuntimeError("peer was not refused during TLS")


def require_closed(stream):
    try:
        if stream.recv(1):
            raise RuntimeError("stalled peer received unexpected bytes")
    except (ssl.SSLEOFError, ConnectionResetError):
        pass


def require_idle_listener(descriptors):
    deadline = time.monotonic() + 2
    while True:
        sockets = 0
        for descriptor in descriptors.iterdir():
            try:
                target = descriptor.readlink()
            except FileNotFoundError:
                continue
            if str(target).startswith("socket:["):
                sockets += 1
        if sockets == 1:
            return
        if time.monotonic() >= deadline:
            raise RuntimeError(f"expected only the listener socket after cleanup, found {sockets}")
        time.sleep(0.02)


def check_wire(binary, directory, fingerprint):
    with host(binary, directory, fingerprint, "wire") as (port, _, descriptors):
        for identity in (None, "untrusted", "expired"):
            require_refusal(directory, port, identity)
            require_idle_listener(descriptors)
        with socket.create_connection(("127.0.0.1", port), timeout=3) as raw:
            raw.sendall(b"not a TLS record\n")
        with tls_peer(directory, port, "denied") as stream:
            stream.sendall(REQUEST)
            require_response(stream, 403, b"")
        with tls_peer(directory, port, "client") as stream:
            stream.sendall(HEAD + b"Content-Length: 5\r\nContent-Length: 0\r\n\r\n")
            require_response(stream, 400, b"")
        with tls_peer(directory, port, "client") as stream:
            for fragment in (HEAD[:13], HEAD[13:] + b"Content-Len", b"gth: 5\r\n\r\n", BODY[:2], BODY[2:]):
                stream.sendall(fragment)
                time.sleep(0.04)
            require_response(stream, 200, BODY)
        with tls_peer(directory, port, "client") as stream:
            stream.sendall(b"GET /maximum-response HTTP/1.1\r\nHost: localhost\r\n\r\n")
            require_response(stream, 200, b"\xff" * 65536)


def check_interrupt(binary, directory, fingerprint, mode):
    with host(binary, directory, fingerprint, mode, cancel=mode != "deadline") as (port, writer, descriptors):
        if mode == "cancel-handshake":
            before = len(list(descriptors.iterdir()))
            with socket.create_connection(("127.0.0.1", port), timeout=3) as stream:
                stream.sendall(b"\x16\x03\x03\x00\x80")
                deadline = time.monotonic() + 2
                while len(list(descriptors.iterdir())) <= before:
                    if time.monotonic() >= deadline:
                        raise RuntimeError("host did not accept the stalled handshake")
                    time.sleep(0.02)
                os.write(writer, b"x")
                require_closed(stream)
        else:
            with tls_peer(directory, port, "client") as stream:
                stream.sendall(HEAD)
                if mode == "deadline":
                    stream.settimeout(32)
                else:
                    # A TLS 1.3 client can finish before the server has verified its certificate.
                    time.sleep(0.1)
                    os.write(writer, b"x")
                started = time.monotonic()
                require_closed(stream)
                if mode == "deadline" and time.monotonic() - started < 28:
                    raise RuntimeError("stalled request closed before the 30-second deadline")
        require_idle_listener(descriptors)
        with tls_peer(directory, port, "client") as stream:
            stream.sendall(REQUEST)
            require_response(stream, 200, BODY)


def check_hybrid(binary, client, directory, fingerprint):
    with host(binary, directory, fingerprint, "hybrid") as (port, _, _):
        require_refusal(directory, port, "client", classical=True)
        classical = subprocess.run(
            ["openssl", "s_client", "-connect", f"127.0.0.1:{port}", "-tls1_3", "-groups", "P-256",
             "-CAfile", "ca.crt", "-cert", "client.crt", "-key", "client.key", "-verify_return_error", "-brief"],
            cwd=directory, input=REQUEST, capture_output=True, timeout=5,
        )
        diagnostic = classical.stderr.lower()
        refused = b"alert handshake failure" in diagnostic or b"unexpected eof while reading" in diagnostic
        if classical.returncode == 0 or b"connection established" in diagnostic or not refused:
            raise RuntimeError(f"classical-only TLS 1.3 peer did not receive handshake refusal: {classical.stderr!r}")
        result = subprocess.run(
            [Path(client).resolve(), str(port)], cwd=directory,
            capture_output=True, text=True, timeout=8, check=True,
        )
        if result.stdout.strip() != "200":
            raise RuntimeError(f"hybrid client returned {result.stdout!r}")


def check_same_listener(binary, directory, fingerprint):
    context = tls_context(directory, "client")
    with host(binary, directory, fingerprint, "same-listener") as (port, _, _):
        for request in range(1, SAME_LISTENER_REQUESTS + 1):
            try:
                with socket.create_connection(("127.0.0.1", port), timeout=3) as socket_client:
                    socket_client.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
                    with context.wrap_socket(socket_client, server_hostname="127.0.0.1",
                                             suppress_ragged_eofs=False) as stream:
                        stream.sendall(REQUEST)
                        require_response(stream, 200, BODY)
            except (OSError, RuntimeError) as error:
                raise RuntimeError(f"same-listener request {request}: {error}") from error
    print(f"Installed native host served {SAME_LISTENER_REQUESTS} authenticated requests on one listener")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("binary")
    parser.add_argument("hybrid_client", nargs="?")
    parser.add_argument("--same-listener", action="store_true")
    arguments = parser.parse_args()
    if not arguments.same_listener and arguments.hybrid_client is None:
        parser.error("the default wire suite requires the hybrid client executable")

    with tempfile.TemporaryDirectory(prefix="pipeserve-host-wire-") as scratch:
        directory = Path(scratch)
        fingerprint = credentials(directory)
        if arguments.same_listener:
            check_same_listener(arguments.binary, directory, fingerprint)
            return
        check_wire(arguments.binary, directory, fingerprint)
        for mode in ("cancel-handshake", "cancel-read", "deadline"):
            check_interrupt(arguments.binary, directory, fingerprint, mode)
        check_hybrid(arguments.binary, arguments.hybrid_client, directory, fingerprint)
    print("Installed native host passed mTLS, framing, cancellation, deadlines and hybrid policy")


if __name__ == "__main__":
    main()
