# SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
# SPDX-License-Identifier: Apache-2.0

"""Conservative source-level layer guard; no third-party Python dependencies."""
import argparse
from pathlib import Path
import re
import sys

# Preserve newlines for diagnostics. String literals must remain for import paths.
COMMENT = re.compile(r'/\*.*?\*/|//[^\n]*', re.S)
INCLUDE = re.compile(r'^\s*#\s*(?:include|import)\s*[<"]([^>"\n]+)[>"]', re.M)
QML_IMPORT = re.compile(r'^\s*import\s+([^\s;]+)', re.M)
QT_GUI = re.compile(r'^(?:Qt(?:Gui|Quick\w*|Qml\w*)(?:/|$)|Q(?:Gui\w*|Quick\w*|Qml\w*|Color|Font\w*|Image\w*|Pixmap|Painter\w*|Window|Screen|Surface\w*|Vector\w*|Matrix\w*|Quaternion|Transform|Icon|Brush|Pen|Polygon\w*|Region|Gradient\w*|Cursor|Key\w*|Mouse\w*|Touch\w*|EventPoint|StandardItem\w*|Action\w*|Clipboard|Accessible\w*|OpenGL\w*|Rhi\w*)(?:\.h)?$|q(?:gui|quick|qml|color|font|image|pixmap|painter|window|screen|surface|vector|matrix|quaternion|transform|icon|brush|pen|polygon|region|gradient|cursor|key|mouse|touch|eventpoint|standarditem|action|clipboard|accessible|opengl|rhi)\w*\.h$)', re.I)


def check(root, qt_headers=None, module_headers=()):
    forbidden = set()
    if qt_headers:
        for module in ("QtGui", "QtQml", "QtQuick"):
            directory = qt_headers / module
            if directory.exists():
                forbidden.update(p.name for p in directory.rglob("*") if p.is_file())
    for directory in module_headers:
        forbidden.update(p.name for p in directory.rglob("*") if p.is_file())
    errors = []
    sources = [p for directory in ('src', 'tools', 'tests') for p in (root / directory).rglob('*')]
    core_value_headers = {p.name for group in ('datamodel', 'expressions') for p in (root / 'src/core' / group).rglob('*') if p.is_file()}
    project_headers = {p.name: p for p in (root / 'src').rglob('*') if p.suffix in {'.h', '.hpp'}}
    for path in sorted(sources):
        if path.suffix not in {'.h', '.hpp', '.cpp', '.cc', '.cxx', '.qml', '.js', '.mjs'}:
            continue
        rel = path.relative_to(root).as_posix()
        code = COMMENT.sub(lambda m: '\n' * m[0].count('\n'), path.read_text())
        def fail(message):
            errors.append(f'{rel}: {message}')
        includes = INCLUDE.findall(code)
        for dependency in includes + QML_IMPORT.findall(code):
            if dependency.startswith('QtCharts'):
                fail(f'Qt Charts is not supported: {dependency}')
            if dependency.startswith('QtGraphs') and not rel.startswith('src/quick/catalog/data/graphs/'):
                fail(f'Graphs dependency outside its backend: {dependency}')
        for header in includes:
            normalized = header.replace('\\', '/')
            if 'private' in normalized.split('/') or re.search(r'_p(?:_p)?\.h$', normalized):
                fail(f'private API header: {header}')
            if rel.startswith('src/core/') and (QT_GUI.match(header) or Path(header).name in forbidden or (header.startswith("Qt") and not header.startswith(("QtCore/", "QtCore")))):
                fail(f'Core must use QtCore only: {header}')
            resolved = (path.parent / header).resolve().as_posix()
            if rel.startswith('src/quick/') and (Path(header).name in core_value_headers or re.search(r'(?:^|/)(?:core/)?(?:datamodel|expressions)/', normalized) or re.search(r'/core/(?:datamodel|expressions)/', resolved)):
                fail(f'Quick must consume the Node API: {header}')
        if re.match(r'src/core/(datamodel|expressions|catalog|validation)/', rel) and re.search(r'\b(?:QObject|Q_OBJECT)\b', code):
            fail('value layer must not use QObject/Q_OBJECT')
        if re.match(r'src/quick/(surface|nodes|binding)/', rel) and re.search(r'catalog\s*[/.:]+\s*(?:basic|data)|A2UI\.(?:Basic|Data)', code, re.I):
            fail('surface/nodes/binding must not reference component catalogs')
        if rel.startswith('src/quick/catalog/'):
            for dependency in includes + QML_IMPORT.findall(code):
                dep = dependency.strip('"\'')
                resolved = (path.parent / dep).resolve()
                if not resolved.exists() and Path(dep).name in project_headers:
                    resolved = project_headers[Path(dep).name].resolve()
                in_src = resolved.is_relative_to((root / 'src').resolve())
                in_contract = resolved.is_relative_to((root / 'src/quick/contract').resolve())
                # Qt and standard library imports are fine. Project dependencies
                # (including other catalog implementations) require the contract.
                project = (in_src and (resolved.exists() or dep.startswith('.'))) or bool(re.search(r'(?:a2ui|(?:^|/)(?:core|quick|surface|nodes|binding|registry|policy|catalog)/)', dep, re.I))
                contract = in_contract or dep in {'A2UI.Contract', 'a2ui/quick/contract'} or dep.startswith(('contract/', 'a2ui/quick/contract/'))
                own_directory = path.parent.resolve()
                own = rel.startswith('src/quick/catalog/data/') and (
                    (resolved.parent == own_directory and resolved.exists())
                    or dep == ('A2UI.Data.Graphs' if '/graphs/' in rel else 'A2UI.Data')
                    or dep == 'a2uidata_export.h')
                if path.suffix == '.qml' and rel.startswith('src/quick/catalog/data/'):
                    allowed = {'QtQuick', 'QtQuick.Controls', 'QtQuick.Layouts',
                               'QtQuick.Shapes', 'A2UI.Contract',
                               'A2UI.Data.Graphs' if '/graphs/' in rel else 'A2UI.Data'}
                    if '/graphs/' in rel:
                        allowed.add('QtGraphs')
                    if dep not in allowed:
                        fail(f'Data component import is not allowed: {dependency}')
                if project and not contract and not own:
                    fail(f'component implementation may import only contract: {dependency}')
    return errors


def main():
    parser = argparse.ArgumentParser(__doc__)
    parser.add_argument('--root', type=Path, required=True)
    parser.add_argument('--qt-headers', type=Path)
    parser.add_argument('--qt-module-headers', type=Path, action='append', default=[])
    args = parser.parse_args()
    errors = check(args.root.resolve(), args.qt_headers, args.qt_module_headers)
    print('\n'.join(errors) if errors else 'Layer rules: OK')
    return bool(errors)


if __name__ == '__main__':
    sys.exit(main())
