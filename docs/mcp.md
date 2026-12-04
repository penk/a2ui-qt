<!-- SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io> -->
<!-- SPDX-License-Identifier: Apache-2.0 -->

# MCP

Build the optional `A2ui::Mcp` target with `-DA2UI_WITH_MCP=ON` and discover
it with `find_package(A2ui REQUIRED COMPONENTS Core Mcp)`. It uses Qt Core
and Network and runs with a `QCoreApplication`. Core itself remains QtCore-only.
The whole source project's configure still requires the Quick development kit.

`mcp/mcpclient.h` provides discovery, a complete tools snapshot, `callTool`,
`readResource`, and cancellation handles. It supports exactly `2026-07-28`
and `2025-11-25`. A client owns one unparented `McpTransport` on its thread.
All methods, handles, callbacks and signal handlers belong to that thread.
Handlers may close or delete the client and must not throw. Retain the
move-only `RequestHandle` until completion; dropping it cancels local waiting.
Destroying the client drops callbacks. Explicit `close()` settles outstanding
calls as cancelled before releasing their payloads.

Modern clients use `server/discover`, per-request version/client metadata,
and mandatory `resultType` validation. Older clients initialize once and send
`notifications/initialized`. Automatic selection permits a single older
opening only when the discovery transport establishes a permitted fallback.
A modern peer that advertises only older versions does not establish that it
accepts initialization. Select the older revision explicitly in that case.

Tool descriptors retain their raw JSON, schemas, annotations and metadata.
Schemas outside Core's closed 2020-12 profile disable the individual tool.
Arguments and supplied structured results are validated. Resources are owned
JSON/text/blob values; resource identifiers are never fetched as network URLs.
The low-level host API performs no rendering, catalog registration, grants,
resource hydration or data-model writes. Discovery supplies no authority.

Requests have fresh string IDs and settle once. Queue, frame, JSON structure,
result, pagination, deadline and cancellation-identity limits are set before
opening. A cancelled dispatched request keeps a tombstone until that client
generation closes; exhaustion closes the generation. Late cancelled replies
are discarded. Other unknown, duplicate or mismatched IDs fail the protocol.
There is no automatic replay or process restart. Cancellation cannot prove a
remote effect did not happen. Errors contain local reasons and numeric remote
codes, without remote stack traces or request arguments.

Optional features (Apps, Tasks, sampling, roots, elicitation and subscriptions)
are not advertised. Modern interaction results fail explicitly; older server
requests receive method-not-found, except `ping`. No MCP protocol code enters
Core or customer component implementations.

## Stdio

Construct `StdioTransport` with a host-selected absolute executable, argument
list and absolute working directory, then give it to `McpClient`. Arguments
are passed directly to QProcess. No shell is inserted, nothing is installed,
and a child is never restarted automatically. `inheritEnvironment` copies
only named host variables; `environment` supplies explicit overrides. All
other host environment variables are absent.

Stdout is compact JSON-RPC framed by LF, accepting CRLF and split UTF-8 input.
Non-JSON output, oversized lines and unterminated EOF fail the connection.
Stderr is a separate bounded tail available through `stderrTail()`; it never
becomes a protocol message or a local error reason. Writes are queued within
limits and fed in chunks under backpressure. Cancelling an untouched queued
frame withdraws it; a partially written frame finishes to preserve framing.
The matching cancellation notification follows on the ordered channel.

Close drops unwritten work and closes stdin, waits asynchronously for two
seconds, sends terminate, waits two seconds more, then kills the owned child.
The cleanup state survives transport destruction without blocking its caller.
A host must keep its event loop running to finish asynchronous shutdown; on
application quit any remaining owned child receives kill. The grace interval
is configurable before opening, primarily for host shutdown policy and tests.

## Streamable HTTP

Construct `HttpTransport` with a host-selected `HttpOptions::endpoint` and
pass it to `McpClient`. HTTPS uses normal certificate and hostname checks.
Redirects, URL credentials, configured queries and fragments are refused.
Plain HTTP requires `allowLoopbackHttp`, accepts only loopback, and refuses a
bearer provider. HTTP `localhost` dials 127.0.0.1 with the original Host field.

The bearer provider receives only the exact endpoint origin. Its output is
validated and its identity must stay unchanged throughout a generation;
close and reopen to change credentials. Anonymous access is supported. There
is no OAuth, credential prompt, cookie sharing, cache, browser Origin, or
HTTP authentication reuse. An explicit proxy is optional; otherwise Qt's
application proxy is used. Proxy authentication fails without a prompt.

Each POST advertises JSON and SSE. Modern requests carry version/client
metadata plus `MCP-Protocol-Version`, `Mcp-Method`, applicable `Mcp-Name`,
and all statically reachable `x-mcp-header` parameter headers. Header names
and primitive types are checked when listing tools. Unsafe values use the
`=?base64?...?=` UTF-8 encoding, including sentinel-shaped strings. A header
mismatch invalidates discovery and fails the call without resubmitting it.

Automatic discovery accepts one older initialization only after a bounded
JSON-RPC InvalidRequest-style HTTP 400. Session headers on that failed probe
are discarded; initialization obtains its own session. Recognized modern
errors, method/parameter errors, empty/text errors, 404/405, authentication,
TLS, redirects and network timeouts do not trigger this fallback. Legacy
HTTP+SSE remains unavailable. Hosts can select 2025-11-25 explicitly.

The older Streamable HTTP revision preserves a validated `Mcp-Session-Id`
after initialization, including notifications and optional termination.
Session 404 invalidates that client generation. Explicit close can send a
best-effort DELETE on the same endpoint, with a two-second cleanup bound;
405 is accepted. Owner destruction aborts pending cleanup immediately.
Modern requests have no session, GET stream, DELETE or resumption.

SSE supports LF/CRLF/CR, UTF-8 fragments, comments and multiline data. Empty
priming events and unknown event types are ignored. Partial EOF fails the
request. The decoder is private to Mcp: MCP's request-scoped notifications,
terminal settlement and EOF rules differ from A2A's task stream. Keeping it
separate avoids changing A2A behavior or coupling the optional modules. Its
URL policy follows the same restrictions as A2A without changing that module.

Modern HTTP cancellation aborts that response stream and sends no
cancellation POST. Older HTTP sends `notifications/cancelled` before aborting
local waiting. A peer can continue its work after cancellation; local
continuations still settle once and cannot accept a late result. Sequential,
non-rewindable POST uploads prevent Qt from replaying a dispatched body;
there is no retry, automatic reinitialization or stream resumption.
