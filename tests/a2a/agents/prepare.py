#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
# SPDX-License-Identifier: Apache-2.0
"""Prepare isolated test peers. Requires uv and Node 22.16.0 with npm."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import tarfile
import urllib.request

SOURCE = 'cb1cadc248e1f9d36a6f23ff374106dac30d26e5'
SOURCE_SHA256 = 'a80074eca35f882f17046425a7916e475f1a015a84e2684841e9a99554de9a88'
ROOT = Path(__file__).resolve().parent


def run(*args, **kwargs):
    print('+', *map(str, args), flush=True)
    subprocess.run(list(map(str, args)), check=True, **kwargs)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--node', type=Path, required=True)
    parser.add_argument('--python', default='3.13.5')
    args = parser.parse_args()
    output = args.output.resolve()
    if output == ROOT or ROOT in output.parents:
        parser.error('Use a test environment directory outside the source tree')
    node = args.node.resolve()
    if subprocess.check_output([node, '--version'], text=True).strip() != 'v22.16.0':
        parser.error('The test runtime is pinned to Node 22.16.0')
    output.mkdir(parents=True, exist_ok=True)
    env = dict(os.environ, PATH=str(node.parent) + os.pathsep + os.environ['PATH'])
    python = output / 'python/bin/python'
    run('uv', 'venv', '--python', args.python, output / 'python')
    run('uv', 'pip', 'sync', '--python', python, '--require-hashes', ROOT / 'requirements.lock')
    archive = output / 'helper-source.tar.gz'
    if not archive.exists():
        urllib.request.urlretrieve(f'https://codeload.github.com/a2ui-project/a2ui/tar.gz/{SOURCE}', archive)
    if hashlib.sha256(archive.read_bytes()).hexdigest() != SOURCE_SHA256:
        raise RuntimeError('A2UI helper source archive hash mismatch')
    source = output / 'helper-source'
    if not source.exists():
        source.mkdir()
        with tarfile.open(archive) as tar:
            prefix = f'a2ui-{SOURCE}/'
            # Only the three helper packages and their schema assets are needed.
            for member in tar:
                if member.name.startswith(prefix):
                    member.name = member.name[len(prefix):]
                    if member.name.startswith(('python/', 'specification/', 'catalogs/')):
                        tar.extract(member, source, filter='data')
    # Pin the complete build environment as well as the runtime environment.
    run('uv', 'venv', '--python', args.python, output / 'builder')
    builder = output / 'builder/bin/python'
    run('uv', 'pip', 'sync', '--python', builder, '--require-hashes', ROOT / 'build-requirements.lock')
    wheels = output / 'wheels'
    wheels.mkdir(exist_ok=True)
    for name in ('a2ui_core', 'a2ui_agent', 'a2ui_a2a'):
        run('uv', 'build', '--python', builder, '--wheel', '--no-build-isolation', '--no-sources',
            '--out-dir', wheels, source / 'python' / name)
    packages = sorted(wheels.glob('*.whl'))
    if len(packages) != 3:
        raise RuntimeError('Expected exactly three source-built A2UI helper wheels')
    run('uv', 'pip', 'install', '--python', python, '--no-deps', '--reinstall', *packages)
    run('uv', 'pip', 'check', '--python', python)
    js = output / 'js'
    js.mkdir(exist_ok=True)
    for name in ('package.json', 'package-lock.json', 'js_agent.mjs', 'workflow.json'):
        shutil.copyfile(ROOT / name, js / name)
    run(node.parent / 'npm', 'ci', '--ignore-scripts', cwd=js, env=env)
    manifest = {'helperSource': SOURCE, 'helperSourceSha256': SOURCE_SHA256,
                'node': '22.16.0', 'nodeExecutableSha256': hashlib.sha256(node.read_bytes()).hexdigest(),
                'wheels': {p.name: hashlib.sha256(p.read_bytes()).hexdigest() for p in packages}}
    (output / 'build-manifest.json').write_text(json.dumps(manifest, indent=2) + '\n')
    inventory = """
import importlib.metadata as metadata, json, sys
packages = []
for distribution in sorted(metadata.distributions(), key=lambda d: d.metadata['Name'].lower()):
    info = distribution.metadata
    license = info.get('License-Expression') or info.get('License') or [v for v in info.get_all('Classifier', []) if v.startswith('License')]
    packages.append({'name': info['Name'], 'version': distribution.version, 'license': license})
print(json.dumps({'python': sys.version, 'packages': packages}, indent=2))
"""
    for interpreter, filename in ((python, 'python-manifest.json'), (builder, 'builder-manifest.json')):
        data = subprocess.check_output([interpreter, '-c', inventory])
        (output / filename).write_bytes(data)
    print(f'-DA2UI_A2A_V1_PYTHON={python} -DA2UI_A2A_V1_JS_DIR={js}')


if __name__ == '__main__':
    main()
