# Installed PipeServe host

An ordinary PipeLang application implements `PipeServe.Http.IHttpApplication` and
supplies it to `PipeServe.Hosting.Server`. The server calls
`Handle(HttpRequest, CancellationToken) -> Task<Result<HttpResponse,string>>`
once for each accepted, allowlisted and completely framed request. Request and response bodies are
`ByteBuffer` values. `peerFingerprint` comes from the verified peer certificate.
The application can enforce route or operation grants using that identity.

## Installed source library

The PipeServe prefix exports the host source descriptor at
`share/pipeserve/host/library.json`. A consumer adds a
`pipelang.source-library-references.v1` entry with the absolute
`share/pipeserve/host` directory as `root`, `library.json` as `descriptor`,
and the release-specific descriptor SHA-256 as `sha256`. The descriptor pins
every source file. Build the consumer with ordinary `pipelang build` using
the exact installed PipeLang SDK and link SDK, their manifest SHA-256 values,
and an explicit target.

## TLS listener

Import `PipeServe.Hosting.Native`. For a service that publishes readiness,
use `await TlsHost.OpenAsync(address, port, credentials, keyExchange,
application, allowedFingerprints, cancellation)`. Check the result before
publishing the port. The caller owns the returned host and closes it after
the last connection operation completes.
Use `PipeLang.Tls.TlsCredentials` for the trust roots, certificate chain and
private key as bounded PEM bytes. The address is an IPv4 integer in network
notation. Address `2130706433` binds to loopback and port `0` requests an
ephemeral port. Read the bound port from `host.Port()` before publishing
readiness.

Select `TlsKeyExchange.Compatible` for TLS 1.2 and TLS 1.3, or
`TlsKeyExchange.RequireX25519MLKEM768` to require that negotiated hybrid
group. Mutual TLS is required for both policies. The allowlist contains at
most 16 lowercase SHA-256 fingerprints of certificate DER. Source programs
use the same listener API for OpenSSL and Rustls. Add the pinned
`PipeLang.Native`, `PipeLang.Networking` and `PipeLang.Tls` source library
references and supply the selected installed provider's manifest and SHA-256
with `--native-dependencies` and `--native-dependencies-sha256`. Select the
linker required by that provider.

Await `host.ProcessNext(cancellation)` once per connection. The application
returns a bounded response and can await an admitted SDK or application operation.
A consumer with a blocking native dependency should declare the dependency
and await `Native.CallAsync` from the application callback. The host serializes
connections and owns all TLS and TCP tickets. For shutdown, cancel and await
any in-flight operation before calling `host.Close()`. A clean close releases
the listener. After a complete response, PipeServe attempts a TLS close
notification. The connection cleanup also runs after cancellation, framing
errors, or failed writes. The HTTP body, framing, header and connection
limits are documented in the [HTTP contract](../README.md#supported-http-subset-and-bounds).

With the current [PipeLang #183 SDK](https://github.com/Dockpipe-Industries/pipelang/issues/183),
a 30-second monotonic deadline starts before TCP accept and carries through
handshake, request, response and TLS shutdown. Separate 5-second handshake,
15-second request and 100-millisecond shutdown budgets remain part of the
CMake compatibility path. The listener checks PEM byte bounds before binding.
`OpenAsync` asks the selected TLS provider to prepare the server identity
before opening a socket. Cancellation or a rejected key leaves no listener.
The synchronous `Open` entry defers provider validation to the handshake.
The compatibility listener also validates credentials before readiness.

The [installed dispatch fixture](../tests/native-host/src/HostContract.pipe)
uses a source-owned test transport. The [wire fixture](../tests/native-host/src/WireHost.pipe)
uses the same installed modules with either provider. The loopback checks
exercise verified identity, refusal without trusted credentials, binary framing,
the maximum bounded response, allowlist denial, cancellation, deadlines,
cleanup and explicit hybrid policy. The inbound suite builds its own
`HybridPeer` client against the selected provider.

Use the compiled PipeServe tooling to stage the host into a fresh prefix. It
verifies the descriptor's source checksums, builds the fixtures against the
staged copy, and publishes the verified package. Use an installed prefix to
publish the dispatch fixture, the two wire peers, and the native verifier.
The dispatch fixture runs without a TLS dependency. The wire qualification
links the selected provider and uses synthetic loopback TLS credentials.

```text
native-build host-install REPO SDK SDK_SHA LINK_SDK LINK_SHA LLC LINKER OPENSSL OpenSSL|Rustls PROVIDER_DIRECTORY PROVIDER_SHA HOST_PREFIX
native-build host-test REPO SDK SDK_SHA LINK_SDK LINK_SHA LLC LINKER OPENSSL OpenSSL|Rustls PROVIDER_DIRECTORY PROVIDER_SHA HOST_PREFIX
native-build host-build REPO SDK SDK_SHA LINK_SDK LINK_SHA LLC LINKER OPENSSL OpenSSL|Rustls PROVIDER_DIRECTORY PROVIDER_SHA OUTPUT HOST_PREFIX
native-build host-verify suite FIXTURES OPENSSL SCRATCH
```

Before cutting over a long-lived service, run the same-listener check for
each provider against the installed `WireHost` fixture.

```text
native-build host-verify same-listener FIXTURES OPENSSL SCRATCH
```

The check requires 1,024 authenticated echo requests on one listener in one
native invocation. The older preview SDK reaches the byte-buffer block limit
at request 819. With the installed Linux x64 SDK from
[PipeLang #188](https://github.com/Dockpipe-Industries/pipelang/pull/188),
the check completed for both providers.

Run `host-verify` under an independent outer timeout. The Linux verifier uses
`socat` to supply the cancellation descriptor and `ss` to confirm the host
has accepted the stalled handshake and releases interrupted sockets. Use
`native-build audit-host` with a one-line argument file naming the combined
execution trace for host installation, fixture compilation and wire qualification.
CI uses `host-test` to run the installed wire suite and all 1,024 same-listener
requests before publishing the host package for each selected provider.

## Compatibility and qualification

The `PipeServe::PipeServe` CMake export and its inbound adapters remain
available throughout [DockPipe MCP #7](https://github.com/Dockpipe-Industries/dockpipe-mcp/issues/7).
The install stages the source-owned transport port and awaited application
dispatch. The CMake emitter consumes the original interfaces and synchronous
application dispatch for its C++ adapters. The DockPipe MCP repository
owns the full consumer replay and will record the cutover receipt there.
[PipeServe #21](https://github.com/Dockpipe-Industries/pipeserve/issues/21)
tracks the build and packaging cutover.

The Linux x86-64 dispatch check covers the installed application contract.
[PipeServe #13](https://github.com/Dockpipe-Industries/pipeserve/issues/13)
tracks the direct-machine-code evidence on x86-64 and ARM64, including
source-to-object and final link provenance, controlled source and link failures,
the exact #12 HTML over private mTLS in a real browser, repeatable DockPipe
artifacts and debug evidence tied to the tested executables.
