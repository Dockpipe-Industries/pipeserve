# Outbound HTTP and mutual TLS

The Linux client sends HTTP/1.1 requests to explicit IPv4 loopback origins such
as `http://127.0.0.1:8080`. Supply the origin, an origin-form target, method,
headers and a binary body separately. Each request owns its connection. The
client ignores proxy environment variables and returns redirects and other
complete HTTP responses with their status, final headers and body. Header names
are lowercase in the result. Repeated fields retain their order and header
values are bytes. Informational headers and trailers count toward the wire
header budget.

Import the installed client source libraries from an ordinary native entry.

```pipe
import PipeServe.Client;
import PipeServe.Client.Native;

var request = new ClientRequest {
    origin = "http://127.0.0.1:8080",
    target = "/mcp",
    maxResponseBytes = 65536,
    timeoutMilliseconds = 8000
};
var response = HttpClient.Send(request, token);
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
- The native SDK owns socket polling, deadline checks, and cancellation.
  The Linux fixture checks a 750 ms wall-clock bound after initiating
  cancellation or a short deadline, observes peer closure for stalled HTTP
  and TLS handshakes, and verifies that the invocation retains no TCP tickets.

## Ordinary direct-native client

Import `PipeServe.Client` and `PipeServe.Client.Native` from the two installed
source descriptors. Call `HttpClient.Send(request, token)` from a synchronous
ordinary native method. This implementation uses the installed PipeLang TCP and
TLS APIs and writes HTTP/1.1 framing in PipeLang. It handles fixed-length,
chunked, and connection-close responses, including informational responses
and repeated headers. The installed source descriptor for the implementation
is `share/pipeserve/client-native/library.json`. The source libraries install by default and use the PipeLang TLS provider.

The installed client supports PipeLang dev at
`78a046634b3c1f25b9b7ab407e922cc9a90788a6` and qualified descendants.
Build the OpenSSL TLS provider for the selected SDK using the
[PipeLang provider guide](https://github.com/Dockpipe-Industries/pipelang/blob/78a046634b3c1f25b9b7ab407e922cc9a90788a6/modules/tls/openssl/README.md).
The compiled runner builds the installed-source HTTP and cancellation
contracts with `test`. It builds the MCP fixture, browser peer, and HTTPS
catalog peer with `mcp-build`. Use an SDK with standalone JSON and server-only TLS from PipeLang
PRs #174 and #175, plus the standalone crypto package from PR #181.

The SDK reports selection of an untrusted peer and a remote
`certificate_required` alert through the same TLS peer-verification outcome.
The PipeLang client returns `http.tls_peer_verification` when it receives
that result. The pinned MCP adapter also closes an unauthenticated TLS
connection abruptly, which can surface as `http.transport_failure`. The
inventory check pairs the rejection with an authenticated request to the same adapter.
Transport timeouts, cancellations, and body limits retain separate outcomes.

The compiled `mcp` inventory group qualifies both direct and installed MCP
paths from the pinned workflow archive. Its managed fixture starts both
services in private workspaces, checks the REST runtime’s 404 and rejects a
request without a client certificate at each adapter. The replay negotiates
the MCP session and verifies all 129 descriptors. The fixture reaps the
services before disposing of the workspace.

### Linux x64 native client qualification

The exact merged SDK built and passed its contained SDK verification. The
installed PipeLang client passed status and redirect handling, binary chunked
framing, repeated headers, body limits, a stalled response, in-flight
cancellation with peer-observed socket close, verified mTLS, untrusted peers,
and required hybrid TLS 1.3. Both classical-only TLS 1.3 and TLS 1.2 were
refused in hybrid mode.

The native MCP smoke passed with the pinned direct host and installed
workflow. The full pinned acceptance replay also passed with `WireRequest`,
including per-request MCP, browser PNG reconstruction and all 129 installed
descriptor digests. The reference navigation and full-image capture now
use the same native HTTP transport. The full capture transferred 1,100,956
JSON bytes and retained the existing byte-for-byte check of the 825,648-byte
PNG across MCP and REST readback.

| Native proof input | SHA-256 |
| --- | --- |
| PipeLang SDK manifest at `78a0466` | `16a7d01334afcad6781137d2acac099c61d8bfed061bb9b559bf6138026cb86b` |
| PipeLang native link SDK manifest | `3299a3a0010c26644a93cd4bef6dcb8c79df02948f4cd091d8ae53351bed3e7f` |
| OpenSSL 3.5.10 TLS dependency manifest | `69d15ff58989671b1988355a5c8707b56b2e4609bdfb816cadd13944d4de11ff` |
| PipeServe native source library manifest | `47b175af963865da6d6a89a1c607e9747f2e2b788f9ea840da4bacdd108b6ce7` |

## SDK prerequisites and earlier compiler evidence

The install includes a checksum-addressed `PipeServe.Client` source library with
`ClientRequest`, `ClientResponse` and the `IHttpClient.Send` port. CMake exports
`PipeServe_CLIENT_SOURCE_LIBRARY` and `PipeServe_CLIENT_SOURCE_LIBRARY_SHA256`
for source-library references. The SDK admits that descriptor from an independent
project. The versioned descriptors list and pin the installed source files.
The installed source owns loopback origin parsing, body and timeout policy, TLS credential
and hybrid-policy admission, and the list of transport-controlled request
headers. The client invokes that policy on every request.

The Linux policy test imports the installed source manifest and runs as an
ordinary direct-native executable. The normal OpenSSL test workflow builds
and runs it. To run it independently, use the same SDK and dependency pins.

```sh
mkdir "$POLICY_TEST"
jq -n --arg root "$PIPESERVE_PREFIX/share/pipeserve/client" --arg digest "$CLIENT_LIBRARY_SHA" '
  {
    protocol: "pipelang.source-library-references.v1",
    libraries: [{root: $root, descriptor: "library.json", sha256: $digest}]
  }' > "$POLICY_TEST/libraries.json"
"$PIPELANG_PREFIX/bin/pipelang" build \
  --project-root "$PWD/tests/native-client-policy" --project-entry PolicyContract.pipe \
  --source-libraries "$POLICY_TEST/libraries.json" \
  --sdk-prefix "$PIPELANG_PREFIX" --sdk-manifest "$SDK_MANIFEST" --sdk-manifest-sha256 "$SDK_SHA" \
  --target linux-x64 --profile release --entry ClientPolicyTests.PolicyContract.Run \
  --llc "$LLC" --linker "$LD" --link-sdk "$LINK_SDK" --link-sdk-sha256 "$LINK_SHA" \
  --output "$POLICY_TEST/policy-contract"
test "$(timeout 10s "$POLICY_TEST/policy-contract")" = 0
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

This compiler probe describes the SDK before the installed native binding,
TCP, TLS and managed-process stories merged. The compiled replay uses those
installed contracts for its fixtures and wire requests.

## Streaming responses and replay parity

`HttpClient.SendStream(request, limit, sink, token)` transfers up to 10 MiB
to an `IHttpBodySink` in ordered chunks of at most 64 KiB. It reports status,
final headers, and the accepted body byte count on success. The limit is
inclusive and separate from `ClientRequest.maxResponseBytes`, which still
governs buffered `Send`. Sink writes are synchronous. A late transport error,
sink failure, or cancellation can leave a prefix with the sink. The sink owns
that prefix and any publication or rollback policy. The fixture writes private
parts of at most 64 KiB and publishes a part count only after success.

Use a PipeLang SDK containing [PipeLang #196](https://github.com/Dockpipe-Industries/pipelang/pull/196)
to reclaim temporary buffers during sequential streams in one synchronous
native invocation. The runtime still enforces the invocation's source
evaluation budget. The repeated-stream qualification used 1,048,576 steps
per segment in its test launcher to verify four sequential 10 MiB responses.
That workload reaches the stock launcher's 65,536-step limit.

The compiled qualification below exercises fixed-length, chunked and
close-delimited 10 MiB bodies and one excess byte after the limit. It verifies
each accepted byte against the synthetic zero-byte source. The pinned MCP replay uses the native browser page server and streams
the large REST reference through the same client.

The pinned replay serves the package catalog and workflow archive through a
native PipeLang HTTPS peer. The DockPipe installer verifies the synthetic
server certificate against its fixture CA and checks the archive digest. The
MCP adapter continues to require a client certificate.

Build the HTTPS catalog with an installed SDK containing
[PipeLang PR #175](https://github.com/Dockpipe-Industries/pipelang/pull/175).
It provides the explicit server-only `Tls.AcceptServerOnly` used by
`CatalogPeer`. Use the matching checksum-pinned link SDK and TLS provider.

The installed inventory replay validates and renders each discovery
descriptor through PipeLang JSON and hashes the canonical bytes with the
installed standalone SHA-256 provider from
[PipeLang PR #181](https://github.com/Dockpipe-Industries/pipelang/pull/181).
It compares all 129 digests on both the direct and installed paths. The
canonical CI arguments pin the SHA-256 source descriptor and native archive
manifest alongside the selected TLS provider.

The native request policy test compiles directly with `pipelang build` in the
OpenSSL test workflow. The full pinned replay remains a separate
qualification command.

The inbound package still exports its CMake target for the DockPipe MCP
consumer. The installed Rustls TLS operations from
[PipeLang PR #182](https://github.com/Dockpipe-Industries/pipelang/pull/182)
are available to ordinary PipeLang. The current inbound server awaits an
async transport interface. A direct-native probe successfully awaited
`Server.ProcessNext` with a source-owned mock transport. Substituting a real
`Tcp.Accept` failed with `blocking Tcp calls are forbidden in async methods,
lock bodies and finally`. Converting the existing public ports into source
interfaces also broke the generated C++ host's overrides.
[PipeLang #183](https://github.com/Dockpipe-Industries/pipelang/issues/183)
tracks the async I/O and consumer compatibility requirements for this port.

## Linux x64 qualification

The canonical PipeServe GitHub Actions workflow provisions the pinned installed
PipeLang SDK, link SDK, and native dependency manifests for OpenSSL and Rustls.
The compile step passes a declarative argument file directly to `pipelang build`
to build `tooling/native-build/src/Entry.pipe` as `PipeServe.Build.Entry.Run`.
The source-library reference document pins `PipeLang.Native`,
`PipeLang.Processes`, and `PipeLang.Json` to that SDK. Each CI test step passes
a declarative file with one argument per line to the compiled entry and runs
under an independent timeout. CI audits the compile and outbound test process
tree. SDK and provider provisioning remain separate upstream build steps.

The compiled runner checks the SHA-256 digest of the prebuilt upstream Rustls
archive. It uses the pinned Rust 1.99.1 toolchain to build PipeLang's crypto
archive from the pinned checkout and Cargo lockfile. It publishes the Rustls
and crypto archives, headers, lockfile, and checksum list in one relocatable
bundle for the upstream binding builds and legacy Rustls qualification.

```text
native-build rustls-inputs PIPELANG_SOURCE COMMIT RUSTUP ARCHIVE_URL OUTPUT
```

From a Linux x86-64 PipeServe checkout, set `SDK` and `LINK_SDK` to the
absolute paths of installed SDKs built from the same PipeLang revision. Set
`SDK_SHA` and `LINK_SHA` to their verified manifest digests, and set `LLC`
and `LINKER` to absolute executable paths.

Install `jq` to generate the source-library reference document. Install
`socat` at `/usr/bin/socat` before running `native-build test`. The cancellation
fixture uses it to pass a private FIFO to the client.
The replay build also requires `jq` at `/usr/bin/jq`.

```bash
REPO=$(pwd -P)
references=$(mktemp)
trap 'rm -f -- "$references"' EXIT

jq -n --arg pin "$SDK_SHA" '{
  protocol: "pipelang.source-library-references.v1",
  libraries: (["PipeLang.Native", "PipeLang.Processes", "PipeLang.Json"] |
    map({sdk_library: ., sdk_manifest_sha256: $pin}))
}' > "$references"

"$SDK/bin/pipelang" build \
  --project-root "$REPO/tooling/native-build" --project-entry Entry.pipe \
  --source-libraries "$references" \
  --sdk-prefix "$SDK" --sdk-manifest "$SDK/share/pipelang-model/sdk-manifest.json" \
  --sdk-manifest-sha256 "$SDK_SHA" --link-sdk "$LINK_SDK" --link-sdk-sha256 "$LINK_SHA" \
  --llc "$LLC" --linker "$LINKER" --target linux-x64 --profile release \
  --entry PipeServe.Build.Entry.Run --output "$REPO/native-build"
```

For the OpenSSL client, set `OPENSSL` to the absolute path of the fixture
OpenSSL executable and `PROVIDER_DIRECTORY` to the absolute path of the
installed OpenSSL native provider directory. Set `PROVIDER_SHA` to the
trusted SHA-256 digest of `PROVIDER_DIRECTORY/native.json`. Set `OUTPUT` to
a fresh absolute path outside `REPO`, under an existing directory.

```bash
./native-build test "$REPO" "$SDK" "$SDK_SHA" "$LINK_SDK" "$LINK_SHA" \
  "$LLC" "$LINKER" "$OPENSSL" OpenSSL "$PROVIDER_DIRECTORY" "$PROVIDER_SHA" "$OUTPUT"
```

For Rustls, use `Rustls` as the provider argument and supply its installed
native provider directory and manifest digest. Keep the linker's invocation
name for multi-call binaries such as LLD. The fixture OpenSSL binary generates
credentials and acts as the TLS peer for either client provider.

`install` verifies the pins and compiles an installed client from a relocated
staging directory before publishing the package prefix. `test` also runs the
HTTP, cancellation, mTLS and streaming contracts before publication.
`test-installed` takes an existing installed prefix in the last argument and
runs the same contracts without rewriting it. Move the SDK, link SDK, provider
directory and PipeServe install to new locations and pass their original pins
to exercise relocation. A failed verification cannot publish a new prefix.

The test covers compatible TLS 1.2 and 1.3, verifies mTLS and rejects invalid
identities. For the positive hybrid case, use `test-hybrid` with an OpenSSL
3.5 peer and a hybrid-capable client provider. The peer offers only
`X25519MLKEM768`. Required hybrid also refuses classical-only TLS 1.3 and TLS
1.2 peers.

The inbound CMake export remains available pending the PipeServe #19 host and
DockPipe MCP #7 consumer cutover. PipeServe #20 owns the full MCP acceptance
replay and its browser parity.

The replay integration uses the same compiled runner. The CI argument files
for `mcp-build` name the installed client package, crypto source descriptor,
and both native dependency manifests with their SHA-256 pins. Only the six
compiled fixture executables are published by `mcp-build`. The `mcp`
argument files select workflows, inventory, controls, or browser
qualification with bounded child processes and a private temporary directory.

The installed consumer replays [MCP PR #6](https://github.com/Dockpipe-Industries/dockpipe-mcp/pull/6)
at `658fc0bb46310b4a6f9ab809d8ae5a9e80a29227` with separate loopback REST
and MCP services and disposable credentials. Build and package that exact
checkout with the REST runtime pinned by its `tooling/native-source.lock`
(`1aaf129c141723d63542455075aeb19dfba967b3`). The native fixture verifies
the package archive SHA-256 before installing it through its TLS catalog.

Run the compiled `mcp-build` entry against the installed SDK and provider
inputs. Run the resulting fixtures with the
[scenario commands in the Linux x64 workflow](https://github.com/Dockpipe-Industries/pipeserve/blob/b4843f1173fc3b25b67259576d6981eaeeaeafab/.github/workflows/ci.yml#L356-L399).
The [replay parity map](mcp-replay-parity.md) lists their arguments and checks.

The Linux x64 native client suite passed with the pinned SDK provider and
synthetic OpenSSL 3.0 and 3.5 peers. The 3.5 fixture proved the hybrid-only
exchange and both downgrade refusals. The MCP replay separately passed the
direct session and per-request paths, browser PNG framing, and installed
discovery against all 129 descriptor digests. The independent full-image
reference returned 1,100,956 bytes of REST JSON.

| Input or artifact | Verified identity |
| --- | --- |
| PipeLang installed SDK manifest | `1f2f3a784cfeebc0093f13138c111fa9f07ee18a186925da2b8ed2172fd6a949` |
| PipeLang executable link SDK manifest | `1c7a8c2c0465b17495bd434c8c58b89d0127e15304960035b56486735abaeb5a` |
| PipeServe installed client archive | `3c52c58e89d4252873bb937194eb4c629df5ff42a0a0bd20571931043703ca31` |
| PipeServe installed client source manifest | `a34d10c90bee641dec5d5ab75c2b2cfc2b35b5d9a15be787a679c975f44fb96a` |
| OpenSSL 3.5.10 source archive | `809c73022dfbda5dc7c6c6908cb838d59cbbace61c02f4e6b5cbf0b3c456ca03` |
| DockPipe REST runtime binary | `91616ab3d23c1243d29a125989191530bf6e498f3b2a038d159d7b3d5acf4cad` |
| MCP direct adapter binary | `baef323edf7a817b5be87ee30384dd0ba38b632758dd319f0bea6274fa3acee0` |
| Installed MCP workflow archive | `60797faa4dd1e3b12636d4d50d4bf076a591521e6278ccca2455ffee8d963bc5` |

The replay with the PipeLang HTTPS catalog also passed on Linux x64 using
the SDK from PipeLang `0403df07e35e0419612309d92149664042bb88c3`.
Its installed SDK manifest was
`0ab5da86287fb62b3e5e7452e4ac5891769d0d434ad11643f3f62af0c07521fa`.
Its link SDK manifest was
`3299a3a0010c26644a93cd4bef6dcb8c79df02948f4cd091d8ae53351bed3e7f`.
This replay verified the catalog download, both MCP paths, all 129 installed
descriptors, and reconstruction of the 825,648-byte PNG from the
1,100,956-byte REST response.

The native descriptor verifier and direct policy test passed on Linux x64
with the official SDK for PipeLang dev `883ed98625dd10c2290ae0c24596b684069e49f1`.
The installed SDK manifest was
`66c03e870ce4c2538cd7c83a4d8b1ed68f492df9f468a47cd60c1c52628d44e5`.
The link SDK manifest was
`ada65d575c9e6f37fbec2d907b8c899a31ff65504a3795cf1fd25a55d55d4927`.
The same replay matched all 129 descriptor hashes using the canonical bytes
produced by the PipeLang verifier and repeated the full browser media lane.

The Linux x64 replay with native descriptor hashing used the installed
SDK manifest `8f9a92491487c487139126b025a6fe647c30f9b040799d32bae5fd45b15bcc50`,
the link SDK manifest `13467ce3827e956a70c183582a8e045e4280d344ae898914f4728741d6bc065b`,
and standalone crypto manifest `cda61c75cb81af4c38f95cdbfbc18d903ae78f4c6f755911741838b07ddcaec0`.
