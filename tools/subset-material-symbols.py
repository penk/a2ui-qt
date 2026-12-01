# SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
# SPDX-License-Identifier: Apache-2.0

# /// script
# requires-python = ">=3.10"
# dependencies = ["fonttools==4.61.1"]
# ///
"""Reproduce the 59 catalog-name subset. Run with uv --no-project; caches in build/."""
import argparse
import hashlib
import json
import pathlib
import re
import urllib.request
from fontTools.ttLib import TTFont
from fontTools.varLib.instancer import instantiateVariableFont
from fontTools import subset

PIN = '10ecc14790612ca8fd164e3f4ffe9c16fc50d5b7'
BASE = 'https://raw.githubusercontent.com/google/material-design-icons/' + PIN + '/'
SOURCES = {
    'source.ttf': ('variablefont/MaterialSymbolsOutlined%5BFILL,GRAD,opsz,wght%5D.ttf', 'f7837ba8573d9a7a74931618ced8307bc81f96d49af296bf6c8052c772ed5282'),
    'codepoints': ('variablefont/MaterialSymbolsOutlined%5BFILL,GRAD,opsz,wght%5D.codepoints', 'a7404d9e5a1b63f496cf05ace45d386075886b5a7f123fba9f29527cb6006fde'),
    'LICENSE': ('LICENSE', '58d1e17ffe5109a7ae296caafcadfdbe6a7d176f0bc4ab01e12a689b0499d8bd'),
}
ROOT = pathlib.Path(__file__).resolve().parents[1]
p = argparse.ArgumentParser()
p.add_argument('--build-dir', type=pathlib.Path, default=ROOT/'build-b1')
a = p.parse_args()
cache = a.build_dir.resolve()/'font-source'
assert cache.is_relative_to(ROOT/'build-b1') or 'build' in a.build_dir.name
cache.mkdir(parents=True, exist_ok=True)
for name, (path, sha) in SOURCES.items():
    dest = cache/name
    if not dest.exists():
        dest.write_bytes(urllib.request.urlopen(BASE+path).read())
    assert hashlib.sha256(dest.read_bytes()).hexdigest() == sha, name
names = json.loads((ROOT/'third_party/a2ui/catalogs/basic/v1/catalog.json').read_text())['components']['Icon']['properties']['name']['oneOf'][0]['enum']
points = dict(line.split() for line in (cache/'codepoints').read_text().splitlines())
# Catalog uses toolkit-neutral spellings for these three symbols.
aliases = {'favorite_off': 'favorite', 'play': 'play_arrow', 'rewind': 'fast_rewind', 'star_off': 'star_border'}
font = TTFont(cache/'source.ttf', recalcTimestamp=False)
font = instantiateVariableFont(font, {'FILL': 0, 'GRAD': 0, 'opsz': 24, 'wght': 400}, inplace=True)
cmap = font.getBestCmap()
mapping = {}
for i, name in enumerate(names):
    snake = re.sub(r'([A-Z])', lambda m: '_'+m[1].lower(), name)
    mapping[name] = (0xE000+i, cmap[int(points[aliases.get(snake, snake)], 16)])
options = subset.Options()
options.layout_features = []
options.recalc_timestamp = False
sub = subset.Subsetter(options=options)
sub.populate(glyphs={v[1] for v in mapping.values()})
sub.subset(font)
for table in font['cmap'].tables:
    if table.isUnicode(): table.cmap = {v[0]: v[1] for v in mapping.values()}
# Avoid family collisions with a host's full Material Symbols installation.
for entry in font['name'].names:
    if entry.nameID in (1, 3, 4, 6): entry.string = 'A2UI Material Symbols'.encode(entry.getEncoding())
out = ROOT/'src/quick/catalog/basic/fonts'
out.mkdir(exist_ok=True)
font.save(out/'MaterialSymbolsSubset.ttf')
(out/'LICENSE').write_bytes((cache/'LICENSE').read_bytes())
(out/'names.json').write_text(json.dumps({k: hex(v[0]) for k,v in mapping.items()}, indent=2)+'\n')
# Explicit map prevents accepting additional font aliases from untrusted data.
qml = 'pragma Singleton\nimport QtQuick\nQtObject {\n    readonly property var glyphs: '+json.dumps({k: chr(v[0]) for k,v in mapping.items()}, indent=4)+'\n}\n'
(ROOT/'src/quick/catalog/basic/Symbols.qml').write_text(qml)
print('Subset SHA256:', hashlib.sha256((out/'MaterialSymbolsSubset.ttf').read_bytes()).hexdigest())
print('Catalog names:', len(mapping))
