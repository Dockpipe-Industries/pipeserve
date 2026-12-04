# Outbound HTTP and mutual TLS

The Linux client sends HTTP/1.1 requests to explicit IPv4 loopback origins such
as `http://127.0.0.1:8080`. Supply the origin, an origin-form target, method,
headers and a binary body separately. Each request owns its connection. The
client ignores proxy environment variables and returns redirects and other
complete HTTP responses with their status, final headers and body. Header names
are lowercase in the result. Repeated fields retain their order and header
values are bytes. Informational headers and trailers count toward the wire
header budget.

```cmake
find_package(PipeServe 0.1.0 EXACT CONFIG REQUIRED COMPONENTS Client)
target_link_libraries(example PRIVATE PipeServe::Client)
```

```cpp
#include <HttpClient.hpp>

pipeserve::ClientRequest request{};
request.origin = "http://127.0.0.1:8080";
request.target = "/mcp";
request.maxResponseBytes = 65536;
request.timeoutMilliseconds = 8000;
const auto result = pipeserve::HttpClient{}.Send(request, {});
```

For HTTPS, supply `request.tls.authorityPem` and optionally
`certificatePem` and `privateKeyPem`. PipeServe verifies the peer chain against
the supplied CA and checks the IP identity. The client identity takes a PEM
certificate chain and an unencrypted PEM key. Each PEM input is capped at
256 KiB. Use `ByteBuffer` input from bounded credential storage. Transport
diagnostics consist of fixed codes and omit provider strings, URL contents
and credential material.

Set `request.tls.requireHybridKeyExchange = true` to require TLS 1.3 with
`X25519MLKEM768`. A provider without the group returns
`http.hybrid_key_exchange_unavailable`. A classical-only peer or a TLS
1.2-only peer fails the handshake. The regular policy supports TLS 1.2 and
later. The hybrid setting covers session key establishment. The configured
certificate and signature algorithms still govern peer authentication.
[RFC 10024](https://www.rfc-editor.org/rfc/rfc10024.html) ·
[OpenSSL 3.5 groups](https://docs.openssl.org/3.5/man3/SSL_CONF_cmd/)

## Bounds and outcomes

- Each request and response body limit is inclusive and accepts 0 through 1 MiB.
  The defaults are 16 KiB for request bodies and 64 KiB for response bodies.
  A failed transfer publishes no partial response.
- Headers have independent ceilings of 128 fields and 32 KiB. The target has
  an 8 KiB ceiling. The client controls framing, host and connection headers.
- The 1–60,000 ms monotonic deadline covers connect, TLS and HTTP I/O. Cancellation
  returns a distinct Cancelled outcome with `http.cancelled`. Timeout returns
  `http.timeout`. Oversized bodies return `http.request_body_limit` or
  `http.response_body_limit`. Peer verification and TLS handshake failures
  return `http.tls_peer_verification` and `http.tls_handshake`.
- Socket waits check cancellation and the deadline at intervals of at most 20 ms
  before the next libcurl operation. The client detaches the transfer and
  releases socket and poll resources before returning. Cleanup performs no
  application-level wait for the peer. The Linux fixture checks a 750 ms
  wall-clock bound after initiating cancellation or a short deadline, peer
  closure for stalled HTTP and TLS handshakes, descriptor counts, and recovery.

## Standalone PipeLang integration

The install includes a checksum-addressed `PipeServe.Client` source library with
`ClientRequest`, `ClientResponse` and the `IHttpClient.Send` port. CMake exports
`PipeServe_CLIENT_SOURCE_LIBRARY` and `PipeServe_CLIENT_SOURCE_LIBRARY_SHA256`
for source-library references. The SDK admits that descriptor from an independent
project. The CMake client implements the generated port. The installed source
also owns loopback origin parsing, body and timeout policy, TLS credential
and hybrid-policy admission, and the list of transport-controlled request
headers. The client invokes that policy on every request.

The Linux policy test imports the installed source manifest and runs as an
ordinary direct-native executable. It configures with `LANGUAGES NONE`,
needs only the native SDK and the installed client source, and links a
standalone executable with no request fixture or C++ test host.

```sh
cmake -S tests/native-client-policy -B "$POLICY_TEST" \
  -DCMAKE_PREFIX_PATH="$PIPELANG_PREFIX" \
  -DPIPESERVE_CLIENT_LIBRARY="$PIPESERVE_PREFIX/share/pipeserve/client" \
  -DPIPESERVE_CLIENT_LIBRARY_SHA256="$CLIENT_LIBRARY_SHA" \
  -DPIPELANG_LLC="$LLC" -DPIPELANG_LINKER="$LD" \
  -DPIPELANG_LINK_SDK="$LINK_SDK" -DPIPELANG_LINK_SDK_SHA256="$LINK_SHA"
cmake --build "$POLICY_TEST" --parallel 1
ctest --test-dir "$POLICY_TEST" --output-on-failure
```

At PipeLang `dev` revision `9a665e284c756bd2bcfe3ece775d8f33589d8e57`, an
ordinary direct-native executable has no supported binding for this installed
external effect. The ordinary compiler rejects the `extern C` block in this
minimal program at its first token with `expected 'public'`. The same installed
compiler and pinned link SDK build and execute a control containing only
`public static int Run() { return 0; }`. With `--c-interop-cxx`,
`--c-interop-symbol` and a matching header, the probe builds a C-callable
relocatable object. That profile accepts scalar, layout and borrow types
through its dedicated synchronous entry. The ordinary executable needs a
binding that carries owned records, byte buffers and cancellation through
a normal test method. [Ordinary native executable](https://github.com/Dockpipe-Industries/pipelang/blob/9a665e284c756bd2bcfe3ece775d8f33589d8e57/docs/concepts/pipelang-direct-native.md#native-executables-in-cmake) ·
[Checked C interop profile](https://github.com/Dockpipe-Industries/pipelang/blob/9a665e284c756bd2bcfe3ece775d8f33589d8e57/docs/concepts/pipelang-c-interop.md)

```pipe
module ClientInterop;

extern C {
    include "probe.h";
    cint fixture_status();
}

public Class Probe {
    public static cint Run() {
        cint status = fixture_status();
        return status;
    }
}
```

Use a header declaring `extern "C" int fixture_status(void);` for the checked
profile. Run the ordinary probe with `pipelang-objectc --executable --source
Probe.pipe --entry ClientInterop.Probe.Run --target linux-x64 --profile release
--llc "$LLC" --linker "$LD" --link-sdk "$LINK_SDK" --link-sdk-sha256 "$LINK_SHA"
--output probe`. In the checked profile replace the executable and link options
with `--c-interop-cxx /usr/bin/c++ --c-interop-symbol probe
--c-interop-include "$INCLUDE" --output probe.o`.

The interop acceptance gate is a clean ordinary direct-native test that
resolves the pinned installed package, links its native implementation and calls
`Send` from a regular test method. It must carry owned request and response
records, handle the 404 and authenticated MCP responses, observe cancellation
during a stalled request, and release native resources on every outcome.
[PipeLang #152](https://github.com/Dockpipe-Industries/pipelang/issues/152) owns
live child startup, isolated environments, readiness and reaping.

The C++ adapter still owns libcurl/OpenSSL calls, callbacks, nonblocking socket
waits and transfer cleanup. Its wire tests exercise the installed component
through the live transport. Moving the Python loopback fixture to PipeLang also
needs a listener with ephemeral-port discovery, bounded byte reads and writes,
and a way to run it concurrently while the test exercises cancellation. A
native MCP replay needs managed child startup and the client binding described
above. Replacing these fixtures requires the same assertions against live
services and synthetic credentials.

The MCP browser's independent REST reference does two full-image requests.
Its existing client admits up to 10 MiB. PipeLang bounds a single `ByteBuffer`
and the aggregate owned storage of a list at 1 MiB each. The dense navigation
response exceeds the client limit and returns `http.response_body_limit`.
The harness therefore retains its independent reference transport for those
two calls and sends the MCP and paged REST screenshot calls through PipeServe.
To move the full-image reference to an ordinary PipeLang test, qualify a
bounded streaming reader or sink that processes at least 10 MiB without
retaining the complete response, rejects an over-limit stream and propagates
deadline and cancellation with cleanup.

## Linux x64 qualification

Use the normal PipeServe build and install, then configure and run the separate
installed consumer project. Select OpenSSL-backed libcurl and the same pinned
PipeLang SDK used to build the package.

```sh
cmake -S tests/installed-client -B "$CONSUMER" \
  -DCMAKE_PREFIX_PATH="$PIPESERVE_PREFIX;$PIPELANG_PREFIX;$CURL_PREFIX"
cmake --build "$CONSUMER" --parallel 1
ctest --test-dir "$CONSUMER" --output-on-failure
```

To exercise the positive hybrid case, run the same test with
`PIPE_SERVE_TEST_PQ_OPENSSL` set to an absolute OpenSSL 3.5 executable. Build and
link the client with hybrid-capable OpenSSL too. The server offers only
`X25519MLKEM768`, requires the fixture client certificate and sends a known
response. The test also refuses a classical-only TLS 1.3 peer and a TLS 1.2
peer when hybrid is required.

The installed consumer can replay [MCP PR #6](https://github.com/Dockpipe-Industries/dockpipe-mcp/pull/6)
at `658fc0bb46310b4a6f9ab809d8ae5a9e80a29227` with two live loopback services
and disposable credentials. Build and package that exact checkout. Supply
the REST-only runtime pinned by its `tooling/native-source.lock`
(`1aaf129c141723d63542455075aeb19dfba967b3`). Verify the package archive against
the adjacent SHA-256 file before running the fixture.

```sh
DOCKPIPE_MCP_RUNTIME_BIN="$RUNTIME" \
DOCKPIPE_MCP_HOST_BIN="$ADAPTER" \
DOCKPIPE_MCP_WORKFLOW_ARCHIVE="$ARCHIVE" \
DOCKPIPE_MCP_TEST_CHROMIUM="$CHROMIUM" \
python3 tests/installed-client/qualify_mcp.py "$MCP_CHECKOUT" "$CONSUMER/mcp-client-request"
```

The replay preserves the pinned assertions and substitutes the installed
native client at the request boundary. The existing Python harness supervises
the services. Omitting the Chromium variable runs the standard harness without
the optional browser lane.

The Linux x64 build-tree and separate installed suites passed with GCC 11.4
and libcurl 8.17.0. OpenSSL 3.0.2 passed normal HTTP/mTLS and provider-unavailable
checks. OpenSSL 3.5.10 passed the hybrid-only mTLS exchange and both downgrade
refusals. The OpenSSL inbound mTLS regression suite also passed. The MCP
replay passed the direct session and per-request paths, browser PNG framing,
and installed discovery against all 129 descriptor digests. The independent
full-image reference returned 1,100,956 bytes of REST JSON.

| Input or artifact | Verified identity |
| --- | --- |
| PipeLang installed SDK manifest | `1f2f3a784cfeebc0093f13138c111fa9f07ee18a186925da2b8ed2172fd6a949` |
| PipeLang executable link SDK manifest | `1c7a8c2c0465b17495bd434c8c58b89d0127e15304960035b56486735abaeb5a` |
| PipeServe installed client archive | `3c52c58e89d4252873bb937194eb4c629df5ff42a0a0bd20571931043703ca31` |
| PipeServe installed client source manifest | `a34d10c90bee641dec5d5ab75c2b2cfc2b35b5d9a15be787a679c975f44fb96a` |
| libcurl 8.17.0 source archive | `955f6e729ad6b3566260e8fef68620e76ba3c31acf0a18524416a185acf77992` |
| OpenSSL 3.5.10 source archive | `809c73022dfbda5dc7c6c6908cb838d59cbbace61c02f4e6b5cbf0b3c456ca03` |
| DockPipe REST runtime binary | `91616ab3d23c1243d29a125989191530bf6e498f3b2a038d159d7b3d5acf4cad` |
| MCP direct adapter binary | `baef323edf7a817b5be87ee30384dd0ba38b632758dd319f0bea6274fa3acee0` |
| Installed MCP workflow archive | `60797faa4dd1e3b12636d4d50d4bf076a591521e6278ccca2455ffee8d963bc5` |
