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
