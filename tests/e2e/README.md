# End-to-end tests

`conformance-quick` replays upstream's `conformance/e2e` scenarios through mounted
Qt Quick views with mouse and keyboard events.

`upstream-e2e` runs the `agent_functions` and `user_activation` scenarios over a real
standard input/output session. The agent process uses upstream's scenario files and
Python SDK, in both Direct JSON and Express format. It also covers an agent that goes
away while a call is pending and reconnects.

```sh
ctest --test-dir build -R 'conformance-quick|upstream-e2e' --output-on-failure
```

## A2A

`a2a-live` runs upstream's Python and TypeScript test agents over HTTP, each in
Direct JSON and Express format, against `A2aSession` and real Qt Quick views.
It covers the four v1.0 hub scenarios and the two function scenarios. The 0.9.1
copies are skipped.

You need a writable copy of the pinned upstream tree. Install its Python
workspace and build the TypeScript agent with the frozen lockfiles first. The
tests start the agents on free local ports and need no network.

```sh
cmake -S . -B build -DA2UI_WITH_A2A=ON -DA2UI_A2A_LIVE_TESTS=ON \
  -DA2UI_A2A_LIVE_SOURCE=/path/to/prepared/upstream \
  -DA2UI_A2A_LIVE_PYTHON=/path/to/prepared/venv/bin/python \
  -DA2UI_A2A_LIVE_NODE=/path/to/node
cmake --build build -j4
ctest --test-dir build -L a2a-live --output-on-failure
```

A small HTTP recorder sits between the session and the agent and keeps the
agent's origin. The test checks actions, errors, function calls and data model
snapshots against each scenario. It writes one JSON file per agent and format
to `a2a-results` in the build directory, with the requests, the agent's log and
timings, next to the agent's output.
