# SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
# SPDX-License-Identifier: Apache-2.0

"""Capture every unchanged basic example and retain per-diagnostic causes.

python3 tests/quick/capture_gallery.py build-b1 [--appearances light dark]
No network, upstream writes or Python dependencies. Missing implementations
produce nonzero viewer exits by design; an unclassified diagnostic is a bug.
"""
import argparse
import concurrent.futures
import json
import os
from pathlib import Path
import re
import subprocess

ROOT = Path(__file__).resolve().parents[2]
p = argparse.ArgumentParser(description=__doc__)
p.add_argument('build', type=Path)
p.add_argument('--appearances', nargs='+', choices=['light', 'dark'], default=['light', 'dark'])
a = p.parse_args()
build = a.build.resolve()
dest = build/'gallery-audit'
dest.mkdir(parents=True, exist_ok=True)
env = dict(os.environ, QT_QPA_PLATFORM='offscreen', QT_QUICK_BACKEND='software', QT_QUICK_CONTROLS_STYLE='Basic')
examples = sorted((ROOT/'third_party/a2ui/catalogs/basic/v1/examples').glob('*.json'))

def run(job):
    example, appearance = job
    prefix = example.stem+'-'+appearance
    result = subprocess.run([str(build/'tools/a2ui-viewer/a2ui-viewer'), '--replay', str(example), '--'+appearance,
                             '--screenshot', str(dest/(prefix+'.png'))], env=env, capture_output=True, text=True, timeout=45)
    output = result.stdout+result.stderr
    (dest/(prefix+'.log')).write_text(output)
    diagnostics = [json.loads(line.removeprefix('diagnostic=')) for line in result.stdout.splitlines() if line.startswith('diagnostic=')]
    surface = [d['detail'] for d in diagnostics if 'Surface' in d['origin']]
    causes = []
    for detail in surface:
        match = re.fullmatch(r'UNKNOWN_COMPONENT_TYPE: No Quick implementation registered for (\w+) \[component/path: (.+)\]', detail)
        causes.append({'classification': 'missing component' if match else 'real bug',
                       'component': match[1] if match else '', 'node': match[2] if match else '', 'detail': detail})
    # Outbound copies are recorded independently; require the exact matching
    # missing-implementation message and reject any additional error envelope.
    for d in diagnostics:
        if 'Surface' in d['origin']: continue
        try:
            error = json.loads(d['detail'])['error']
            expected = any(error.get('code') == 'UNKNOWN_COMPONENT_TYPE' and error.get('message') ==
                           'No Quick implementation registered for '+c['component'] for c in causes)
        except (ValueError, KeyError):
            expected = False
        if not expected: causes.append({'classification':'real bug','detail':d['detail']})
    summary = re.search(r'screenshot=(\w+) processed=(\d+)/(\d+) errors=(\d+) qmlWarnings=(\d+)', output)
    if not summary or summary[1] != 'saved' or summary[2] != summary[3] or int(summary[5]):
        causes.append({'classification':'real bug','detail':'Capture failed/incomplete or QML warnings'})
    if result.returncode and not diagnostics: causes.append({'classification':'real bug','detail':'Nonzero exit without diagnostic'})
    return {'example':example.stem,'appearance':appearance,'exit':result.returncode,
            'displayedErrors':int(summary[4]) if summary else None, 'qmlWarnings':int(summary[5]) if summary else None,
            'surfaceReports':len(surface),'causes':causes}

with concurrent.futures.ThreadPoolExecutor(max_workers=3) as pool:
    results = list(pool.map(run, [(e,c) for e in examples for c in a.appearances]))
(dest/'results.json').write_text(json.dumps(results, indent=2)+'\n')
rows = ['| Example | Appearance | Exit | Displayed errors | Surface reports | Cause |', '|---|---|---:|---:|---:|---|']
for r in results:
    cause = '; '.join(c['classification']+' '+c.get('component','')+' at '+c.get('node','') for c in r['causes']) or 'Clean'
    rows.append(f"| {r['example']} | {r['appearance']} | {r['exit']} | {r['displayedErrors']} | {r['surfaceReports']} | {cause} |")
(dest/'table.md').write_text('\n'.join(rows)+'\n')
print('Examples:',len(examples), 'captures:',len(results), 'clean:',sum(r['exit']==0 for r in results),
      'real bugs:',sum(c['classification']=='real bug' for r in results for c in r['causes']))
