# MCP acceptance replay parity

The reference is [DockPipe MCP PR #6](https://github.com/Dockpipe-Industries/dockpipe-mcp/pull/6) at
`658fc0bb46310b4a6f9ab809d8ae5a9e80a29227`, with REST runtime
`1aaf129c141723d63542455075aeb19dfba967b3`. Run the replay in the canonical
Linux x64 CI workflow with Chromium enabled.

| Pinned assertions | Qualification |
| --- | --- |
| `inventory_contract.py` selects the checksummed workflow archive, installs it from the TLS catalog, starts the installed package, and compares every descriptor. | The managed native fixture verifies the archive SHA-256, serves the TLS catalog and launches the direct and installed adapters in scoped workspaces. `ReplayInventory` negotiates the legacy protocol, checks notification status and JSON-RPC identity, rejects repeated cursors, missing or duplicate names, requires multiple pages and exactly 129 results, and compares each canonical digest in `ReplayDigest` using installed SHA-256. |
| `adapter_contract.py` streams a full REST capture of the dense page and compares its metadata and bytes with the MCP and REST screenshot export. | `ReplayImage` streams the reference into bounded parts. `ReplayPng` validates and decodes the PNG, and `ReplayScreenshot` verifies the exported dimensions, size and digest, then compares every chunk’s metadata, offset and bytes. The first chunk goes through MCP and the rest go through loopback REST. The cutover check compared the original replay and native stream on the same browser session. |
| `adapter_contract.py` checks browser grant, viewport, navigation, PNG projection, discovery from a second client, accessibility snapshot, click, find, stop and close. | `FixtureBrowser` owns the live browser session through grant discovery, viewport, navigation, projection, reconnect, accessibility actions, find, stop and close. It uses the pinned dense page for the complete capture and readback. |
| `mcp_contract.py` checks direct authenticated negotiation, preview and full request limits, workflow validation and planning, review, operator approval, idempotency, reconnect, events, artifacts, broker monitoring and cancellation. | `ReplayApproval`, `ReplayRun`, `ReplayArtifact` and `ReplayCancellation` verify approvals, reconnect, broker results, preview artifacts and ordered cancellation in the native fixture. The direct discovery inventory independently verifies the fixed workflow tools, cursor progress and pinned hashes. |
| `modern_contract.py` checks per-request discovery, public metadata, absence of session cookies, workflow review, REST approval and second-client monitoring. | `ReplayModern` verifies advertisement, per-request headers and metadata, discovery, approval, start and monitoring in the native fixture. |
| `adapter_contract.py` checks credential refusal, registry and scoped capabilities, policy preview, workspace reads and writes, Git conflict review, reviewed CLI and package dependency retention. | `McpFixture` rejects a missing client identity. `FixtureRegistry` checks remote schemas, dependency review, process identity, activity, scoped sessions, Access Matrix preview, binary paging and patching, and stale Git conflict review. `FixtureCli` retains exact operator argv, denied unapproved starts, reviewed package execution and clone, and dependency bytes after archive replacement. |

The discovery map is copied from the pinned acceptance scripts. Its SHA-256 is
`d45e96bb05d84642bb4d3371c317b72cda7423c64aa14ca971de810df153ad15`.
The native inventory check has also passed against the direct adapter using
the same map and fixture capabilities.

The browser transfer accepts at most 2 MiB of HTTP body bytes, keeps at most
16 KiB of stripped JSON metadata, and spools base64 in 16 KiB parts in a
private disposable directory. It validates 16 KiB binary screenshot pages
against ranges loaded from the reference parts. The fixture stores the MCP
and REST pages during the live session and closes the browser before starting
the base64 decoding workers. CI also checks malformed and truncated base64
and deliberately changes a reference byte to verify that a mismatching
screenshot chunk is rejected. The local pinned fixture produced
825,648 PNG bytes in a 1,100,956-byte REST body.

The standalone SDK limits source evaluation to 65,536 steps per invocation.
Combined discovery and hashing reached that limit on the pinned live
fixture. The replay bounds discovery to 16 page requests, separates wire
requests from metadata checks, and verifies eight descriptors per hashing
worker. Browser decoding uses workers with at most 1,024 encoded bytes per
invocation. Each worker has an independent deadline and output limit.

The canonical CI build entry is the compiled PipeServe runner’s `mcp-build`
operation. It reads the pinned inputs from a declarative argument file and compiles
`PipeServe.McpReplay.McpReplay.Run` with installed PipeLang Native, Networking,
TLS, Processes and JSON, installed PipeServe common and native client
libraries, and the standalone PipeLang SHA-256 binding. The build also compiles
`PipeServe.McpFixture.McpFixture.Run` from
`tests/native-mcp-fixture` to launch the runtime and direct adapter, create
private short-lived credentials, and verify the ready addresses and cleanup.
Its first six arguments are the REST runtime, direct adapter, private scratch
root, `McpReplay` executable, OpenSSL executable and scenario. Each artifact
comes from the explicitly selected Linux x64 inputs.

| Scenario | Additional arguments |
| --- | --- |
| `modern`, `approval`, `approval-preview`, `cancellation` | None |
| `inventory` | `CatalogPeer`, the workflow archive, its exact SHA-256, and the descriptor map |
| `registry` | `FixtureRegistry` executable |
| `cli` | `FixtureCli` executable |
| `browser` | `BrowserPeer`, Chromium executable, and the `McpFixture` executable |

The cutover qualification compared the full decoded PNG and metadata from
the original replay with the native stream on the same Chromium session.
[The hosted run](https://github.com/Dockpipe-Industries/pipeserve/actions/runs/47626939072)
matched all 825,648 PNG bytes and their metadata.
The Linux job provisions Bubblewrap and socat and requires a nested headless
Chromium render before it builds the SDK. It runs the native browser, legacy
and per-request workflows, registry, reviewed CLI and both inventory cases.
