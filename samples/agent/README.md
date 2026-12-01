# Sample agent

A small Python agent for the gallery and the cockpit. It uses the Python agent SDK
from the `third_party/a2ui` checkout and needs Python 3.11 or above and
[uv](https://docs.astral.sh/uv/). Packages are installed below `build/`.

## Scripted

No model and no network needed:

```sh
samples/agent/run.sh --scripted
build/tools/a2ui-viewer/a2ui-viewer --ws ws://127.0.0.1:8765
```

Edit the destination and press "Prepare trip". For the cockpit:

```sh
build/samples/cockpit/a2ui-cockpit --ws ws://127.0.0.1:8765
```

The agent listens on 127.0.0.1. `--port 0` picks a free port. Connections from
browsers are refused unless you add `--allow-origin`.

## With a model

Any endpoint with an OpenAI-compatible chat API, for example the llama.cpp server:

```sh
samples/agent/run.sh --base-url http://127.0.0.1:8080/v1 --model local
```

If the endpoint needs a key, export `OPENAI_API_KEY`, or name another variable with
`--key-env`.

With the Codex CLI installed and logged in:

```sh
samples/agent/run.sh --codex --model MODEL
```

This sends the conversation, including the surface's data, to that service.

## Standard input and output

```sh
samples/agent/run.sh --scripted --stdio
```

The viewer has a `--stdio` option too. Connect them with two pipes.

The agent is a demo. It has no authentication or TLS.
