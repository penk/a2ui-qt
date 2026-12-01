# Design notes

## Layers

- **Core** (`src/core`) uses Qt Core only. It parses and validates messages,
  keeps the data model, evaluates bindings and functions, and resolves
  components into a tree of nodes. It runs without a GUI.
- **Quick** (`src/quick`) draws those nodes. It reads the node tree and never
  touches the data model, JSON pointers or expressions directly.
- **Contract** (`src/quick/contract`) is the part a component sees: `node.props`,
  `node.children`, `node.metadata`, `node.write()` and `node.invokeAction()`.
  A component written against it knows nothing about A2UI messages.
- **Transport** (`src/transport`) moves messages over a `QIODevice` or a
  WebSocket. It is optional.

`tests/check_layers.py` checks the include and import rules when CMake runs.
No Qt private API is used.

## Core and Qt

Core uses `QJsonValue` and friends for JSON. Only the node API and the surface
lifecycle signals are QObjects; the data model uses plain callbacks with RAII
subscriptions. This keeps a later port to C++ without Qt possible.

## Schema validation

A2UI catalogs use JSON Schema draft 2020-12, including `unevaluatedProperties`.
Core has its own validator for the part of the draft that A2UI needs. A catalog
that uses an unsupported keyword is refused when it is loaded. The validator is
tested with the official JSON Schema test suite.

## Markdown and images

`Text` passes agent Markdown through `SafeMarkdown` before Qt renders it, which
removes raw HTML and remote images. All other agent text is drawn as plain text.
Images go through a decoder with size limits and the host's URL allowlist.

## Accessibility

`@accessibility` is applied once, in the node view, to the item each component
registers as its accessibility target. Names are inferred from a button's text or
a field's label when the agent doesn't set them. `live` uses
`Accessible.announce()`.

## Icons

`Icon` uses a subset of Material Symbols. Names the catalog doesn't define show
a placeholder glyph.

## Host control

The library has no per-component permission callback. A host that has to remove
agent UI from a screen calls `A2uiSurface::setSurface(nullptr)`, and checks
actions in its own handlers. See [host control](host-control.md).

## Versions

Only A2UI v1.0 is supported. Messages for older versions are refused.
