<!-- SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io> -->
<!-- SPDX-License-Identifier: Apache-2.0 -->

# Pinned MCP peers

These test servers use unmodified official SDK libraries. The authored Python
and TypeScript fixtures serve native A2UI 1.0; the recipe and calculator run
unchanged from A2UI commit `53a931343970b374ee4a213ef036282afd5f27b4`.
They are test dependencies, separate from the Qt libraries.

Use Python 3.13.5, uv 0.7.19, Node 22.16.0 and its bundled npm 10.9.2:

```sh
python3 tests/mcp/agents/prepare.py --output /tmp/mcp-peers \
  --python /path/to/python3.13 --uv /path/to/uv --node /path/to/node
cmake -S . -B build -DA2UI_WITH_MCP=ON -DA2UI_WARNINGS_AS_ERRORS=ON \
  -DA2UI_MCP_LIVE_TESTS=ON -DA2UI_MCP_PEERS=/tmp/mcp-peers \
  -DA2UI_MCP_NODE=/path/to/node
cmake --build build
ctest --test-dir build -L mcp-live --output-on-failure
```

The output must be a new directory outside the source tree. Preparation checks
runtime versions, verifies the source archive SHA-256 before extraction, builds
A2UI core 0.8.0 and agent SDK 0.13.0 in a separate locked builder, installs Python
packages with `--require-hashes`, and runs `npm ci --ignore-scripts`. Only the
supplied runtimes and isolated environments are used. `runtimes.json` also
records the official Linux ARM64 Node archive hash used for validation. Other
platforms supply the same exact runtime versions and record their executable
hashes. No step downloads a floating runtime or runs an npm install script.

`build-manifest.json` records source, executable, wheel, lock, compiled fixture
and unchanged sample hashes. Python license inventories, npm dependency trees
and integrity locks are written beside it. The download cache may be shared
through `--cache`; its source archive is verified again on every preparation.
The checked-in `.in` files describe the roots of the complete hash locks. To
change a peer, regenerate its lock with the pinned uv or npm, review the
resolved versions and licenses, then prepare a new output directory.

| Peer | SDK | Wires | Transports |
| --- | --- | --- | --- |
| Python v1 | `mcp==1.30.0` | 2025-11-25 | stdio, HTTP JSON, HTTP SSE |
| Python v2 | `mcp==2.3.0` | 2025-11-25, 2026-07-28 | stdio, HTTP JSON, HTTP SSE |
| TypeScript v1 | `@modelcontextprotocol/sdk==1.30.1` | 2025-11-25 | stdio, HTTP JSON, HTTP SSE |
| TypeScript v2 | `@modelcontextprotocol/server==2.4.0`, `client==2.4.0` | 2025-11-25, 2026-07-28 | stdio, HTTP JSON, HTTP SSE |
| Frozen recipe and calculator | Python v1 | 2025-11-25 | stdio, legacy HTTP+SSE |

The Qt `mcp-live` test has 22 workflow rows. The native rows create two surfaces,
mount Core nodes, invoke a granted button action with an object-producing
argument function, apply data-only updates, and check one template read. Result
metadata overrides a deliberately unusable descriptor URI. Server receipts
check arguments and dispatch counts, including no ungranted call, isError
without writes, a quiet two-second response and cancellation settling once.
Each row ends with no pending requests, operations or surface subscriptions.
Raw RPC traces and HTTP bytes are retained under the build's `mcp-results`.
A separate `mcp-sdk-clients` test runs six HTTP rows using the locked TS clients.
Both tests carry the opt-in `mcp-live` label.

TS v2 explicitly serves or rejects the older wire. Its client explicitly pins
modern mode or selects legacy mode and checks `getNegotiatedProtocolVersion()`.
The Qt rows check the negotiated version too. TS v1 keeps the SDK's default draft-07
tool schemas; TS v2 declares 2020-12. The client translates supported draft-07
constructs before Core validation. Python v2 may return JSON in SSE mode
when a handler emits nothing. Its SSE fixture sends progress during `show`;
the test checks an actual `text/event-stream` response. Quiet calls still test
a wait longer than the configured idle and HTTP header limits.

The recipe succeeds at MCP and its v0.9 UI is refused with “requires explicit
A2UI version 1.0”. The calculator returns a plain calculation; its HTML resource
is absent in the frozen source and fails with the recorded remote error. The
HTML build is deliberately not run. Neither sample is a native rendering pass.
The JMESPath corpus is pinned separately under `tests/mcp/fixtures/jmespath`.
The published runtime profile is an explicit host opt-in and keeps the fixed
unsupported notice for HTML apps.

Refresh the captured SDK fixtures with one command after building the live target:

```sh
python3 tests/mcp/agents/capture.py --build build --peers /tmp/mcp-peers \
  --output tests/mcp/fixtures/sdk
```

The command reruns both live tests and refuses failed or incomplete workflows.
The sanitizer replaces IDs consistently across requests, replies, progress and
cancellation, fixes ports and dates, and retains original SDK JSON spelling.
Complete SSE events become decoder inputs, including replies on the cancelled
legacy GET stream. Partial events stay in the raw build output; the sanitizer
omits the legacy endpoint event from decoder inputs. `sources.json` binds fixtures to package
locks and source hashes. Authored golden cases and adversarial mutations live
outside `fixtures/sdk` and are labelled separately in the tests.

The preparation also installs the unchanged
`@modelcontextprotocol/server-filesystem==2026.8.31` using its committed npm
integrity lock. The package omits its named LICENSE file; preparation fetches
the hash-pinned license from its published source revision (MIT/Apache-2.0
transition) and writes it outside the repository. `mcp-upstream` loads the
unchanged filesystem payload against a fresh temporary root, performs a
read-only host bootstrap, then tests native button actions and confinement.

Add `--with-kanban` to preparation to build the frozen Kanban server and its
scripted A2A agent. The complete Python hash lock and npm integrity lock are
under `kanban/`. Preparation uses `npm ci --ignore-scripts --legacy-peer-deps`
for the frozen single-file plugin's older Vite peer range, then compiles the
unchanged server and app. It verifies every original source file afterward.
The agent runs with `KANBAN_AGENT=scripted`, without a model or API key.
`kanban-manifest.json` records source and app hashes; Python and Node license
inventories stay in the external output directory.

When A2A and the viewer are built, `mcp-upstream` carries the same `mcp-live`
label. Its Kanban row mounts the viewer's `Main.qml` with separate outer and
MCP sessions. The frozen agent's `streaming:false` card selects `message/send`.
The row checks board counts, edits the Quick-Add fields, and verifies that its
button is denied without a grant on the outer processor. Agent-directed move
and layout turns update the board. The MCP sidecar uses automatic discovery,
negotiates 2025-11-25, bootstraps `open_board` and shows the fixed notice without
reading HTML. It records the card, safe errors, A2A and MCP HTTP traces,
tree/props and source hashes under `mcp-upstream-results`. HTML drag/drop,
selection and bridge traffic are unavailable.
Build with `-DA2UI_WITH_A2A=ON` to include these viewer evaluations.
