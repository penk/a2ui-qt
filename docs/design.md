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
- **A2A** (`src/a2a`) connects one processor to one A2A agent over HTTP, using
  Qt Network. It is optional. It cleans up after an agent the same way
  Transport does, with its own HTTP and A2A framing.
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

`format` is only an annotation in plain schema validation. When Core validates
agent messages against a catalog, it checks `date`, `time`, `date-time` and
`uri`, like upstream's Python validator. Dates and times follow RFC 3339: times
need seconds and either `Z` or an offset, fractional seconds are allowed, and a
leap second has to fall at 23:59 UTC. A URI needs an ASCII scheme, a colon and
no whitespace. That is all Core checks; it isn't a full RFC 3986 parser.

## Markdown and images

`Text` passes agent Markdown through `SafeMarkdown` before Qt renders it, which
removes raw HTML and remote images. All other agent text is drawn as plain text.
Images go through a decoder with size limits and the host's URL allowlist.

## Media

Playback is optional and lives in the Basic Catalog. Only `A2ui::Basic` links
Qt Multimedia; Core, Contract and Transport don't. Without Qt Multimedia, or
until the app turns playback on, `Video` and `AudioPlayer` show a placeholder.

The Play button starts a download through the engine's network manager, with
the host's allowlist and size limits. A parser in the contract reads the
container first and refuses anything that refers to other files or that it
can't fully read. Only then does the player hand the bytes from memory to
`QMediaPlayer`, with a fixed format name and no URL.

Changing the source or the host settings, hiding the view, unmounting it or
destroying the engine stops the player and the download at once. A download
that finishes after that is thrown away. Playback errors stay in the
component as plain text.

## Accessibility

`@accessibility` is applied once, in the node view, to the item each component
registers as its accessibility target. Names are inferred from a button's text or
a field's label when the agent doesn't set them. If neither supplies a name,
the component keeps its own accessible name. An explicit empty label clears
the name. `live` uses `Accessible.announce()`.

## Icons

`Icon` uses a subset of Material Symbols. Names the catalog doesn't define show
a placeholder glyph.

## Host control

The library has no per-component permission callback. A host that has to remove
agent UI from a screen calls `A2uiSurface::setSurface(nullptr)`, and checks
actions in its own handlers. See [host control](host-control.md).

## Versions

Only A2UI v1.0 is supported. Messages for older versions are refused.
