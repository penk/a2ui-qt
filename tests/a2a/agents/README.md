# A2A SDK test peers

These deterministic executors use a2a-sdk 1.4.0 and @a2a-js/sdk 1.3.0.
Their native route speaks A2A 1.0. With `--wire 0.3`, they enable the SDK's
compatibility adapter and advertise only 0.3. `--non-streaming` advertises
`streaming:false` and exercises `SendMessage` / `message/send` with task polling.
Python uses public A2UI helper
0.5.0 APIs built from the pinned source archive. Nothing here changes the SDK
or the repository's A2UI submodule.

Prepare a separate environment with Python 3.13.5, uv and Node 22.16.0:

```sh
python3 tests/a2a/agents/prepare.py --output /tmp/a2a-peers --node /path/to/node
```

The script installs hash-locked Python runtime and build dependencies, builds
the three helper wheels, then runs `npm ci --ignore-scripts`. It checks the
Node version and writes its executable hash and the wheel hashes to
`build-manifest.json` in the output directory. The checked-in manifests record
the Linux Qt 6.8.2 validation environment; wheel hashes can change with build
timestamps. Package licenses are listed in `python-manifest.json`,
`builder-manifest.json` and npm's lock, with the direct dependencies described
in `docs/dependencies.md`.

Pass the printed CMake settings alongside the existing legacy live-test
settings and `-DA2UI_A2A_LIVE_TESTS=ON`. The `a2a-sdk` test renders a form, edits
it through Qt Quick, answers on the same task and checks calls in both
directions. It also checks no-UI turns, unadvertised UI policy, cancellation
and status-only observation after a proxy-injected disconnect. The agent's
log checks capability and data-model metadata at dispatch. The existing
`a2a-live` target still runs its original 24 upstream 0.3 rows.

`a2a-sdk` records raw HTTP exchanges and outcomes in `a2a-results/sdk` below
the build directory. To capture additional SDK card shapes, typed errors,
JSON Value parts and numbers around 2^53:

```sh
python3 tests/a2a/agents/capture.py --python /tmp/a2a-peers/python/bin/python \
  --node /path/to/node --js-dir /tmp/a2a-peers/js --output /tmp/a2a-extra
python3 tests/a2a/agents/sanitize.py --workflow-results build/a2a-results/sdk \
  --extra-captures /tmp/a2a-extra --output tests/a2a/fixtures/sdk
```

The sanitizer keeps raw captures beside deterministic fixtures. It replaces
UUIDs consistently and fixes loopback ports; the manifest lists each response
and its expected event, text and envelope counts. Codec tests replay every
fixture and split every captured SSE at every byte boundary, including UTF-8.
Malformed oneofs and conflicting MIME are mutations in the codec tests, not
claimed SDK output.

Both compatibility adapters send `final:false` at input-required and close.
The client accepts that EOF as `NeedsInput`. The SDK matrix includes streaming
and non-streaming forms, actions and function-response round trips. Both SDKs round
9007199254740993 to 9007199254740992 before serialization; the raw Value
captures retain that evidence. JS's `Part.fromJSON` treats null as absent, so
the executor sets the native data oneof for the null fixture and lets the SDK
serialize it.
