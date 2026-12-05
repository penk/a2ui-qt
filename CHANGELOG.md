# Changelog

## Unreleased

- Regex safety checks reject ambiguous counted repeats before matching.
- Peer renderer-function calls cannot read data from host-owned surfaces.
- MCP validation limits and throwing completions return safe errors without
  interrupting request settlement or blocking queued calls.
- Incoming peer updates and deletes cannot modify host-owned surfaces;
  colliding creates leave the host surface intact.
- A2A selects non-streaming sends for agents without streaming support, follows
  working tasks with bounded polling, and applies task history/artifacts once.
- Hosts can configure MCP text and transform work limits; the viewer uses
  larger bounded allowances for directory listings.
- MCP automatic discovery accepts bounded older HTTP server errors before
  its single 2025-11-25 initialization. Tool calls are never replayed.
- MCP's native catalog adds `transformData` with bounded JMESPath 2015 evaluation.
- Hosts can opt in to the published MCP catalog ID; `McpApp` shows a fixed
  notice and plain text title. The viewer adds `--mcp-published-catalog` and
  an explicit `--mcp-version` choice for known servers.
- Expressions reject function and argument names that are not identifiers.
- `formatNumber` and `formatCurrency` give empty text, and `pluralize` the
  `other` form, when the bound value is missing or not a number, instead of
  treating it as zero.
- Core functions can return results later with `DeferredFunctionResult` and
  identify their calling surface with `InvocationOrigin`.
- `A2ui::Mcp`, an optional MCP client (`A2UI_WITH_MCP=ON`), connects over stdio
  and Streamable HTTP using MCP 2026-07-28 or 2025-11-25.
- UI actions can call MCP tools with host grants and display A2UI resources
  from MCP servers.
- MCP servers keep separate resource caches and pending reads; one server
  changing tools or disconnecting leaves other servers' UI work intact. Cache
  space divides equally between registered clients.
- MCP supports opt-in legacy HTTP+SSE with `HttpOptions::LegacySse` (2025-11-25 only).
- MCP tool calls use the call timeout while waiting quietly; matching progress
  keeps the idle deadline alive without extending the call deadline.
- The viewer connects to MCP servers with explicit tool grants, a read-only
  startup call and a separate session alongside A2A. A pinned stdio form sample
  demonstrates a button that writes a tool result into its data model.
- MCP accepts translatable draft-07 tool schemas; unsupported constructs disable
  the affected tool while Core retains its 2020-12 schema profile.

## 0.2.0

- `A2ui::A2a`, an optional A2A 0.3 and 1.0 JSON-RPC/SSE client. It picks the
  first compatible interface the agent card lists, streams replies, lets the app
  answer questions from the agent, cancels tasks and carries function calls both
  ways. The viewer connects with `--a2a URL`.
- The optional Data catalog: line, bar, pie and sparkline charts, a sortable
  table, Grid, Stack, Progress and Stat, with six example surfaces. Charts draw
  with Qt Quick Shapes, or with Qt Graphs when the app selects it.
- `Video` and `AudioPlayer` play through Qt Multimedia, if it was found at build
  time and the app turns playback on. Nothing downloads before the user presses
  Play.
- Media downloads into memory within size limits, and every redirect goes
  through the allowlist. Only self-contained files play. Hiding the view stops
  playback.
- Players have play/pause, seeking, the playback time, a buffering indicator
  and error text.
- Tested on a Raspberry Pi 5 with the official touch display, under Wayland and
  EGLFS. See [Raspberry Pi 5](docs/raspberry-pi.md).
- A `List` creates and binds only the rows its view asks for, so a long list
  mounts in about the time of one screenful.
- Validating a component update takes time in proportion to the update, not to
  the whole surface. Streaming a surface one component at a time no longer slows
  down quadratically.
- A spinning `Progress` ring no longer recomputes its shape on every frame.
- ChoicePicker options expose their labels to screen readers and wrap long text.
  Tabs wrap titles to two lines and show the full title in a tooltip on hover
  or keyboard focus.
- Unlabelled controls keep their own accessible names. Table headings expose
  the column title and sort direction.
- Surfaces follow the host's font and palette, including in popups, and update
  when they change.
- Rows wrap prose cards before the text becomes too narrow to read. Short
  text and rows with enough space keep their layout.
- DateTimeInput accepts literal `min` and `max` bounds. Catalog validation now
  checks the `date`, `time`, `date-time` and `uri` formats.
- Catalogs load when a property accepts more than one dynamic type (for
  example a string or a number) or describes an inline `@path` or `@call`.
  With `allowMissingRoot`, components without a root are no longer rejected as
  unreachable.
- A `List` of cards could stay empty when the machine was busy. It now sizes
  itself from its rows directly.
- Primary buttons, chosen chips and tabs keep readable text with any palette,
  including the macOS system palette.
- Viewer: `--graphs`, `--viewport` and `--palette` options, `--examples` opens
  the first example in the directory, and narrow windows stack the panels. Live
  sessions show each new surface as it arrives, and A2A actions appear in the
  Actions panel.

## 0.1.0

First release, as source.

- Core SDK for A2UI v1.0: messages, validation, data model, bindings, functions,
  checks, actions, and function calls in both directions.
- Renderer SDK for Qt Quick: `A2uiSurface`, the Basic Catalog, custom QML
  components, accessibility.
- JSON Lines and WebSocket transport.
- Gallery viewer, cockpit demo and sample agent.
- CMake package with shared and static builds.

Known limits are listed under "Status" in the README.
