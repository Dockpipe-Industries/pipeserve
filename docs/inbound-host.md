# Installed PipeServe host

An ordinary PipeLang application implements `PipeServe.Http.IHttpApplication` and
supplies it to `PipeServe.Hosting.Server`. The server calls
`Handle(HttpRequest) -> Result<HttpResponse,string>` once for each accepted,
allowlisted and completely framed request. Request and response bodies are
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

`Server.ProcessNext(cancellation)` is an asynchronous one-connection operation.
The application callback is synchronous and returns a bounded response. The
HTTP body, framing, headers and connection limits are the same as those in the
[HTTP contract](../README.md#supported-http-subset-and-bounds).

The installed host dispatch check in [CI](../.github/workflows/ci.yml) builds
and runs the real server and a source-owned application against the admitted
library from the install prefix. Its source-owned test transport verifies
fragmented binary framing, allowlist denial, duplicate-length rejection and
connection close. The SDK-backed TLS listener depends on
[PipeLang #183](https://github.com/Dockpipe-Industries/pipelang/issues/183).

## Compatibility and qualification

The `PipeServe::PipeServe` CMake export and its inbound adapters remain
available throughout [DockPipe MCP #7](https://github.com/Dockpipe-Industries/dockpipe-mcp/issues/7).
The install stages source-owned interfaces for ordinary PipeLang and the
CMake emitter consumes the original interface declarations for its C++ adapters.
[PipeServe #21](https://github.com/Dockpipe-Industries/pipeserve/issues/21)
tracks the build and packaging cutover.

The Linux x86-64 dispatch check covers the installed application contract.
[PipeServe #13](https://github.com/Dockpipe-Industries/pipeserve/issues/13)
tracks the direct-machine-code evidence on x86-64 and ARM64, including
source-to-object and final link provenance, controlled source and link failures,
the exact #12 HTML over private mTLS in a real browser, repeatable DockPipe
artifacts and debug evidence tied to the tested executables.
