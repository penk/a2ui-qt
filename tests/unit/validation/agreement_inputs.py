# SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
# SPDX-License-Identifier: Apache-2.0

# /// script
# requires-python = ">=3.10"
# dependencies = ["PyYAML==6.0.3"]
# ///
"""Read the pinned, untouched upstream inputs into the build tree only."""
from pathlib import Path
import argparse
import copy
import hashlib
import json
from urllib.parse import quote
import yaml

ROOT = Path(__file__).resolve().parents[3]
UPSTREAM = ROOT / 'third_party/a2ui'

def flatten(v):
    if isinstance(v, list):
        for child in v: yield from flatten(child)
    elif isinstance(v, dict) and 'messages' in v:
        yield from flatten(v['messages'])
    else:
        yield v

def inputs():
    documents = {p.name: json.loads(p.read_text()) for p in (UPSTREAM / 'specification/v1_0/json').glob('*.json')}
    basic = json.loads((UPSTREAM / 'catalogs/basic/v1/catalog.json').read_text())
    documents['catalog.json'] = basic
    for v in list(documents.values()): documents[v['$id']] = v
    catalogs, queries = {}, []
    def catalog_key(c):
        key = hashlib.sha256(json.dumps(c, sort_keys=True, ensure_ascii=False).encode()).hexdigest()
        catalogs[key] = c
        return key
    for case in yaml.safe_load((UPSTREAM / 'conformance/core/validator_v1_0.yaml').read_text()):
        catalog = copy.deepcopy(case.get('catalog', basic))
        catalog.setdefault('$schema', 'https://json-schema.org/draft/2020-12/schema')
        catalog.setdefault('$id', 'https://spike.invalid/catalog.json')
        defs = catalog.setdefault('$defs', {})
        for what, kind in [('anyComponent', 'components'), ('anyFunction', 'functions')]:
            if what not in defs:
                defs[what] = {'oneOf': [{'$ref': quote('#/' + kind + '/' + k, safe='#/~')}
                                       for k in catalog.get(kind, {})]} if catalog.get(kind) else False
        for i, step in enumerate(case.get('steps', [case])):
            for j, message in enumerate(flatten(step.get('messages', step.get('payload', [])))):
                queries.append({'name': f'{case["name"]}/step{i}/message{j}', 'group': 'validator',
                                'instance': message, 'catalog': catalog_key(catalog)})
    for path in sorted((UPSTREAM / 'catalogs/basic/v1/examples').glob('*.json')):
        for i, message in enumerate(flatten(json.loads(path.read_text()).get('messages', []))):
            queries.append({'name': f'{path.name}/{i}', 'group': 'example', 'instance': message,
                            'catalog': catalog_key(basic)})
    for q in queries:
        q['instanceSha256'] = hashlib.sha256(json.dumps(q['instance'], sort_keys=True, ensure_ascii=False).encode()).hexdigest()
    return documents, catalogs, queries

if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    documents, catalogs, queries = inputs()
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps({'documents': documents, 'catalogs': catalogs, 'queries': queries}, ensure_ascii=False) + '\n')
    print('Generated', len(queries), 'unchanged message inputs')
