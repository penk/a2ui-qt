# A2A

`A2ui::A2a` connects a `MessageProcessor` to an agent over
[A2A](https://a2a-protocol.org) 0.3 or 1.0 JSON-RPC, with optional SSE streaming. Build with `-DA2UI_WITH_A2A=ON` and link
`A2ui::A2a`. It needs Qt Network.

## Viewer

```sh
./build/tools/a2ui-viewer/a2ui-viewer --a2a https://agent.example --prompt "Hello"
```

`--a2a` takes the agent card URL or the agent's origin. `--a2a-loopback`
allows plain HTTP to this machine. `A2UI_A2A_BEARER_TOKEN` sets a bearer token.
The viewer allows 4 MiB JSON task snapshots, matching its stream-event limit;
the SDK default for JSON replies remains 1 MiB.

Agents don't have to list the A2UI extension in their card, and upstream's
restaurant finder doesn't. The session only offers UI to agents that do,
unless you set `Options::offerUnadvertisedA2ui`, or pass `--a2a-offer-ui` to
the viewer. Use it for agents you trust. It offers A2UI 1.0 only and sends no
inline catalogs the card hasn't asked for.

## Usage

```cpp
#include <a2a/a2asession.h>
#include <core/processing/messageprocessor.h>
#include <quick/registry/a2uibasiccatalog.h>

using namespace a2ui;

QQmlApplicationEngine engine;
MessageProcessor processor({quick::A2uiBasicCatalog::createCatalog(&engine)});
a2a::Options options;
options.cardUrl = QUrl(QStringLiteral("https://agent.example/.well-known/agent-card.json"));
a2a::A2aSession session(processor, options);

QObject::connect(&session, &a2a::A2aSession::stateChanged, &session, [&, sent = false]() mutable {
    if (!sent && session.state() == a2a::A2aSession::Ready) {
        sent = true;
        session.sendText(QStringLiteral("Show a sign-up form"));
    }
});
session.open();
```

Show the surfaces with `A2uiSurface` as in [examples/hello](../examples/hello).
The processor must be empty, live on the same thread and outlive the session.
Use one processor per agent. A processor with pre-existing surfaces is refused;
incoming messages also pass the shared peer surface-ownership check.

Text from the agent arrives in `textReceived()`. Show it as plain text.

## Messages and tasks

`open()` reads the public agent card without credentials, advertising
`A2A-Version: 1.0`. Only an explicit version-not-supported error permits one
card refetch with `0.3`. Authentication, TLS and malformed-card failures don't
trigger a downgrade.

The session selects the first compatible JSON-RPC interface in the card's
`supportedInterfaces` order. It accepts protocol versions `1.0` / `1.0.1` and
`0.3` / `0.3.0`, including legacy 0.3 cards with `url` and
`additionalInterfaces`. The card's agent software `version` doesn't select the
protocol. Every candidate must meet the endpoint and security rules below.
The selected version, endpoint and optional 1.0 tenant stay fixed until the
conversation closes. There is no version override or automatic send retry.

With `Options::messageMode = Options::Automatic` (the default), a card with
`capabilities.streaming: true` selects `message/stream` on 0.3 or
`SendStreamingMessage` on 1.0. False or omitted selects `message/send` or
`SendMessage`. Hosts can force `Options::Streaming` or `Options::NonStreaming`.
The selection also applies to actions and function responses, until close.

`sendText()` queues a
message and returns its ID, or an empty string if it can't be sent. Messages
go out one at a time. `turnFinished()` reports how each one ended.

If the agent asks a question, the state is `InputRequired` and
`replyToInput(taskId, text)` answers it. If it asks for authentication,
sending stops; close and open a new conversation with credentials.

User actions and function calls are sent on separate requests, so they can go
out while a reply is still streaming. Only the main reply changes the UI. The public `Streaming` state also means
a non-streaming send or its task polling is in progress.

`sendText(text, false)` sends a message without offering UI. Once a
conversation has offered UI, the agent keeps getting data model updates.

If the agent sends UI that wasn't offered, the session ignores it and emits
`failure()` once for that turn, on the `Binding` layer. UI in a version other
than 1.0 is ignored too, with a `failure()` for each item. Neither ends the
turn, so text and valid UI in the same reply still arrive.

`taskStatus(taskId, wireState)` reports the selected protocol's state name:
for example, `working` on 0.3 and `TASK_STATE_WORKING` on 1.0. The public session
states and turn outcomes are the same on both versions. Terminal task states
end a turn. A clean EOF at input-required produces `NeedsInput`, including
0.3 compatibility adapters that send `final:false`; streaming EOF while submitted or
working interrupts the turn. On 1.0, auth-required ends the turn even if the
agent keeps its stream open. Authentication still requires close/reopen.

A non-streaming Message completes the turn. Task snapshots apply history,
artifacts, then the status message through the same part validation as streams.
Message and artifact IDs have separate identity records: repeated prefixes are
ignored, appended parts are processed once, and changing a prior part fails the
conversation. User echoes are ignored. Input-required and auth-required return
to the same session states as streaming.

Submitted or working tasks are read with `tasks/get` / `GetTask`, after 250 ms,
then 500 ms, 1 s and at most 2 s between polls. The original total deadline
continues across polls, with at most 128 polls and the same aggregate exchange
byte limit. Polls use the original endpoint, credentials and security policy.
A send is never retried. Non-streaming sends request a non-blocking task so
renderer function responses can arrive while a task is working. Quiet sends
wait for the total deadline; their idle limit applies after response bytes start.
Header deadlines still cover discovery, polling and control traffic.

`cancelTask()` asks the agent to cancel. `close()` ends the conversation
locally, revokes pending function calls and removes the agent's surfaces.

Nothing is resent. When a reply is cut off the state is `Interrupted`,
pending calls are revoked and the surfaces removed. `observeInterruptedTask()`
asks for the task status without changing the UI. To get the UI back, open a
new conversation.

Signal handlers may close or delete the session. They must not throw.

## Security

The card and the endpoint it names must have the same scheme, host and port.
Redirects, credentials in URLs, query strings and fragments are refused. URLs
in agent content are never used as endpoints.

HTTPS is required, with the usual certificate checks. `allowLoopbackHttp`
allows plain HTTP to loopback addresses and `localhost` (always 127.0.0.1),
without credentials.

`Options::bearerToken` returns a token for an origin. It is sent over HTTPS to
the endpoint only, not when reading the card. `Options::httpProxy` sets a
proxy; otherwise Qt's application proxy is used. Cookies, caching and
credential reuse are off.

The client supports anonymous and bearer authentication. Alternatives are OR;
schemes within an alternative are AND. An anonymous alternative needs no
credential; otherwise the session only supports bearer requirements with no
scopes. OAuth, API keys and mTLS requirements aren't supported. The card's
security schema is independent of the selected interface version, including
hybrid cards. Malformed declarations and conflicting schemas fail discovery.

RPCs carry the selected `A2A-Version`. On 1.0, the session uses
`A2A-Extensions` and includes the selected interface's tenant in every request.
A supported required extension stays active on text-only and control requests,
but only renderer capability metadata offers UI for a turn. On 0.3, the
extension header is `X-A2A-Extensions`.

Errors carry a local reason and a numeric code, never text or data from the
agent. Version and method errors never cause a side-effecting request to be
resent.

## Limits

Set in `Options` before constructing the session. Anything over a limit is
refused, not truncated.

| Limit | Default |
|---|---|
| Agent card | 256 KiB |
| JSON reply | 1 MiB |
| Stream line or event | 4 MiB |
| Request and reply together | 16 MiB |
| Outgoing request | 4 MiB |
| Pending data | 8 MiB, 64 items |
| Remembered IDs | 4,096, 8 MiB |
| Headers | 10 s |
| Idle during a reply | 30 s |
| Whole request | 120 s |

The session remembers message and task IDs to stop replays. When that list is
full the conversation ends.

Fixed: 1,000 items per list, 256 bytes per ID, depth 50 and 200,000 values per
data part.

## Compatibility

Supported: A2A 0.3 JSON-RPC with `message/send`, `message/stream`, `tasks/get` and
`tasks/cancel`, and A2A 1.0 JSON-RPC with `SendMessage`, `SendStreamingMessage`, `GetTask` and
`CancelTask`. Both support A2UI 1.0, text-only agents, input-required and
function calls in both directions. Cancellation requests don't guarantee that
the task will cancel.

A2UI messages are sent one per data part, like the upstream Python and
TypeScript SDKs. Single messages and lists are both accepted, in order.
This preserves helper compatibility even though the extension specification
calls for arrays. On 1.0, outgoing data parts carry both `mediaType` and
`metadata.mimeType`; incoming parts may use either. Conflicting MIME values
cause a protocol failure. A2A 1.0 permits arbitrary JSON data, including null;
A2UI payloads still have to contain an envelope object or a list of envelopes.
Both SDKs' numeric representations can round integers beyond 2^53 before
sending them. The client can't recover precision that an SDK has already lost.

Not supported: REST, gRPC, files,
push notifications, signed or extended agent cards, automatic resubscription,
or restoring UI after a reconnect. REST/gRPC-only cards fail discovery.
Streaming artifact events and initial stream-task history remain ignored.
Non-streaming task snapshots support history and artifacts as described above.

Interop tests use a2a-sdk 1.4.0 and @a2a-js/sdk 1.3.0 executors on their native
1.0 and 0.3 compatibility routes. The Python executor also uses the public
A2UI helper 0.5.0 API. The unchanged upstream 0.3 agents remain in the live test
matrix. These executors don't establish that upstream's unmodified Python e2e
sample works with SDK 1.4.0; that sample still uses removed imports.
Test setup and dependency pins are in [tests/a2a/agents](../tests/a2a/agents)
and [dependencies](dependencies.md).
