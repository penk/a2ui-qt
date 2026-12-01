# SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
# SPDX-License-Identifier: Apache-2.0

# /// script
# requires-python = ">=3.10"
# dependencies = ["PyYAML==6.0.3", "jsonschema[format]==4.26.0", "regex==2026.11.25"]
# ///
"""Regenerate the unchanged 121+126-message Python schema verdicts.

Run from repo root (all uv state stays under build):
UV_PROJECT_ENVIRONMENT=$PWD/build/uv/reference UV_CACHE_DIR=$PWD/build/uv/cache \
PYTHONDONTWRITEBYTECODE=1 uv run --no-project tests/unit/validation/regenerate_agreement.py

Independent Python reference matching the reference comparer: explicit
ECMA regex keyword adapter, Draft202012Validator, identical retrieval aliases,
no external retrieval. Each Python query has a three-second wall limit.
Timeouts are stored as unknown, never as agreements or successful verdicts.
"""
from pathlib import Path
import argparse
import hashlib
import importlib.metadata
import json
import re
import subprocess
import sys

import regex
from jsonschema import Draft202012Validator, validators, ValidationError
import jsonschema._keywords as keywords
import jsonschema._utils as utils
from referencing import Registry, Resource
from referencing.jsonschema import DRAFT202012

from agreement_inputs import ROOT, UPSTREAM, inputs
BASES = ['https://a2ui.org/specification/v1_0/', 'https://a2ui.org/specification/v1_0/json/',
         'https://a2ui.org/specification/v1_0/catalogs/basic/', 'https://spike.invalid/']

def translate(pattern):
    # This schema adapter is intentionally independent of the C++ function parser.
    classes = {'d': [(48, 57)], 'w': [(48, 57), (65, 90), (95, 95), (97, 122)],
               's': [(9, 13), (32, 32), (160, 160), (5760, 5760), (8192, 8202),
                     (8232, 8233), (8239, 8239), (8287, 8287), (12288, 12288), (65279, 65279)]}
    out, inside, i = '', False, 0
    while i < len(pattern):
        c = pattern[i]
        if c == '\\':
            i += 1
            c = pattern[i]
            if c.lower() in classes:
                ranges = classes[c.lower()]
                if c.isupper():
                    inv, start = [], 0
                    for a, b in ranges:
                        if start < a:
                            inv.append((start, a - 1))
                        start = b + 1
                    inv.append((start, 0x10ffff))
                    ranges = inv
                body = ''.join('\\U%08x' % a + ('' if a == b else '-\\U%08x' % b) for a, b in ranges)
                out += body if inside else '[' + body + ']'
            elif c == '/':
                out += '/'
            elif c in 'bB' and not inside:
                boundary = r'(?:(?<=[A-Za-z0-9_])(?![A-Za-z0-9_])|(?<![A-Za-z0-9_])(?=[A-Za-z0-9_]))'
                out += boundary if c == 'b' else '(?!' + boundary + ')'
            elif c == 'u' and i + 1 < len(pattern) and pattern[i + 1] == '{':
                end = pattern.index('}', i + 2)
                out += '\\U%08x' % int(pattern[i + 2:end], 16)
                i = end
            else:
                out += '\\' + c
        elif c == '[':
            inside = True
            out += c
        elif c == ']':
            inside = False
            out += c
        elif c == '$' and not inside:
            out += r'\Z'
        elif c == '.' and not inside:
            out += r'[^\n\r\u2028\u2029]'
        else:
            out += c
        i += 1
    return out

class RegexAdapter:
    @staticmethod
    def search(p, s): return regex.search(translate(p), s, timeout=.1)
    @staticmethod
    def compile(p, *a, **kw): return regex.compile(translate(p), *a, **kw)
    @staticmethod
    def escape(p): return regex.escape(p)

keywords.re = utils.re = RegexAdapter

def pattern_keyword(validator, pattern, instance, schema):
    if validator.is_type(instance, 'string') and RegexAdapter.search(pattern, instance) is None:
        yield ValidationError('pattern mismatch')

Reference = validators.extend(Draft202012Validator, {'pattern': pattern_keyword})
validators.validates('a2ui-reference-2020-12')(Reference)

def registry(documents, catalog):
    documents = dict(documents)
    documents['catalog.json'] = catalog
    documents[catalog['$id']] = catalog
    for base in BASES:
        for k, v in list(documents.items()):
            if '/' not in k:
                documents[base + k] = v
    # Registry defaults to refusing retrieval. Nothing opens a URI or file here.
    return Registry().with_resources((k, Resource.from_contents(v, default_specification=DRAFT202012))
                                     for k, v in documents.items())


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--worker', action='store_true')
    parser.add_argument('--output', type=Path, default=Path(__file__).with_name('agreement.json'))
    args = parser.parse_args()
    if args.worker:
        q = json.load(sys.stdin)
        print(json.dumps({'valid': Reference(q['schema'], registry=registry(q['documents'], q['catalog'])).is_valid(q['instance'])}))
        return
    documents, catalogs, queries = inputs()
    counts = {'validator': 0, 'example': 0, 'verdicts': 0, 'timeouts': 0}
    for q in queries:
        request = {'schema': documents['agent_to_renderer.json'], 'documents': documents,
                   'catalog': catalogs[q['catalog']], 'instance': q['instance']}
        try:
            result = subprocess.run([sys.executable, str(Path(__file__).resolve()), '--worker'],
                                    input=json.dumps(request), text=True, capture_output=True, timeout=3, check=True)
            q['python'] = json.loads(result.stdout)
            counts['verdicts'] += 1
        except subprocess.TimeoutExpired:
            q['python'] = {'timeoutSeconds': 3}
            counts['timeouts'] += 1
        counts[q['group']] += 1
    assert counts['validator'] == 121 and counts['example'] == 126, counts
    sources = [UPSTREAM / 'conformance/core/validator_v1_0.yaml', UPSTREAM / 'catalogs/basic/v1/catalog.json']
    sources += sorted((UPSTREAM / 'specification/v1_0/json').glob('*.json'))
    sources += sorted((UPSTREAM / 'catalogs/basic/v1/examples').glob('*.json'))
    provenance = {'upstream': '36725eee042da90c526f469f94246f96e16fdc35',
                  'packages': {p: importlib.metadata.version(p) for p in ['jsonschema', 'regex', 'PyYAML']},
                  'reference': 'Draft202012Validator + explicit ECMA regex adapter; Python wall limit 3s',
                  'sources': {str(p.relative_to(ROOT)): hashlib.sha256(p.read_bytes()).hexdigest() for p in sources}}
    results = [{k: q[k] for k in ['name', 'group', 'catalog', 'instanceSha256', 'python']} for q in queries]
    args.output.write_text(json.dumps({'provenance': provenance, 'counts': counts,
                                      'queries': results}, ensure_ascii=False, indent=2) + '\n')
    print(json.dumps(counts))

if __name__ == '__main__': main()
