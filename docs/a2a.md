# A2A

`A2ui::A2a` connects a `MessageProcessor` to an agent over
[A2A](https://a2a-protocol.org) 0.3. Build with `-DA2UI_WITH_A2A=ON` and link
`A2ui::A2a`. It needs Qt Network.

## Viewer

```sh
./build/tools/a2ui-viewer/a2ui-viewer --a2a https://agent.example --prompt "Hello"
```

`--a2a` takes the agent card URL or the agent's origin. `--a2a-loopback`
allows plain HTTP to this machine. `A2UI_A2A_BEARER_TOKEN` sets a bearer token.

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
Use one processor per agent.

Text from the agent arrives in `textReceived()`. Show it as plain text.

## Messages and tasks

`open()` reads the agent card and starts a conversation. `sendText()` queues a
message and returns its ID, or an empty string if it can't be sent. Messages
go out one at a time. `turnFinished()` reports how each one ended.

If the agent asks a question, the state is `InputRequired` and
`replyToInput(taskId, text)` answers it. If it asks for authentication,
sending stops; close and open a new conversation with credentials.

User actions and function calls are sent on separate requests, so they can go
out while a reply is still streaming. Only the main reply changes the UI.

`sendText(text, false)` sends a message without offering UI. Once a
conversation has offered UI, the agent keeps getting data model updates.

If the agent sends UI that wasn't offered, the session ignores it and emits
`failure()` once for that turn, on the `Binding` layer. UI in a version other
than 1.0 is ignored too, with a `failure()` for each item. Neither ends the
turn, so text and valid UI in the same reply still arrive.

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

Errors carry a local reason and a numeric code, never text or data from the
agent.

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

Supported: A2A 0.3.0 JSON-RPC with `message/stream`, A2UI 1.0, text-only
agents, input-required, function calls both ways, cancellation.

A2UI messages are sent one per data part, like the upstream Python and
TypeScript SDKs. Single messages and lists are both accepted.

Not supported: A2A 1.x, `message/send`, REST, gRPC, files, push
notifications, signed or extended agent cards, restoring UI after a
reconnect. Artifacts and task history are ignored.
