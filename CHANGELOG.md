# Changelog

## Unreleased

- A `List` of cards could stay empty when the machine was busy. It now sizes
  itself from its rows directly.
- DateTimeInput accepts literal `min` and `max` bounds. Catalog validation now
  checks the `date`, `time`, `date-time` and `uri` formats.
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
