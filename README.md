# PipeServe — binary-safe HTTPS module candidate

PipeServe is a PipeLang HTTP module. The development branch contains the source
candidate ahead of release and production qualification. The compiler/runtime
owns general binary values and source semantics;
this module owns HTTP. There is no Qt, UI, WASM, Python, Go or knowledge-domain
implementation dependency in the service.

## Source ownership

Every authored class, interface and record has its own `.pipe` file:

- `src/Http`: request/response values, syntax, authority/target validation, parser,
  serializer, application port and resource-policy constants.
- `src/Tls`: verified identity value, client identity policy and transport contract.
- `src/Hosting`: connection lifecycle coordinating those responsibilities.

The project compiler resolves explicit module identities/imports. There is no
source concatenation, private generated-type inventory or handwritten native HTTP
server. The inbound native adapter owns POSIX sockets, polling, signals and the maintained
TLS provider. Applications inject `IHttpApplication`; DorkPipe supplies its own
PipeLang MCP dispatch and source permissions through that port.

## Outbound client

Linux x64 standalone PipeLang applications can import the installed native HTTP
client source libraries and link the PipeLang TLS SDK. Configuration and
qualification are documented in [the outbound client guide](docs/outbound-client.md).

## Installed inbound host

Ordinary PipeLang applications can build the installed PipeServe HTTP server
with a source-owned application port. See the [installed host guide](docs/inbound-host.md)
for the consumer contract and its qualification.

## Native TLS contract 2

The prior contract1 returned UTF-8 strings and has been replaced. TLS transports
**octets**, not text. The binary-safe interface is intentionally version2:

| Operation | Owned result/contract |
| --- | --- |
| Accept(token) | verified peer fingerprint and opaque process-local connection ID |
| Read(id,maxReadBytes,token) | ByteBuffer, with explicit maximum1..4096 bytes |
| Write(id,ByteBuffer,token) | exact plaintext bytes written; native write cap128KiB |
| Close(id) | bounded cleanup and handle invalidation |

Reads never decode UTF-8. PipeServe frames bounded bytes, decodes only its supported
ASCII header subset after framing, and passes arbitrary body octets unchanged.
Content-specific decoding belongs to the application. `ByteBuffer` is a general
owned PipeLang value, with1MiB scalar payload cap and explicit byte operations/
UTF-8 conversion; no raw native pointers reach ordinary source code.

Success, Cancelled and Failure use the existing owned Result contract. Native
library errors are redacted; invalid/closed handles and concurrent native operations
fail rather than dereference foreign memory. The adapter serializes one active
connection; queued clients are serviced within that explicit scope. No hard native
I/O interruption is claimed. Accept/handshake/I/O deadlines are30s/5s/15s; shutdown
is best effort within100ms and resource release is authoritative even after a peer
leaves. Native signal handling is thread-scoped, not process-global.

## Explicit provider selection

Set **`PIPE_SERVE_TLS_BACKEND=Rustls` or `OpenSSL`**. There is no implicit provider,
no automatic fallback and no runtime plugin framework. Build separate binaries to
use both providers. `TlsTransport::backend()` and installed CMake metadata identify
the compiled provider and native contract version.

Rustls uses maintained **rustls-ffi0.15.7**, rustls0.23.46, AWS-LC-rs1.18.2 and
AWS-LC-sys0.46.0. AWS-LC is explicitly selected, non-FIPS. It does not use or load
OpenSSL. The C ABI is not assumed stable across rustls-ffi releases: exact header
and static-library hashes are paired and verified. The pinned0.15.7 header requires
a narrow C++ include shim selecting its existing fixed-width-enum branch, restoring
the macro afterward and asserting representation/version. No custom Rust TLS
binding or TLS/cryptographic protocol is implemented here.

The separate PipeLang crypto ABI1 supplies only certificate SHA-256 using maintained
RustCrypto sha2=0.10.9. Generic cryptography belongs in that reusable module, not
PipeServe HTTP. No encryption/signature/password-hashing framework is added.
OpenSSL remains independently selectable, using its TLS and high-level EVP APIs.

Rustls inputs are explicit `PIPE_SERVE_{RUSTLS_HEADER,RUSTLS_LIBRARY,CRYPTO_HEADER,
CRYPTO_LIBRARY}` paths plus matching `_SHA256` values. OpenSSL inputs are explicit
include/architecture-include and SSL/crypto library paths. SDK manifest/compiler/
runner hashes are in `sdk.sha256`. No dependencies are silently downloaded during
builds. The DorkPipe consumer additionally verifies its own committed lock.

## Authentication and deployment

TLS1.2/1.3 and client certificates from the explicitly selected CA are mandatory.
Both providers validate chains and expiration. Session caches/tickets are disabled;
each connection performs certificate validation. A CA-trusted but unmapped leaf
certificate receives403 before application dispatch. Its identity is the lowercase
SHA-256 of certificate DER, not a request header. Applications separately map that
identity to source/operation grants; trust in the CA is not unrestricted data access.

The initial issuance policy is short-lived client certificates (at most24h), controlled
CA issuance and explicit allowlist removal/restart for revocation. Online CRL/OCSP,
hot reload and a certificate-issuance service are not implemented. Renewal changes
the DER fingerprint: pre-authorize the new certificate with the same application
grants, rotate, then remove the old grant and restart. Overlap consumes allowlist
entries. Use private key references; do not embed credentials in `.pipe` or artifacts.

This is a private machine-client mTLS path, not OAuth discovery or universal MCP
client compatibility. Standard Cloudflare public HTTPS proxying terminates client
TLS at the edge; it does not preserve that client certificate into the origin TLS
handshake. A private TCP route/client connector carrying an **inner** verified TLS
stream is the proposed end-to-end path. Forwarded headers are never trusted as TLS
identity. Actual NAS/Cloudflare deployment remains unverified; see the DORK-001
Cloudflare audit before selecting a route or claiming end-to-end mTLS.

## Supported HTTP subset and bounds

HTTP1.1 origin-form requests, ASCII headers and arbitrary binary bodies are supported.
Host authority and target syntax are checked before dispatch. Duplicate/conflicting
headers, Transfer-Encoding, obsolete folding, control/header injection and ambiguous
framing fail closed. Response framing is method/status-aware: HEAD204304205 do not
emit forbidden body bytes. Applications supply validated generic headers, including
Allow on405; framing headers cannot be overridden. Framework errors are empty
text/plain, not MCP-specific JSON. Raw responses default to octet-stream.

Resource policy:1KiB request headers,64 headers, method32/target256/header-name128
bytes,16KiB request body,64KiB response body and4KiB response headers. Aggregate input
is checked **before append**, against header+delimiter+body budget, independently of
native chunk size. Oversized injected transport results are rejected. The header
ceiling reflects independent worst-shape qualification under the unchanged65,536
source-step budget; raising it requires new resource evidence.

No chunked transfer, HTTP2, SSE, WebSockets, persistent connection, repeated response
header fields/cookie framework, arbitrary request-target forms or streaming bodies
are claimed. One request is processed per connection, which is then closed. These
limits are not complete HTTP1.1 conformance. Documents/content never approve actions.

## Qualification and updates

GitHub Actions defaults to the independently published Linux x64 PipeLang
SDK for the pinned revision. The workflow checks the archive digest and
verifies the installed SDK against its manifest. A manual source build
of the same revision is available for timing comparisons. Local qualification
uses `sdk.sha256` for the published manifest, compiler and runner.

Run the installed host and client contracts with OpenSSL and Rustls. The
client qualification exercises synchronous and awaited calls separately.
The host must reject an invalid server key before it publishes readiness.

Use declared `workflows/build/config.yml` and `workflows/test/config.yml`, with exact
SDK/provider inputs and a fresh absolute `PIPE_SERVE_PROOF`. Native work runs through
the independently qualified PipeLang containment runner:2GiB aggregate,1GiB workload,
zero swap, process caps, serialized heavy compilation and unchanged proactive stops.
`PIPE_SERVE_SANITIZE=ON` instruments C++ bindings/tests with ASan/UBSan; it does not
instrument Rust/AWS-LC internals. Generated native code stays outside authored source.

Tests include raw ff/NUL/incomplete-UTF8 octets, fragmentation, malformed/oversized
requests, Host/target grammar, smuggling/framing negatives, response rules, required/
untrusted/expired certificates, denied identities, TLS1.3 interoperability, mismatched
keys, malformed TLS, cancellation during handshake/read, invalid handles, initialization
failure, repeated teardown, descriptor cleanup and concurrent attempts. Passing these
bounded cases is not general correctness, production or cross-platform proof.

The qualified target is Linux x86-64. Linux ARM64 is an upstream supported build
path, not an executed acceptance result here. Synology may need a supported container
userland matching libc/CPU requirements; do not copy a GNU binary into DSM and assume
compatibility. No live NAS, public service, Cloudflare resource, paid provisioning,
Git commit/push or publication is performed by these candidate workflows.

Static releases must retain all rustls/AWS-LC/RustCrypto notices and Cargo.lock/build
provenance. Monitor upstream advisories; update source/toolchain/locks deliberately,
rebuild provider and consumers, rerun hostile/ownership/interoperability tests and
refresh all paired artifact hashes. A local source build is recorded; independent
rebuild reproducibility and physical ARM64/NAS certification remain separate gates.
