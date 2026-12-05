# SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
# SPDX-License-Identifier: Apache-2.0

"""Build the frozen scripted Kanban sample without changing its source files."""
import json
import shutil


def prepare(root, destination, source, node, npm, uv, python, builder, wheels,
            env, *, run, output, digest):
    original = source/'samples/community/mcp/a2ui-kanban'
    target = destination/'kanban-source'
    shutil.copytree(original, target)
    hashes = {str(p.relative_to(target)): digest(p) for p in target.rglob('*') if p.is_file()}
    dependencies = destination/'kanban-deps'
    dependencies.mkdir()
    for name in ('package.json', 'package-lock.json'):
        shutil.copyfile(root/'kanban'/name, dependencies/name)
    lock = json.loads((dependencies/'package-lock.json').read_text())
    licenses = []
    for key, package in lock['packages'].items():
        if not key:
            continue
        if not package.get('integrity') or not package.get('resolved', '').startswith('https://registry.npmjs.org/'):
            raise RuntimeError('Kanban npm dependency lacks pinned integrity: '+key)
        licenses.append({'package': key, 'version': package['version'], 'license': package.get('license')})
    # The unchanged single-file plugin declares an older Vite peer range.
    # Its exact dependency graph is locked; no dependency is upgraded here.
    run(npm, 'ci', '--ignore-scripts', '--legacy-peer-deps', '--no-audit', '--no-fund',
        env=env, cwd=dependencies)
    server = target/'mcp-server'
    (server/'node_modules').symlink_to(dependencies/'node_modules', target_is_directory=True)
    run(node, dependencies/'node_modules/typescript/bin/tsc', '--project', server/'tsconfig.json',
        env=env, cwd=server)
    run(node, dependencies/'node_modules/vite/bin/vite.js', 'build', '--config', server/'app/vite.config.ts',
        env=env, cwd=server)
    environment = destination/'kanban-env'
    run(uv, '--no-config', 'venv', '--python', python, environment, env=env)
    interpreter = environment/'bin/python'
    run(uv, '--no-config', 'pip', 'sync', '--python', interpreter, '--require-hashes',
        root/'kanban/requirements.lock', env=env)
    helper = destination/'kanban-wheels'
    run(uv, '--no-config', 'build', '--python', builder/'bin/python', '--wheel', '--no-build-isolation',
        '--no-sources', '--out-dir', helper, source/'python/a2ui_a2a', env=env)
    extra = sorted(helper.glob('*.whl'))
    if len(extra) != 1 or not extra[0].name.startswith('a2ui_a2a-0.5.0-'):
        raise RuntimeError('Unexpected frozen A2UI A2A helper wheel')
    run(uv, '--no-config', 'pip', 'install', '--python', interpreter, '--no-deps', '--no-index',
        '--reinstall', *wheels, *extra, env=env)
    run(uv, '--no-config', 'pip', 'check', '--python', interpreter, env=env)
    inventory = """
import importlib.metadata as m,json
print(json.dumps([{'name':d.metadata['Name'],'version':d.version,
 'license':d.metadata.get('License-Expression') or d.metadata.get('License') or d.metadata.get_all('Classifier',[])}
 for d in sorted(m.distributions(),key=lambda d:d.metadata['Name'].lower())],indent=2))
"""
    (destination/'kanban-python-manifest.json').write_text(output(interpreter, '-I', '-c', inventory, env=env)+'\n')
    (destination/'kanban-node-manifest.json').write_text(json.dumps(licenses, indent=2)+'\n')
    if any(digest(target/name) != value for name, value in hashes.items()):
        raise RuntimeError('An original Kanban source file changed during preparation')
    html = server/'dist/app/board.html'
    manifest = {'sourceFiles': hashes, 'unchanged': True, 'htmlBytes': html.stat().st_size,
                'htmlSha256': digest(html), 'wheels': {p.name: digest(p) for p in extra},
                'python': str(interpreter), 'node': str(node)}
    (destination/'kanban-manifest.json').write_text(json.dumps(manifest, indent=2)+'\n')
    return [destination/'kanban-manifest.json', destination/'kanban-python-manifest.json',
            destination/'kanban-node-manifest.json', *sorted((server/'dist').rglob('*.js')), html]
