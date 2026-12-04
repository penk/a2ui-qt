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
