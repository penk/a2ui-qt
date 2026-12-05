# Dependencies

## Libraries

| Dependency | Used for | License |
|---|---|---|
| Qt 6.8 or above: Core, Gui, Qml, Quick, Quick Controls 2, Network, Shapes | everything | LGPL-3.0 / GPL |
| Qt Graphs (optional, separate DataGraphs backend) | 2D charts | GPLv3 or commercial |
| Qt WebSockets (optional) | WebSocket transport | LGPL-3.0 / GPL |
| Qt Multimedia (optional) | Basic Catalog video and audio playback | LGPL-3.0 / GPL |

## Bundled data

| Data | Used for | License |
|---|---|---|
| A2UI v1.0 schemas and Basic Catalog | validation | Apache-2.0 |
| A2UI v1.0 MCP catalog (optional Mcp module) | published-profile wire signatures | Apache-2.0 |
| Material Symbols subset | `Icon` | Apache-2.0 |
| JSON Schema 2020-12 meta-schemas | schema validation | BSD-3-Clause |
| Plural rules generated from Unicode CLDR 48 | `pluralize` | Unicode-3.0 |

`tools/subset-material-symbols.py` and
`src/core/catalog/functions/generate_plural_rules.py` regenerate the font subset
and the plural rules. Sources and hashes are in the scripts.

## Build and test tools

| Tool | Used for | License |
|---|---|---|
| CMake 3.24 or above, Ninja, a C++20 compiler | building | |
| Python 3.10 or above, uv, PyYAML | conformance fixtures | PSF, MIT/Apache-2.0, MIT |
| FFmpeg executable (media tests, optional) | generates audio and video samples at test time; those cases skip without it | GPL/LGPL, depending on build |
| PulseAudio (headless media tests) | null audio sink | LGPL-2.1 |
| Qt Test | tests | LGPL-3.0 / GPL |
| Xvfb and D-Bus utilities (headless Linux, optional) | native-window rendering tests | MIT/X11, AFL-2.1 / GPL-2.0 |
| OpenSSL command-line tools | generating TLS test certificates for A2A | Apache-2.0 |
| Node.js and Yarn (optional) | preparing the upstream TypeScript A2A test agent | MIT, BSD-2-Clause |
| Pinned upstream Python and TypeScript test agents (optional) | A2A interoperability tests | Apache-2.0 |
| a2a-sdk 1.4.0, @a2a-js/sdk 1.3.0, A2UI helper 0.5.0 / agent SDK 0.13.0 / core 0.8.0 (test only) | A2A 1.0 and 0.3 compatibility tests | Apache-2.0 |
| Starlette 1.10.0, uvicorn 0.55.0, Express 5.1.0, Node 22.16.0 (test only) | deterministic SDK test servers | BSD-3-Clause, BSD-3-Clause, MIT, MIT |
| hatchling 1.28.0 and hatch-vcs 0.5.0 (test only) | building the pinned A2UI helper test wheels | MIT |
| mcp 1.30.0 / 2.3.0 (tests), mcp 2.3.0 (optional sample) | MCP peers and the stdio greeting form | MIT |
| @modelcontextprotocol/sdk 1.30.1, @modelcontextprotocol/server and client 2.4.0 (test only) | MCP TypeScript peers and explicit version negotiation | MIT (1.x), Apache-2.0 (2.x) |
| @modelcontextprotocol/server-filesystem 2026.8.31 (test only) | isolated schemas and unchanged filesystem UI payload | MIT and Apache-2.0, per the frozen upstream transition notice |
| @modelcontextprotocol/ext-apps 1.7.4, Zod 3.25.76 (test only) | unchanged Kanban MCP server | MIT |
| TypeScript 6.0.3, @types/node 25.9.3, Vite 8.0.16, vite-plugin-singlefile 2.3.3 (test only) | compiling the frozen Kanban server and app resource | Apache-2.0, MIT, MIT, MIT |
| a2a-sdk 0.3.25, a2ui-a2a 0.5.0, Click 8.5.1, python-dotenv 1.2.2 (test only) | scripted Kanban A2A agent | Apache-2.0, Apache-2.0, BSD-3-Clause, BSD-3-Clause |
| Node 22.16.0, npm 10.9.2, uv 0.7.19, Python 3.13.5 (test only) | isolated MCP peer preparation | MIT, Artistic-2.0, MIT/Apache-2.0, PSF |
| Zod 4.6.7, TypeScript 5.8.3, @types/node 22.16.0 (test only) | MCP fixture schemas and compilation | MIT, Apache-2.0, MIT |
| antlr4-python3-runtime 4.13.2, Babel 2.19.0, regex 2026.12.2 (test only) | frozen A2UI helper wheel runtime | BSD-3-Clause, BSD-3-Clause, Apache-2.0 AND CNRI-Python |
| jsonschema 4.26.0, referencing 0.37.0, Pydantic 2.14.4, PyYAML 6.0.4 (test only) | frozen MCP peer helper validation | MIT, MIT, MIT, MIT |
| jsoncons (optional, `A2UI_SCHEMA_CROSSCHECK`) | comparing the schema validator | BSL-1.0 |
| JSON-Schema-Test-Suite (optional, `A2UI_JSON_SCHEMA_TEST_SUITE`) | schema validator tests | MIT |
| jmespath.test at 53abcc37901891cf4308fcd910eab287416c4609 (test data only) | MCP JMESPath compliance | MIT |

The JMESPath corpus and hashes are in `tests/mcp/fixtures/jmespath`. Its source
repository omits a license file. The retained MIT notice comes from the frozen
JMESPath Python distribution, which contains byte-identical copies of the 15
validation files; the benchmark file differs. `sources.json` records both source
revisions and the license hash. No interpreter code is copied into the product.

The native A2A test peers live in `tests/a2a/agents`. Their Python and build
requirements include resolved versions and SHA-256 package hashes; npm's lock
includes resolved versions and integrity hashes. `prepare.py` checks the A2UI
source archive hash for commit `cb1cadc248e1f9d36a6f23ff374106dac30d26e5`
before building the helper wheels. It installs everything in a separate test
environment and writes the wheel and Node executable hashes there.
`python-manifest.json` records the resolved Python packages and their licenses.
Node dependencies carry their license declarations in `package-lock.json`.
The original 0.3 peers keep a2a-sdk 0.3.25 and @a2a-js/sdk 0.3.13 at the existing
A2UI submodule snapshot. None of these packages links into the Qt libraries.

The MCP peers live in `tests/mcp/agents`. Preparation verifies the archive for
A2UI commit `53a931343970b374ee4a213ef036282afd5f27b4` before extraction,
checks exact runtime versions, installs complete Python hash locks and npm
integrity locks, and builds the Apache-2.0 A2UI core 0.8.0 / agent SDK 0.13.0
helper wheels. Executable, wheel, fixture and dependency manifests stay in the
external preparation directory. Python manifests include package licenses;
npm locks contain license declarations. The recipe and calculator sources
remain unchanged. None of these test packages links into the Qt libraries.

Optional `--with-kanban` preparation uses the complete locks in
`tests/mcp/agents/kanban`, builds the frozen app and server without install
scripts, and installs the scripted agent in its own Python environment. It
also builds the frozen A2UI A2A 0.5.0 helper. All original sample files retain
their hashes. The npm lock and external inventories retain transitive licenses.

The filesystem test peer's npm tarball refers to a LICENSE file that it omits.
Preparation verifies the [license at its published source revision](https://github.com/modelcontextprotocol/servers/blob/a40bc270fb5ece62673f8a1196f57116d885c5eb/LICENSE),
whose SHA-256 is recorded in tests/mcp/agents/filesystem/license.json. That
notice retains MIT contributions and applies Apache-2.0 to relicensed/new code;
its CC-BY-4.0 clause concerns documentation. The peer does not enter the Qt product.

The MCP greeting form in `samples/mcp` pins MCP 2.3.0 and its transitive
dependencies in `uv.lock`, with package hashes. Its environment stays under
`build/mcp`; no Python package links into the Qt libraries.

The sample agent uses upstream's Python agent SDK and the packages pinned in
`samples/agent/uv.lock`. The libraries don't depend on any of these.

Please add a row here when a change adds a dependency. It has to be open source
and usable together with LGPL Qt.

## Qt Graphs

The DataGraphs backend is off by default. Binaries using it fall under GPLv3
unless you use a commercial Qt license. The Data library does not link Qt Graphs.

Qt Graphs 6.8.2 leaks memory during theme initialization and pie-slice cleanup
on Linux. These leaks fail the Graphs sanitizer tests; those tests have no leak
suppression. Use the default Shapes backend to avoid them.

## Media and Qt versions before 6.12.1

Qt's FFmpeg backend before 6.12.1 does not free the I/O context it creates when
`QMediaPlayer` reads from a `QIODevice` ([QTBUG-151185](https://bugreports.qt.io/browse/QTBUG-151185)).
`Video` and `AudioPlayer` play from memory, so each opened clip leaks about 33 KB
until the process exits. With AddressSanitizer the media test ignores leaks inside
that Qt plugin only; leaks anywhere else still fail it.
