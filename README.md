# Unofficial Qt port of the [A2UI](https://a2ui.org) SDKs

[![License: Apache-2.0](https://img.shields.io/badge/license-Apache--2.0-blue.svg)](LICENSE)
[![A2UI v1.0](https://img.shields.io/badge/A2UI-v1.0-6f42c1.svg)](https://a2ui.org/specification/v1.0-a2ui/)
[![Qt 6.8+](https://img.shields.io/badge/Qt-6.8%2B-41cd52.svg?logo=qt&logoColor=white)](https://www.qt.io)
[![C++20](https://img.shields.io/badge/C%2B%2B-20-00599c.svg?logo=cplusplus&logoColor=white)](https://en.cppreference.com/w/cpp/20)
![Platforms: macOS and Linux](https://img.shields.io/badge/platforms-macOS%20%7C%20Linux-lightgrey.svg)
![Status: work in progress](https://img.shields.io/badge/status-work%20in%20progress-orange.svg)

A2UI is a JSON protocol for agents that want to show UI. The agent sends a list
of components and some data, and the app draws them with its own widgets.
a2ui-qt does that with Qt Quick.

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/images/hero-dark.png">
  <img alt="A2UI example surfaces drawn with Qt Quick" src="docs/images/hero-light.png">
</picture>

<sub>Some of the [A2UI examples](https://github.com/a2ui-project/a2ui/tree/main/catalogs/basic/v1/examples) in a Qt Quick window.</sub>

## Libraries

A2UI has three kinds of [SDK](https://a2ui.org/concepts/sdks/): core, renderer and agent. This repository has the first two.

| Library | SDK | Contents | Depends on |
|---|---|---|---|
| `A2ui::Core` | Core | Message parsing and validation, data model, bindings, functions, RPC | Qt Core |
| `A2ui::Quick` | Renderer | `A2uiSurface`, the [Basic Catalog](https://a2ui.org/specification/v1.0-basic-catalog-implementation-guide/) components, support for custom QML components | Qt Quick, Qt Multimedia (optional) |
| `A2ui::A2a` | | [A2A 0.3 / 1.0 client](docs/a2a.md), optional (`A2UI_WITH_A2A=ON`) | Qt Core, Qt Network |
| `A2ui::Mcp` | | [MCP client](docs/mcp.md), optional (`A2UI_WITH_MCP=ON`) | Qt Core, Qt Network |
| `A2ui::McpQuick` | Renderer | Fixed notice for published MCP apps, optional (`A2UI_WITH_MCP=ON`) | `A2ui::Contract`, Qt Quick Controls |
| `A2ui::Data` | Renderer | Charts, virtualized table, layouts and status displays (optional) | `A2ui::Quick`, Qt Quick Shapes |
| `A2ui::DataGraphs` | Renderer | Optional Qt Graphs drawing backend | `A2ui::Data`, Qt Graphs (GPLv3 or commercial) |
| `A2ui::Transport` | | JSON Lines and WebSocket connection to an agent (optional) | Qt Core, Qt WebSockets |

For the agent side, use the upstream [Agent SDKs](https://a2ui.org/concepts/sdks/#agent-sdk) (Python, TypeScript, Dart).

## Building

Requires Qt 6.8 or above, CMake 3.24 or above, Ninja and a C++20 compiler.

```sh
git clone --recurse-submodules https://github.com/penk/a2ui-qt.git
cd a2ui-qt
qt-cmake -B build -G Ninja -DA2UI_BUILD_TESTS=OFF
cmake --build build
```

`qt-cmake` is in the `bin` directory of your Qt installation.

## Examples

`a2ui-viewer` is a gallery of the upstream examples. You can step through the
messages, edit fields and see the data model update.

```sh
./build/tools/a2ui-viewer/a2ui-viewer
```

![Gallery](docs/images/gallery.png)

`a2ui-cockpit` is a small car dashboard. It mixes Basic Catalog components with
custom ones and removes the agent's UI while driving.

```sh
./build/samples/cockpit/a2ui-cockpit
```

![Cockpit](docs/images/cockpit.png)

Both can connect to the Python agent in [samples/agent](samples/agent/README.md).
It has a scripted mode that doesn't need a model or an API key.

## A2A

The upstream sample agents are served over [A2A](https://a2a-protocol.org).
Build with `-DA2UI_WITH_A2A=ON` to connect to them. This runs the viewer
against upstream's
[restaurant finder](https://github.com/a2ui-project/a2ui/tree/main/samples/agent/node/restaurant_finder),
which also has a stub mode that needs no API key:

```sh
./build/tools/a2ui-viewer/a2ui-viewer --a2a http://localhost:10002 --a2a-loopback --a2a-offer-ui
```

![Restaurant finder over A2A](docs/images/a2a-restaurants.png)

See [A2A](docs/a2a.md) for the API.

The [MCP greeting form](samples/mcp/README.md) runs a pinned stdio server in
the viewer and calls a granted tool from a native button. Build with
`-DA2UI_WITH_MCP=ON` to try it.

## Charts and tables

The optional [Data catalog](docs/data-components.md) adds charts, a sortable
table, layouts and status displays. It is built by default; link `A2ui::Data`
and register `A2uiDataCatalog`. Like the Basic Catalog, it follows the host's
[palette, font and Controls style](docs/theming.md).

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/images/charts-dark.png">
  <img alt="Line, bar and donut charts and status displays drawn with Qt Quick" src="docs/images/charts-light.png">
</picture>

Charts draw with Qt Quick Shapes. With `A2UI_WITH_GRAPHS=ON` they can use Qt
Graphs instead; binaries using it fall under GPLv3 unless you have a commercial
Qt license.

## Usage

```cmake
find_package(A2ui REQUIRED COMPONENTS Quick)

qt_add_executable(hello main.cpp)
qt_add_qml_module(hello URI HelloModule
    IMPORT_PATH "${A2UI_QML_DIR}" QML_FILES Main.qml)
target_link_libraries(hello PRIVATE A2ui::Quick)
```

```cpp
#include <core/processing/messageprocessor.h>
#include <quick/registry/a2uibasiccatalog.h>

#include <QGuiApplication>
#include <QQmlApplicationEngine>

using namespace a2ui;

int main(int argc, char *argv[])
{
    QGuiApplication app(argc, argv);
    QQmlApplicationEngine engine;

    MessageProcessor processor({quick::A2uiBasicCatalog::createCatalog(&engine)});
    processor.setOutboundListener([](const QJsonObject &message) {
        qInfo() << message; // send this back to your agent
    });

    // Normally these bytes come from your agent.
    processor.processBytes(R"([
      {"version": "1.0", "createSurface": {
        "surfaceId": "hello",
        "catalogId": "https://a2ui.org/specification/v1_0/catalogs/basic/catalog.json",
        "components": [
          {"id": "root", "component": "Column", "children": ["title", "button"]},
          {"id": "title", "component": "Text", "text": "## Hello from an agent"},
          {"id": "button", "component": "Button", "child": "label",
           "action": {"event": {"name": "hello"}}},
          {"id": "label", "component": "Text", "text": "Say hello back"}]}}
    ])");

    engine.setInitialProperties({{"surface", QVariant::fromValue(processor.model().surface(u"hello"))}});
    engine.loadFromModule("HelloModule", "Main");
    if (engine.rootObjects().isEmpty())
        return 1;
    return app.exec();
}
```

```qml
import QtQuick
import A2UI

Window {
    id: window
    required property var surface
    width: 360; height: 200; visible: true

    A2uiSurface {
        anchors.fill: parent
        anchors.margins: 20
        surface: window.surface
    }
}
```

Pressing the button calls the outbound listener with an A2UI `action` message.

The complete project is in [examples/hello](examples/hello).

## Custom components

An adapter maps the properties of a QML control to the ones the agent uses:

```qml
import A2UI.Contract

ClimateSetpoint {
    required property Node node
    value: node.props.setpoint ?? 21.5
    onValueEdited: value => node.write("setpoint", value)
    onConfirmed: node.invokeAction("confirm")
}
```

Register it together with a JSON Schema and it becomes part of the catalog the
agent sees. See [custom catalogs](docs/custom-catalogs.md) and
[samples/catalog](samples/catalog).

## Security

Agents can only use registered components and functions, and a2ui-qt validates
their messages before drawing anything. Remote images, audio, video and opening
links are off by default. Your code decides what a button does, so check it
there. See [host control](docs/host-control.md).

## Conformance

The upstream [conformance suites](https://github.com/a2ui-project/a2ui/tree/main/conformance)
run unmodified. Of the A2UI v1.0 cases we run, the core passes 650 of 659 and the
renderer all 40. [known_failures.json](tests/conformance/known_failures.json)
explains the nine failures. Catalog export and the scaling suites are not run.

## Status

This is a work in progress and the API can still change. Only A2UI v1.0 is
supported.

| | |
|:---:|---|
| ✅ | Messages, validation, data binding, templates and functions |
| ✅ | Function calls in both directions |
| ✅ | All 18 Basic Catalog components (`Video` and `AudioPlayer` play when built with Qt Multimedia and enabled by the app) |
| ✅ | Charts and tables with Qt Quick Shapes |
| ✅ | Your own QML components |
| ✅ | Accessibility |
| ✅ | JSON Lines and WebSocket |
| ✅ | [A2A](https://a2a-protocol.org) 0.3 / 1.0 client, optional |
| ✅ | [MCP](docs/mcp.md) client: tools, A2UI resources and the MCP catalog functions over stdio, Streamable HTTP and legacy SSE, optional |
| ✅ | CMake package, shared and static builds |
| ✅ | API reference |
| ✅ | macOS (Qt 6.11) and Linux on arm64 and x86-64 (Qt 6.8) |
| ✅ | [Raspberry Pi 5](docs/raspberry-pi.md) with the official touch display, under Wayland and EGLFS (Qt 6.8) |
| 🚧 | Optional Qt Graphs backend ([Qt 6.8.2 leaks under sanitizers](docs/dependencies.md#qt-graphs)) |
| ⬜ | Action context entries evaluated in the order the agent wrote them |
| ⬜ | Catalog export |
| ⬜ | Windows |
| ⬜ | AG-UI, Qt Widgets |

✅ works · 🚧 being worked on · ⬜ not yet

## Documentation

- [API reference](docs/api.md)
- [Data components](docs/data-components.md)
- [Host appearance](docs/theming.md)
- [Dependencies](docs/dependencies.md)
- [Packaging and static builds](docs/packaging.md)
- [Raspberry Pi 5](docs/raspberry-pi.md)
- [Custom catalogs](docs/custom-catalogs.md)
- [Host control](docs/host-control.md)
- [Function calls](docs/rpc.md)
- [Transport](docs/transport.md)
- [A2A](docs/a2a.md)
- [MCP](docs/mcp.md)
- [Conformance tests](docs/conformance.md)
- [Design notes](docs/design.md)
- [Contributing](CONTRIBUTING.md)

A2UI itself: [website](https://a2ui.org),
[v1.0 specification](https://a2ui.org/specification/v1.0-a2ui/),
[repository](https://github.com/a2ui-project/a2ui),
[Composer](https://a2ui-project.github.io/composer/).

## License

[Apache-2.0](LICENSE). Third-party material is listed in [NOTICE](NOTICE).
