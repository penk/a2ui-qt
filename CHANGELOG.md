# Changelog

## Unreleased

- Keep button, chip and tab text readable when a style leaves the icon tint unset.

- Align chart axes, bars and markers, skip crowded tick labels, and use the same
  pie size in both backends.
- Reserve space for wrapped chart legends and stack the viewer panels in narrow
  windows.

- Add the viewer's `--graphs`, `--viewport` and `--palette` options; open the
  first example from `--examples` when no replay file is given.
- Fix missing pie slices, start pies at 12 o'clock, and leave space around plots.
- Show progress as the completed portion of the track and place circular labels
  below the ring.
- Keep rounded Card and media frames and fixed Image placeholder glyph metrics.
- Use active palette colors for native buttons, chips and tabs, and fix custom-style
  test startup on macOS.

- A `List` of cards could stay empty when the machine was busy. It now sizes
  itself from its rows directly.
- DateTimeInput accepts literal `min` and `max` bounds. Catalog validation now
  checks the `date`, `time`, `date-time` and `uri` formats.
- Add the optional Data catalog: charts, a sortable table, Grid, Stack,
  Progress and Stat, plus six example surfaces.
- Add an optional Qt Graphs backend for Data charts.
- Let surfaces inherit the host font and palette, with live updates for
  components and popups.
- Video and AudioPlayer playback through optional Qt Multimedia, enabled by
  the host and started by a user gesture.
- Bounded in-memory media loading through the engine network manager, URL
  checks on redirects, self-contained container validation and cancellation
  when the view is withdrawn.
- Play/pause, seeking, playback time, buffering and local error controls.
- Optional A2A 0.3 streaming session with discovery, task control and function calls.
- The viewer connects to A2A agents with `--a2a URL`.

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
