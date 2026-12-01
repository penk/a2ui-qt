# SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
# SPDX-License-Identifier: Apache-2.0

"""One-time reproducible v1.0 ports, never used by Core or the manifest runner.

Copies the scenarios with their original expectations intact; changes only
inputs to the v1.0 binding/call/check/envelope syntax. The resulting JSON is
checked in as our native unit data, with upstream case provenance.
"""
import json
from pathlib import Path
import sys

converted = Path(sys.argv[1])
owned = Path(__file__).parent

def modern(value):
    if isinstance(value, list):
        return [modern(v) for v in value]
    if not isinstance(value, dict):
        return value
    out = {}
    for k, v in value.items():
        # Only these input-only shapes occur in these exact scenarios.
        key = '@path' if k == 'path' and len(value) == 1 else '@call' if k == 'call' else '@checks' if k == 'checks' else k
        out[key] = modern(v)
    if out.get('version') == 'v0.9':
        out['version'] = '1.0'
    return out

cases = json.loads((converted / 'core/node_resolution.json').read_text())
ports = []
for case in cases:
    fixture = json.loads((converted / case['fixture'].replace('.yaml', '.json')).read_text())
    if 'v0_9_1' not in fixture['catalog']:
        continue
    name = case['name']
    fixture = modern(fixture)
    fixture['catalog'] = '../catalogs/basic/v1/catalog.json'
    target = owned / 'fixtures' / f'{name}.json'
    target.parent.mkdir(exist_ok=True)
    target.write_text(json.dumps(fixture, indent=2) + '\n')
    port = dict(case)
    port['fixture'] = f'fixtures/{name}.json'
    port['steps'] = [dict(modern({k: v for k, v in step.items() if k != 'expect'}), **({'expect': step['expect']} if 'expect' in step else {})) for step in case.get('steps', [])]
    port['upstream_case'] = name
    port['port_note'] = 'Native v1.0 port of upstream node_resolution; expectations unchanged; excluded from conformance manifest.'
    ports.append(port)
assert len(ports) == 24
(owned / 'ports.json').write_text(json.dumps(ports, indent=2) + '\n')
