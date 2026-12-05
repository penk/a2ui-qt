# a2ui-viewer

A gallery for A2UI surfaces. It shows upstream's examples, steps through their
messages, and displays the data model, actions and errors.

Live sessions show each new surface as it arrives. A manual selection stays
active until the next surface is created. Replays keep the selected surface.

| Option | |
|---|---|
| `--replay FILE` | open an example, a message array or a single message |
| `--examples DIR` | use another directory and open its first example |
| `--graphs` | use Qt Graphs for Data charts; only available with `A2UI_WITH_GRAPHS=ON` |
| `--viewport NAME` | Full, Phone, Tablet or HMI preview width |
| `--palette FILE` | application and surface colors as a JSON object of Qt palette roles, such as `{"base":"#ffffff","text":"#202020"}` |
| `--list` | print the examples |
| `--step N` | process N messages, then pause |
| `--ws URL` | connect to an agent over WebSocket |
| `--a2a URL` | connect to an A2A 0.3 agent; requires `A2UI_WITH_A2A=ON` |
| `--mcp URL` | connect to a Streamable HTTP server; requires `A2UI_WITH_MCP=ON` |
| `--mcp-loopback` | allow anonymous `http://127.0.0.1` for MCP |
| `--mcp-legacy-sse` | use the legacy HTTP+SSE transport |
| `--mcp-stdio-config FILE` | start the trusted stdio process from a JSON file |
| `--mcp-tools FILE` | apply explicit tool grants to hydrated MCP surfaces |
| `--mcp-call TOOL`, `--mcp-call-args FILE` | start a read-only host call with optional JSON arguments |
| `--prompt TEXT` | initial A2A message, default `Hello` |
| `--a2a-offer-ui` | offer A2UI 1.0 to an agent whose card does not advertise it |
| `--a2a-loopback` | allow plain HTTP to this machine |
| `--stdio` | talk to an agent over standard input and output |
| `--dump-catalog` | print the sample custom catalog |
| `--screenshot FILE` | save a picture of the window and exit |
| `--dark`, `--light` | override the system appearance |
| `--size WxH` | window size, 1280x800 by default |

With `--screenshot` the exit code is 1 if there were errors or QML warnings.

Viewer binaries built with Qt Graphs fall under GPLv3 unless you use a commercial Qt license.

Remote images are disabled.

Below 1100 pixels wide, the panels stack in a scrollable column.

MCP reads HTTPS bearer credentials from `A2UI_MCP_BEARER_TOKEN`. See the
[MCP form sample](../../samples/mcp/README.md) for trusted configuration and
grants. Combining `--a2a` and MCP keeps separate processors; the session
selector switches their previews.
