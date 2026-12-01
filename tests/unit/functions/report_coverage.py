# SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
# SPDX-License-Identifier: Apache-2.0

"""Inventory measured unit coverage without claiming behavioral conformance."""
import argparse
import hashlib
import json
from pathlib import Path
import re

p = argparse.ArgumentParser()
p.add_argument('--corpus', type=Path, required=True)
p.add_argument('--log', type=Path, required=True)
p.add_argument('--output', type=Path, default=Path(__file__).with_name('coverage.json'))
a = p.parse_args()
measured = {}
for line in a.log.read_text().splitlines():
    m = re.match(r'^(PASS|SKIP|FAIL!)\s*: FunctionsTest::(regexCorpus|pureCorpus)\(([^)]+)\)\s*(.*)', line)
    if m:
        status, slot, name, reason = m.groups()
        assert status != 'FAIL!', line
        measured[name] = {'unitStatus': 'passed' if status == 'PASS' else 'skipped',
                          'unitSlot': slot, 'reason': reason or None}
rows = []
for case in json.loads(a.corpus.read_text()):
    name = case['name']
    row = {'name': name, 'action': case['action'],
           'protocolVersion': case.get('protocolVersion', case.get('catalog', {}).get('protocolVersion'))}
    if name in measured:
        row.update(measured[name])
        if row['unitStatus'] == 'passed':
            if case.get('function') == 'regex' and isinstance(case.get('expect'), bool):
                row['scope'] = 'Version-neutral regexMatches API only; legacy function return shape is not implemented'
            else:
                row['scope'] = 'Resolved-argument pure value function API; no surface/catalog processing'
    else:
        assert case['action'] == 'validate', name
        row.update(unitStatus='not-run', reason='Covered by the processing and conformance tests')
    rows.append(row)
assert len(rows) == 116 and len(measured) == 111
summary = {status: sum(r['unitStatus'] == status for r in rows) for status in ['passed', 'skipped', 'not-run']}
root = Path(__file__).resolve().parents[3]
source = root / 'third_party/a2ui/conformance/core/functions.yaml'
a.output.write_text(json.dumps({'sourceSha256': hashlib.sha256(source.read_bytes()).hexdigest(),
                                'note': 'Unit tests only; not a list of executed upstream cases',
                                'summary': summary, 'cases': rows}, indent=2) + '\n')
print(json.dumps(summary))
