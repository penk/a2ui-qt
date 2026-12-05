# Transport

`A2ui::Transport` connects a `MessageProcessor` to an agent over JSON Lines or a
WebSocket. The framing below, `a2ui-qt/1`, is specific to this project. A2UI
itself doesn't define one for these transports.

## Framing

Every frame is one JSON object in UTF-8. With JSON Lines, objects are separated by
a line feed. With WebSocket, each text message holds one object; a binary message
closes the connection. A line that isn't valid JSON is reported through
`diagnostic` and skipped.

The agent starts with a hello:

```json
{"binding":"a2ui-qt/1","type":"hello","metadata":{"a2uiAgentCapabilities":{"1.0":{"acceptsInlineCatalogs":true}}}}
```

The renderer answers with its capabilities:

```json
{"binding":"a2ui-qt/1","type":"hello","metadata":{"a2uiRendererCapabilities":{"1.0":{"supportedCatalogIds":["https://a2ui.org/specification/v1_0/catalogs/basic/catalog.json"],"inlineCatalogs":[]}}}}
```

Inline catalogs are only sent when the agent accepts them, and only for catalogs it
doesn't list itself. A missing or repeated hello closes the connection.

After that, both sides send messages:

```json
{"binding":"a2ui-qt/1","type":"message","message":{"version":"1.0","action":{}},"metadata":{"a2uiRendererDataModel":{"version":"1.0","surfaces":{}}}}
```

`message` is one unmodified A2UI message. Messages from the renderer carry the data
of the session's surfaces that were created with `sendDataModel: true`.

The agent sends `{"binding":"a2ui-qt/1","type":"turnEnd","metadata":{}}` when it
has finished a turn. `TransportSession` reports this with `turnEnded()`.

## Session

```cpp
a2ui::transport::JsonlTransport transport(&device, &device);
a2ui::transport::TransportSession session(processor, transport);
transport.start();
```

A session owns the surfaces that are created while it is attached and deletes them
when the connection is lost. Surfaces that existed before belong to the host: their
data, actions, calls and errors are not sent to the agent. The agent does get errors
for its own messages, whichever surface they name. Incoming agent messages cannot
modify, delete or replace host-owned surfaces. Calls targeting them receive
"Surface not found" before their arguments are evaluated.

A processor and a transport can each be used by one session at a time. The
constructor throws `A2uiStateError` if either is taken or if the processor already
has an outbound listener. Use `setOutboundListener({})` to release one.

`ready` becomes true after the handshake. `status` is text for display. `inbound`
and `outbound` let you observe traffic, for example for logging; don't feed
`inbound` back into the processor.

Closing a connection cancels pending function calls and drops messages queued
for that agent. The session doesn't reconnect or replay anything; a new
connection starts with a new handshake.

All signals arrive on the thread that owns the session. A slot may delete the
session but must not throw.

## Limits

The defaults are 4 MiB per frame and 8 MiB of queued data in each direction; pass
`Limits` to change them. A frame that is too large, a full queue or a failed send
closes the session. `send()` returning true means the frame was queued. There are no
acknowledgements.

## Standard input and output

`StdioDevice` wraps file descriptors for use with `JsonlTransport`. It uses
non-blocking I/O on the event loop and is available on Unix. Keep logs on standard
error.

## WebSocket

`WebSocketTransport` is built when Qt WebSockets is found. `open()` connects to a
`ws` or `wss` URL. `listen()` accepts one client on the loopback interface. Browser
origins have to be listed explicitly.

```cpp
a2ui::transport::WebSocketTransport transport;
a2ui::transport::TransportSession session(processor, transport);
transport.open(QUrl(QStringLiteral("ws://127.0.0.1:8765")));
```

The sample agent speaks both: see [samples/agent](../samples/agent/README.md).
