# SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
# SPDX-License-Identifier: Apache-2.0

"""Exercise the deliverable in fresh, external trees; retain full command output."""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

p = argparse.ArgumentParser()
for key in ('source', 'build', 'config', 'shared', 'sanitize', 'qt-dir', 'compiler', 'libdir', 'includedir', 'generator', 'version'):
    p.add_argument('--' + key, required=True)
a = p.parse_args()
source, build = Path(a.source), Path(a.build)
major, minor = map(int, a.version.split('.')[:2])
request_version = f'{major}.{minor}'
next_minor_version = f'{major}.{minor + 1}'
env = os.environ.copy()
# Do not let a developer's QML/loader paths conceal an incomplete package.
for key in ('QML_IMPORT_PATH', 'QML2_IMPORT_PATH', 'LD_LIBRARY_PATH', 'DYLD_LIBRARY_PATH'):
    env.pop(key, None)
env.update(QT_QPA_PLATFORM='offscreen', QT_QUICK_CONTROLS_STYLE='Basic', QT_QUICK_BACKEND='software')

def run(*args, expected=0, extra_env=None, timeout=None):
    print('+', *map(str, args), flush=True)
    result = subprocess.run(list(map(str, args)), env=extra_env or env,
                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, timeout=timeout)
    print(result.stdout, end='', flush=True)
    if (expected == 0 and result.returncode != 0) or (expected != 0 and result.returncode == 0):
        raise RuntimeError(f'Unexpected exit {result.returncode}: {args}')
    return result.stdout

with tempfile.TemporaryDirectory(prefix='a2ui package ') as tmp:
    work = Path(tmp)
    prefix = work / 'original sdk'
    install = ('cmake', '--install', build, '--config', a.config)
    run(*install, '--prefix', prefix)
    run(*install, '--prefix', prefix)  # idempotent install
    moved = work / 'relocated sdk'
    prefix.rename(moved)
    for path in moved.rglob('*'):
        if path.is_file() and not path.is_symlink():
            data = path.read_bytes()
            if b'\0' not in data:  # every installed text file, including licenses
                for forbidden in (str(source), str(build), str(prefix)):
                    if forbidden.encode() in data:
                        raise RuntimeError(f'Nonrelocatable text: {path}: {forbidden}')
    consumer = work / 'consumer'
    shutil.copytree(source / 'tests/package/consumer', consumer)
    common = ['-G', a.generator, f'-DQt6_DIR={a.qt_dir}', f'-DCMAKE_CXX_COMPILER={a.compiler}', f'-DCMAKE_BUILD_TYPE={a.config}', f'-DBUILD_SHARED_LIBS={a.shared}']
    multi = 'Multi-Config' in a.generator
    def binary(tree, name):
        return tree / a.config / name if multi else tree / name
    def configure(name, *options, expected=0):
        target = work / name
        output = run('cmake', '-S', consumer, '-B', target, *common,
                     f'-DREQUEST_VERSION={request_version}', *options, expected=expected)
        return target, output
    core, _ = configure('core-build', f'-DCMAKE_PREFIX_PATH={moved}')
    run('cmake', '--build', core, '--config', a.config, '-j', '3')
    run(binary(core, 'core'))
    if shutil.which('ldd'):
        linked = run('ldd', binary(core, 'core'))
        if any(name in linked for name in ('Qt6Gui', 'Qt6Qml', 'Qt6Quick')):
            raise RuntimeError('Core dynamically links GUI/QML')
    elif shutil.which('otool'):
        linked = run('otool', '-L', binary(core, 'core'))
        if any(name in linked for name in ('QtGui', 'QtQml', 'QtQuick')):
            raise RuntimeError('Core dynamically links GUI/QML')
    has_mcp = (moved / a.libdir / 'cmake/A2ui/A2uiMcpQuickTargets.cmake').exists()
    if not has_mcp:
        _, unavailable = configure('unbuilt-McpQuick', f'-DCMAKE_PREFIX_PATH={moved}', '-DREQUEST_COMPONENTS=McpQuick', '-DNEGATIVE=ON', expected=1)
        if 'A2ui component was not built: McpQuick' not in unavailable:
            raise RuntimeError('Unbuilt McpQuick did not have a useful diagnostic')
    has_data = (moved / a.libdir / 'cmake/A2ui/A2uiDataTargets.cmake').exists()
    has_graphs = (moved / a.libdir / 'cmake/A2ui/A2uiDataGraphsTargets.cmake').exists()
    if not has_graphs:
        _, unavailable = configure('unbuilt-DataGraphs', f'-DCMAKE_PREFIX_PATH={moved}',
                                   '-DREQUEST_COMPONENTS=DataGraphs', '-DNEGATIVE=ON', expected=1)
        if 'A2ui component was not built: DataGraphs' not in unavailable:
            raise RuntimeError('Unbuilt DataGraphs did not have a useful diagnostic')
    for component in ('Contract', 'Basic', 'Transport') + (('McpQuick',) if has_mcp else ()) + (('Data',) if has_data else ()) + (('DataGraphs',) if has_graphs else ()):
        # Also prove individual component dependency closure can be loaded.
        configure('component-' + component, f'-DCMAKE_PREFIX_PATH={moved}',
                  f'-DREQUEST_COMPONENTS={component}', '-DNEGATIVE=ON')
    _, unknown = configure('unknown', f'-DCMAKE_PREFIX_PATH={moved}',
                           '-DREQUEST_COMPONENTS=Typo', '-DNEGATIVE=ON', expected=1)
    if 'Unknown A2ui component: Typo' not in unknown:
        raise RuntimeError('Unknown component did not have a useful diagnostic')
    configure('version', f'-DCMAKE_PREFIX_PATH={moved}', f'-DREQUEST_VERSION={next_minor_version}',
              '-DNEGATIVE=ON', expected=1)
    _, missing = configure('missing-qt', f'-DCMAKE_PREFIX_PATH={moved}',
                           '-DREQUEST_COMPONENTS=Quick', '-DNEGATIVE=ON',
                           '-DCMAKE_DISABLE_FIND_PACKAGE_Qt6Quick=ON', expected=1)
    if 'Qt6Quick' not in missing:
        raise RuntimeError('Missing Qt dependency did not have a useful diagnostic')
    app_origin = '@loader_path' if os.uname().sysname == 'Darwin' else '$ORIGIN'
    # Qt remains an external prerequisite; retain this kit's framework/library
    # search path while keeping the A2UI part relative to the application.
    qt_libraries = Path(a.qt_dir).resolve().parent.parent
    app_rpath = f'{app_origin}/../{a.libdir};{qt_libraries}'
    full, _ = configure('full-build', f'-DCMAKE_PREFIX_PATH={moved}',
                        '-DREQUEST_COMPONENTS=Core;Quick;Transport' + (';Mcp;McpQuick' if has_mcp else '') + (';Data' if has_data else '') + (';DataGraphs' if has_graphs else ''), '-DWITH_QUICK=ON',
                        f'-DWITH_MCP={"ON" if has_mcp else "OFF"}', f'-DWITH_DATA={"ON" if has_data else "OFF"}', f'-DWITH_GRAPHS={"ON" if has_graphs else "OFF"}',
                        f'-DHEADER_ROOT={moved / a.includedir / "a2ui-qt"}',
                        '-DCMAKE_BUILD_WITH_INSTALL_RPATH=ON',
                        f'-DCMAKE_INSTALL_RPATH={app_rpath}')
    run('cmake', '--build', full, '--config', a.config, '-j', '3')
    run('cmake', '--build', full, '--target', 'quick-qml_qmllint', 'package-lint', '--config', a.config, '-j', '3')
    (moved / 'bin').mkdir(exist_ok=True)
    programs = ('core', 'quick-qml', 'quick-cpp', 'transport') + (('mcpquick-package',) if has_mcp else ()) + (('data-package',) if has_data else ()) + (('graphs-package',) if has_graphs else ())
    for name in programs:
        shutil.copy2(binary(full, name), moved / 'bin' / name)
        run(moved / 'bin' / name)
    # The README example, built exactly as documented.
    hello = work / 'hello-build'
    run('cmake', '-S', source / 'examples/hello', '-B', hello, *common,
        f'-DCMAKE_PREFIX_PATH={moved}')
    run('cmake', '--build', hello, '--config', a.config, '-j', '3')
    run('cmake', '--build', hello, '--target', 'hello_qmllint', '--config', a.config, '-j', '3')
    # Compile the real hello entry point without its root module. It must exit.
    absent = work / 'hello-no-module'
    absent.mkdir()
    (absent / 'CMakeLists.txt').write_text(f'''cmake_minimum_required(VERSION 3.24)
project(HelloMissingRoot LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 20)
find_package(A2ui REQUIRED COMPONENTS Quick)
add_executable(hello-missing-root "{source}/examples/hello/main.cpp")
target_link_libraries(hello-missing-root PRIVATE A2ui::Quick)
''')
    absent_build = work / 'hello-no-module-build'
    run('cmake', '-S', absent, '-B', absent_build, *common, f'-DCMAKE_PREFIX_PATH={moved}')
    run('cmake', '--build', absent_build, '--config', a.config, '-j', '3')
    run(binary(absent_build, 'hello-missing-root'), expected=1, timeout=10)
    # Runtime alone at the prebuilt app's prefix, with the full prefix hidden.
    runtime = work / 'runtime'
    run(*install, '--prefix', runtime, '--component', 'Runtime')
    shutil.copytree(moved / 'bin', runtime / 'bin', dirs_exist_ok=True)
    moved.rename(work / 'hidden')
    for name in programs:
        run(runtime / 'bin' / name)
    (work / 'hidden').rename(moved)
    destenv = env | {'DESTDIR': str(work / 'destdir')}
    run(*install, '--prefix', '/usr', extra_env=destenv)
    if not (work / 'destdir/usr' / a.libdir / 'cmake/A2ui/A2uiConfig.cmake').exists():
        raise RuntimeError('DESTDIR install missing package config')
    sub, _ = configure('subdirectory-build', f'-DA2UI_SOURCE={source}', '-DWITH_QUICK=ON', f'-DWITH_MCP={"ON" if has_mcp else "OFF"}', f'-DWITH_DATA={"ON" if has_data else "OFF"}', f'-DWITH_GRAPHS={"ON" if has_graphs else "OFF"}', f'-DA2UI_WITH_MCP={"ON" if has_mcp else "OFF"}', f'-DA2UI_WITH_DATA={"ON" if has_data else "OFF"}', f'-DA2UI_WITH_GRAPHS={"ON" if has_graphs else "OFF"}', f'-DA2UI_SANITIZE={a.sanitize}')
    run('cmake', '--build', sub, '--config', a.config, '-j', '3')
    run('cmake', '--build', sub, '--target', 'quick-qml_qmllint', 'package-lint', '--config', a.config, '-j', '3')
    for name in programs:
        run(binary(sub, name))
print('PASS: moved install, Runtime-only, DESTDIR, headers, components, version, Core linkage, QML/C++ hosts, JSONL, subdirectory')
