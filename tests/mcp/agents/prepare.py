#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
# SPDX-License-Identifier: Apache-2.0
"""Prepare pinned MCP peers outside the repository; no global packages are used."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tarfile
import urllib.request

ROOT = Path(__file__).resolve().parent
sys.dont_write_bytecode = True
PINS = json.loads((ROOT / 'runtimes.json').read_text())


def digest(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()


def run(*command, env, **kwargs):
    print('+', *map(str, command), flush=True)
    subprocess.run(list(map(str, command)), env=env, check=True, **kwargs)


def output(*command, env, **kwargs):
    return subprocess.check_output(list(map(str, command)), env=env, text=True, **kwargs).strip()


def extract_source(archive, source):
    if digest(archive) != PINS['a2ui']['sha256']:
        raise RuntimeError('Frozen A2UI source SHA-256 mismatch before extraction')
    source.mkdir()
    prefix = 'a2ui-'+PINS['a2ui']['revision']+'/'
    with tarfile.open(archive) as tar:
        for member in tar:
            if not member.name.startswith(prefix):
                continue
            name = member.name[len(prefix):]
            if not name or Path(name).is_absolute() or '..' in Path(name).parts:
                continue
            if name.startswith(('python/', 'specification/', 'catalogs/', 'samples/community/mcp/')) or name in ('LICENSE', 'NOTICE'):
                member.name = name
                tar.extract(member, source, filter='data')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--node', type=Path, required=True)
    parser.add_argument('--uv', type=Path, required=True)
    parser.add_argument('--python', type=Path, required=True)
    parser.add_argument('--cache', type=Path)
    parser.add_argument('--with-kanban', action='store_true', help='Build the unchanged scripted Kanban evaluation peer')
    args = parser.parse_args()
    destination = args.output.resolve()
    repository = ROOT.parents[2]
    if destination == repository or repository in destination.parents:
        parser.error('Peer environments and manifests must be outside the source tree')
    if destination.exists() and any(destination.iterdir()):
        parser.error('Use a new empty output directory')
    for name in ('node', 'uv', 'python'):
        executable = getattr(args, name)
        if not executable.is_absolute() or not executable.is_file() or not os.access(executable, os.X_OK):
            parser.error(f'--{name} must name an absolute executable path')
    # Keep the Node bin directory (npm's shebang uses env node), not the
    # resolved npm-cli.js directory. Python may itself be a system symlink.
    node, uv, python = args.node.absolute(), args.uv.resolve(), args.python.resolve()
    env = {k: v for k, v in os.environ.items() if k not in
           {'PYTHONPATH', 'PYTHONHOME', 'VIRTUAL_ENV', 'CONDA_PREFIX', 'NODE_PATH', 'NODE_OPTIONS'}
           and not k.lower().startswith('npm_config_')}
    env.update(PATH=os.pathsep.join(map(str, (node.parent, python.parent, uv.parent))) + os.pathsep + '/usr/bin:/bin',
               PYTHONNOUSERSITE='1', PYTHONDONTWRITEBYTECODE='1', PYTHONUTF8='1', PYTHONHASHSEED='0',
               UV_NO_CONFIG='1', UV_PYTHON_DOWNLOADS='never', SOURCE_DATE_EPOCH=str(PINS['sourceDateEpoch']))
    npm = node.parent / 'npm'
    expected = [('node', output(node, '--version', env=env), 'v'+PINS['node']),
                ('npm', output(npm, '--version', env=env), PINS['npm']),
                ('uv', output(uv, '--version', env=env), 'uv '+PINS['uv']),
                ('python', output(python, '-I', '-c', 'import platform; print(platform.python_version())', env=env), PINS['python'])]
    for name, actual, wanted in expected:
        if actual != wanted:
            parser.error(f'{name} must be {wanted}; found {actual}')
    destination.mkdir(parents=True, exist_ok=True)
    cache = args.cache.resolve() if args.cache else destination / 'downloads'
    if cache == repository or repository in cache.parents:
        parser.error('The download cache must be outside the source tree')
    cache.mkdir(parents=True, exist_ok=True)
    env.update(UV_CACHE_DIR=str(destination/'uv-cache'), npm_config_cache=str(destination/'npm-cache'),
               npm_config_userconfig=str(destination/'npmrc'), npm_config_globalconfig=str(destination/'npmrc-global'))
    (destination/'npmrc').write_text('registry=https://registry.npmjs.org/\n')
    (destination/'npmrc-global').write_text('')
    archive = cache / ('a2ui-'+PINS['a2ui']['revision']+'.tar.gz')
    if not archive.exists():
        temporary = archive.with_suffix('.partial')
        with urllib.request.urlopen(PINS['a2ui']['url'], timeout=120) as source, temporary.open('wb') as target:
            shutil.copyfileobj(source, target)
        temporary.replace(archive)
    source = destination / 'source'
    extract_source(archive, source)
    builder = destination/'builder'
    run(uv, '--no-config', 'venv', '--python', python, builder, env=env)
    run(uv, '--no-config', 'pip', 'sync', '--python', builder/'bin/python', '--require-hashes', ROOT/'build-requirements.lock', env=env)
    wheels = destination/'wheels'
    wheels.mkdir()
    for package in ('a2ui_core', 'a2ui_agent'):
        run(uv, '--no-config', 'build', '--python', builder/'bin/python', '--wheel', '--no-build-isolation', '--no-sources',
            '--out-dir', wheels, source/'python'/package, env=env)
    packages = sorted(wheels.glob('*.whl'))
    if len(packages) != 2 or not any(p.name.startswith('a2ui_core-0.8.0-') for p in packages) or not any(p.name.startswith('a2ui_agent_sdk-0.13.0-') for p in packages):
        raise RuntimeError('Unexpected helper wheel versions')
    inventory = """
import importlib.metadata as m,json,platform
print(json.dumps({'python':platform.python_version(),'packages':[{'name':d.metadata['Name'],'version':d.version,
 'license':d.metadata.get('License-Expression') or d.metadata.get('License') or d.metadata.get_all('Classifier',[])}
 for d in sorted(m.distributions(),key=lambda d:d.metadata['Name'].lower())]},indent=2))
"""
    for label in ('legacy', 'modern'):
        environment = destination/label
        run(uv, '--no-config', 'venv', '--python', python, environment, env=env)
        interpreter = environment/'bin/python'
        run(uv, '--no-config', 'pip', 'sync', '--python', interpreter, '--require-hashes', ROOT/(label+'.lock'), env=env)
        run(uv, '--no-config', 'pip', 'install', '--python', interpreter, '--no-deps', '--no-index', '--reinstall', *packages, env=env)
        run(uv, '--no-config', 'pip', 'check', '--python', interpreter, env=env)
        (destination/(label+'-manifest.json')).write_text(output(interpreter, '-I', '-c', inventory, env=env)+'\n')
    (destination/'builder-manifest.json').write_text(output(builder/'bin/python', '-I', '-c', inventory, env=env)+'\n')
    for label in ('ts-v1', 'ts-v2', 'filesystem'):
        js = destination/label
        js.mkdir()
        for name in ('package.json', 'package-lock.json'):
            shutil.copyfile(ROOT/label/name, js/name)
        lock = json.loads((js/'package-lock.json').read_text())
        for key, package in lock['packages'].items():
            if key and (not package.get('integrity') or not package.get('resolved', '').startswith('https://registry.npmjs.org/')):
                raise RuntimeError('npm package lacks pinned registry integrity: '+key)
        run(npm, 'ci', '--ignore-scripts', '--no-audit', '--no-fund', env=env, cwd=js)
        if label != 'filesystem':
            for name in ('server.ts', 'client.ts', 'tsconfig.json'):
                shutil.copyfile(ROOT/label/name, js/name)
            shutil.copyfile(ROOT/'peer_common.ts', js/'peer_common.ts')
            run(node, js/'node_modules/typescript/bin/tsc', '--project', js/'tsconfig.json', env=env)
        (destination/(label+'-manifest.json')).write_text(output(npm, 'ls', '--all', '--json', env=env, cwd=js)+'\n')
        if label == 'filesystem':
            license = json.loads((ROOT/'filesystem/license.json').read_text())
            with urllib.request.urlopen(license['url'], timeout=60) as response:
                text = response.read(1024*1024)
            target = destination/'filesystem-LICENSE'
            target.write_bytes(text)
            if digest(target) != license['sha256']:
                raise RuntimeError('Frozen filesystem source license SHA-256 mismatch')
            (destination/'filesystem-license.json').write_text(json.dumps(license,indent=2)+'\n')
    for name in ('python_server.py', 'payload.json'):
        shutil.copyfile(ROOT/name, destination/name)
    additional = []
    if args.with_kanban:
        import kanban_prepare
        additional = kanban_prepare.prepare(ROOT, destination, source, node, npm, uv, python,
            builder, packages, env, run=run, output=output, digest=digest)
    manifest = {'source':PINS['a2ui'], 'runtimes':{name:actual for name,actual,_ in expected},
                'executables':{name:{'path':str(path),'sha256':digest(path)} for name,path in [('node',node),('npm',npm.resolve()),('uv',uv),('python',python)]},
                'wheels':{p.name:digest(p) for p in packages},
                'locks':{str(p.relative_to(ROOT)):digest(p) for p in ROOT.rglob('*') if p.is_file() and (p.suffix=='.lock' or p.name=='package-lock.json')},
                'fixtures':{str(p.relative_to(source)):digest(p) for p in (source/'samples/community/mcp').rglob('*') if p.is_file()},
                'preparedFiles':{str(p.relative_to(destination)):digest(p) for p in [destination/'python_server.py',destination/'payload.json',*sorted(destination.glob('ts-*/dist/*.js')),destination/'filesystem/node_modules/@modelcontextprotocol/server-filesystem/dist/index.js',destination/'filesystem/node_modules/@modelcontextprotocol/server-filesystem/package.json',destination/'filesystem-LICENSE',destination/'filesystem-license.json', *additional]},
                'peerFiles':{str(p.relative_to(ROOT)):digest(p) for p in ROOT.rglob('*') if p.is_file() and p.suffix in ('.py','.json','.ts')}}
    (destination/'build-manifest.json').write_text(json.dumps(manifest,indent=2)+'\n')
    print(f'-DA2UI_MCP_LIVE_TESTS=ON -DA2UI_MCP_PEERS={destination} -DA2UI_MCP_NODE={node}')


if __name__ == '__main__':
    main()
