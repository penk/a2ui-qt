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
| jsoncons (optional, `A2UI_SCHEMA_CROSSCHECK`) | comparing the schema validator | BSL-1.0 |
| JSON-Schema-Test-Suite (optional, `A2UI_JSON_SCHEMA_TEST_SUITE`) | schema validator tests | MIT |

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
