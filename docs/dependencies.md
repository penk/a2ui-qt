# Dependencies

## Libraries

| Dependency | Used for | License |
|---|---|---|
| Qt 6.8 or above: Core, Gui, Qml, Quick, Quick Controls 2, Network, Shapes | everything | LGPL-3.0 / GPL |
| Qt WebSockets (optional) | WebSocket transport | LGPL-3.0 / GPL |
| Qt Multimedia (optional) | a test that plays media inside a custom component | LGPL-3.0 / GPL |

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
| Qt Test | tests | LGPL-3.0 / GPL |
| jsoncons (optional, `A2UI_SCHEMA_CROSSCHECK`) | comparing the schema validator | BSL-1.0 |
| JSON-Schema-Test-Suite (optional, `A2UI_JSON_SCHEMA_TEST_SUITE`) | schema validator tests | MIT |

The sample agent uses upstream's Python agent SDK and the packages pinned in
`samples/agent/uv.lock`. The libraries don't depend on any of these.

Please add a row here when a change adds a dependency. It has to be open source
and usable together with LGPL Qt.
