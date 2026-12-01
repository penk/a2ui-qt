# SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
# SPDX-License-Identifier: Apache-2.0

"""Fetch pinned MIT-licensed optional fixtures into the build tree, at test time."""
import hashlib
from pathlib import Path
import sys
import tarfile
import io
from urllib.request import urlopen

PIN = 'd69537acea93fd7481ad80ff3015d88ab0b13d5a'
SHA = 'a215a946b15f54e493cd91442d7e612d282b6c1a0a5bf7ee3a5fcdb98ec7d91c'
root = Path(sys.argv[1])
archive = root.with_suffix('.tar.gz')
raw = archive.read_bytes() if archive.exists() else urlopen(
    f'https://github.com/json-schema-org/JSON-Schema-Test-Suite/archive/{PIN}.tar.gz').read()
if hashlib.sha256(raw).hexdigest() != SHA:
    raise ValueError('JSON Schema Test Suite SHA256 mismatch')
root.mkdir(parents=True, exist_ok=True)
archive.write_bytes(raw)
with tarfile.open(fileobj=io.BytesIO(raw)) as tar:
    for member in tar.getmembers():
        relative = Path(*Path(member.name).parts[1:])
        if relative.parts and relative.parts[0] == 'validation':
            relative = Path(*relative.parts[1:])
        if '..' in relative.parts or relative.is_absolute():
            raise ValueError('unsafe archive member')
        if member.isfile() and (str(relative).startswith(('tests/draft2020-12/', 'remotes/')) or str(relative) == 'LICENSE'):
            target = root / relative
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_bytes(tar.extractfile(member).read())
print('Pinned MIT-licensed fixtures ready:', root)
