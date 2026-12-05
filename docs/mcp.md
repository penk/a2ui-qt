<!-- SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io> -->
<!-- SPDX-License-Identifier: Apache-2.0 -->

# MCP

`A2ui::Mcp` connects to MCP servers over stdio or Streamable HTTP, using
MCP 2026-07-28 or 2025-11-25. Applications can call tools directly or let
A2UI buttons call host-approved tools and display A2UI resources.

Build with `-DA2UI_WITH_MCP=ON`; the default is OFF. It needs Qt Core and
Network and runs with a `QCoreApplication`.

```cmake
find_package(A2ui REQUIRED COMPONENTS Core Mcp)
target_link_libraries(app PRIVATE A2ui::Core A2ui::Mcp)
```

## Stdio

Choose the executable and arguments in host code. Replace these paths with
your server's; QProcess passes arguments directly, without a shell.

```cpp
#include <mcp/mcpclient.h>
#include <mcp/stdiotransport.h>
#include <QCoreApplication>
#include <QDebug>
using namespace a2ui::mcp;

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    StdioOptions server;
    server.program = QStringLiteral("/usr/bin/python3");
    server.arguments = {QStringLiteral("/opt/myapp/server.py")};
    server.workingDirectory = QStringLiteral("/opt/myapp");
    server.inheritEnvironment = {QStringLiteral("PATH")};
    McpClient client(std::make_unique<StdioTransport>(server));
    QObject::connect(&client, &McpClient::stateChanged, &client,
        [&](McpClient::State state) {
            if (state == McpClient::Ready)
                qInfo() << client.tools().size() << "tools";
        });
    client.open();
    return app.exec();
}
```

Only named environment variables and explicit `server.environment` entries
reach the child. Keep the event loop running during asynchronous shutdown.

## Streamable HTTP

Use HTTPS for bearer authentication. Set `MCP_TOKEN` in the host environment.

```cpp
#include <mcp/httptransport.h>
#include <mcp/mcpclient.h>
#include <QCoreApplication>
using namespace a2ui::mcp;

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    HttpOptions server;
    server.endpoint = QUrl(QStringLiteral("https://mcp.example/mcp"));
    server.bearerToken = [](const QUrl &) { return qgetenv("MCP_TOKEN"); };
    McpClient client(std::make_unique<HttpTransport>(server));
    client.open();
    return app.exec();
}
```

For local servers, set an `http://127.0.0.1` endpoint and
`allowLoopbackHttp = true`, and leave `bearerToken` unset.

With automatic discovery, an HTTP 400 response to `server/discover` permits
one 2025-11-25 initialization when its bounded JSON-RPC error uses the probe
ID or null and is not a recognized modern error (-32020 through -32022).
Authentication failures, redirects, TLS/network failures, timeouts, 404/405,
and empty or non-JSON responses never trigger this fallback. Tool and resource
requests are never replayed.

HTTP replies can use JSON or SSE. Redirects and URL credentials are refused;
cookies and credential reuse are off.
Connect `errorOccurred(Error)` to report failures.

## Legacy HTTP+SSE

Set `HttpOptions::mode` to `HttpOptions::LegacySse` and `endpoint` to the
server's SSE URL. This opt-in mode uses MCP 2025-11-25 only.

The initial GET can carry the host-supplied bearer token. Its endpoint event
must stay on the same origin and inside the GET URL's directory. Only that
server-supplied endpoint may contain a bounded query; it is checked before
any POST or credential lookup for the POST. Replies arrive on the GET
stream; POST acceptance does not complete a call. A quiet stream has no idle
timeout. The client never reconnects or replays automatically.

## A button that calls a tool

Call this helper once when the client is Ready, with a processor containing
the Basic Catalog. Keep its returned binding until the UI closes. Show the
`mcp-button` surface with `A2uiSurface`, as in [examples/hello](../examples/hello),
and link `A2ui::Quick` as well.

```cpp
#include <mcp/mcpuibinding.h>
using namespace a2ui;
using namespace a2ui::mcp;

std::unique_ptr<McpUiBinding> addMcpButton(MessageProcessor &processor,
                                        McpClient &client)
{
    auto binding = std::make_unique<McpUiBinding>(processor);
    processor.addCatalog(binding->createCatalog());
    binding->addClient(QStringLiteral("local"), client);
    processor.processBytes(R"([
      {"version":"1.0","createSurface":{
        "surfaceId":"mcp-button",
        "catalogId":"https://a2ui.org/specification/v1_0/catalogs/basic/catalog.json",
        "components":[
          {"id":"root","component":"Button","child":"label",
           "action":{"functionCall":{"@call":"callMcpTool",
             "catalogId":"https://github.com/penk/a2ui-qt/catalogs/mcp/native/v1/catalog.json",
             "args":{"name":"echo","arguments":{"value":"hello"},
                     "targetDataPath":"/answer"}}}},
          {"id":"label","component":"Text","text":"Call echo"}]}}
    ])");
    ToolGrant grant;
    grant.clientId = QStringLiteral("local");
    grant.toolName = QStringLiteral("echo");
    grant.surface = processor.model().surface(u"mcp-button");
    grant.arguments = [](const QJsonObject &args) {
        return args == QJsonObject{{QStringLiteral("value"), QStringLiteral("hello")}};
    };
    grant.allowTargetWrite = true;
    binding->setGrants({grant});
    return binding;
}
```

The native button supplies activation. `/answer` receives a result object;
its `text` member contains joined text output, alongside `structuredContent`
when supplied. Keep the processor and client alive longer than the binding,
on the same thread. Use a separate processor for an outer A2A connection.

Tool schemas may declare draft-07 or 2020-12; Mcp translates supported draft-07 constructs exactly before compilation and disables tools whose schemas it cannot preserve.

Quiet calls wait up to `Limits::callTimeoutMs`. The idle limit applies to a
partial response frame or a gap after matching progress; progress never
extends the call deadline. `HttpOptions::headerTimeoutMs` covers opening and
control traffic; tool and resource calls use the call deadline while waiting
for headers too.

For direct host calls, use `callTool()` or `readResource()` after Ready.
Keep the returned `RequestHandle` until completion; dropping it cancels waiting.
`decodeResources()` validates and decodes a raw resource reply.

## Tool grants

Access starts denied. A grant names a client, tool and actual surface object,
and requires an argument predicate. The default `ActivatedAction` mode
requires an action under a user gesture. Explicit `ReadOnlyBackground`
grants allow bindings; tool annotations alone grant nothing.

`setGrants()` replaces the list, retaining matching grants and cancelling
calls whose grant changed or disappeared. Queued calls check the current
predicate before dispatch. Deleting or replacing the caller surface cancels
pending work; late results cannot write into its replacement.

## A2UI resources

Set `allowHydration` and approve exact `resourceUris` or `resourcePrefixes`
for `a2ui://` resources with MIME type `application/a2ui+json`. The binding
reads them through MCP and applies A2UI 1.0 to its processor. It caches
templates within limits; `invalidateTemplates()` clears the cache.
Closing the binding removes its owned surfaces.

HTML MCP Apps show the fixed notice: “This tool provides a web app that this
client cannot display”. HTML never runs.

## Native functions

`McpUiBinding::catalogId()` returns
`https://github.com/penk/a2ui-qt/catalogs/mcp/native/v1/catalog.json`.
This profile has five renderer functions:

| Function | Arguments and behavior |
| --- | --- |
| `callMcpTool` | `name`, optional `arguments` and `targetDataPath`; calls a granted tool. |
| `transformData` | `jmespath`, `data`; pure standard JMESPath 2015, with [evaluation limits](mcp-jmespath.md). |
| `updateDataModel` | `updates`, an object mapping paths to values; action-only. |
| `split` | `value`, `separator`; pure literal splitting. |
| `regexCapture` | `value`, `pattern`; pure capture groups, or null without a match. |

Text functions keep a 1 MiB JSON input/output cap. Set these host limits in
`BindingOptions` before constructing the binding:

| Option | Default | Maximum |
| --- | ---: | ---: |
| `maxTextItems` (input and result arrays) | 256 | 16,384 |
| `maxTextSubjectPoints` (aggregate Unicode code points) | 4,096 | 1,048,576 |
| `textTimeoutMs` (checked between/after matches) | 50 | 1,000 |
| `maxTransformSteps` (JMESPath work) | 1,000,000 | 4,000,000 |

All must be positive. The viewer uses 4,096 items, 262,144 subject code points,
500 ms and 4,000,000 transform steps, including its outer published profile.
Regex patterns remain capped at 256 code points and 16,384 expansion units;
the engine limits stay at 10,000 match steps, depth 10,000 and 4 MiB heap,
with JIT disabled. Text outputs are charged before appending. Other JMESPath
size, depth and allocation limits remain fixed.

## Published catalog opt-in

`createPublishedCatalog()` provides all five functions and the `McpApp` wire
schema under `https://a2ui.org/specification/v1_0/catalogs/mcp/catalog.json`.
Register it before creating surfaces. A Quick host can register the bundled notice:

```cpp
auto published = binding.createPublishedCatalog();
processor.addCatalog(published);
a2ui::quick::ImplementationRegistry::forEngine(&engine).registerComponent(
    published.api().id(),
    {published.api().components().value(QStringLiteral("McpApp")),
     a2ui::quick::mcpAppNoticeUrl(), {}});
```

Find the optional `McpQuick` package component and link `A2ui::McpQuick` as well
as `A2ui::Quick` and `A2ui::Mcp`. Include
`<quick/registry/implementationregistry.h>` and
`<quick/registry/mcpappnotice.h>` for the Quick registration.
The view reads `node.props.title` as plain text and shows the fixed unsupported
notice. It has no HTML runtime or bridge. Native remains the default profile.

## Limits and unsupported features

Set `Limits` and transport options before opening; `BindingOptions` controls
UI work. Oversized input fails. Requests time out and never retry after
sending; stdio children never restart automatically.

OAuth, tasks, sampling and elicitation are unavailable. HTML MCP Apps show
the fixed unsupported notice; HTML never runs.
Cancellation stops local waiting and rejects late
results; it does not undo remote effects.

## Viewer

Build with `-DA2UI_WITH_MCP=ON`. Connect to a Streamable HTTP server with:

```sh
./build/tools/a2ui-viewer/a2ui-viewer --mcp https://mcp.example/mcp --mcp-tools grants.json
```

Set `A2UI_MCP_BEARER_TOKEN` for HTTPS authentication; A2A uses its own token.
For an anonymous local server, use `--mcp http://127.0.0.1:8000/mcp
--mcp-loopback`. Add `--mcp-legacy-sse` for a legacy server's SSE URL.

For stdio, `--mcp-stdio-config FILE` reads a trusted process configuration.
The [greeting form sample](../samples/mcp/README.md) includes one, a pinned
server and a grants file:

```sh
./build/tools/a2ui-viewer/a2ui-viewer --mcp-stdio-config samples/mcp/stdio.json --mcp-tools samples/mcp/grants.json --mcp-call show_form
```

No tools are granted by default. `--mcp-tools FILE` supplies grants for each
hydrated surface; the sample documents the file format. `--mcp-call TOOL`
requires a `readOnlyBackground` grant and starts a host bootstrap, without
user activation. `--mcp-call-args FILE` reads its arguments as a literal JSON
object. The viewer validates these files before starting a process or request.

Use **Cancel calls** or **Close MCP** below the preview. Plain text results
appear in the log. With `--a2a` and MCP together, the **Agent / MCP** selector
switches between separate sessions and processors. Replay and other live
transports cannot share that invocation.

Add `--mcp-published-catalog` to opt in to the published profile. With A2A,
the outer processor gets its own default-deny binding. MCP sidecar grants
apply only to the sidecar's hydrated surfaces.
`--mcp-version` accepts `auto` (the default), `2025-11-25` or `2026-07-28`.
Use an explicit version for a known server that refuses automatic discovery.

## Testing against real servers

Prepare the pinned Python and TypeScript SDK peers with
[`tests/mcp/agents/prepare.py`](../tests/mcp/agents/README.md), pass its printed
CMake settings with `-DA2UI_WITH_MCP=ON`, then build and run
`ctest --test-dir build -L mcp-live --output-on-failure`. The opt-in tests check
both protocol revisions, native A2UI resources, granted actions and cancellation.
Preparation with `--with-kanban` also builds the unchanged scripted Kanban
sample. The live label includes the confined filesystem payload and viewer
sidecar evaluations when the viewer and A2A are built.
