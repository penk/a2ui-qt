#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
# SPDX-License-Identifier: Apache-2.0
"""Normalize captured SDK output without mixing in adversarial mutations."""
import hashlib
import json
from pathlib import Path
import re


class Sanitizer:
    def __init__(self):
        self.ids = {}

    def text(self, value):
        def identity(match):
            token = match[0]
            return self.ids.setdefault(token, f'id{len(self.ids)+1}')
        value = re.sub(r'\b[0-9a-f]{8}(?:-[0-9a-f]{4}){3}-[0-9a-f]{12}\b|\b[0-9a-f]{32}\b', identity, value, flags=re.I)
        value = re.sub(r'(127\.0\.0\.1|localhost):[0-9]+', r'\1:8000', value)
        value = re.sub(r'(?im)^(date: )[^\r\n]+', r'\1Thu, 01 Jan 1970 00:00:00 GMT', value)
        return re.sub(r'\b\d{4}-\d\d-\d\dT\d\d:\d\d:\d\d(?:\.\d+)?(?:Z|[+-]\d\d:\d\d)', '1970-01-01T00:00:00Z', value)

    def value(self, item):
        if isinstance(item, dict):
            return {k: 0 if k in ('monotonic', 'timestamp') else self.value(v) for k, v in item.items()}
        if isinstance(item, list):
            return [self.value(v) for v in item]
        if isinstance(item, str):
            return self.text(item)
        return item


def http_body(data, allow_partial=False):
    """Remove HTTP framing, retaining complete captured SSE bytes verbatim."""
    headers, separator, body = data.partition(b'\r\n\r\n')
    if not separator:
        return '', b''
    content_type = ''
    for line in headers.split(b'\r\n')[1:]:
        key, _, value = line.partition(b':')
        if key.lower() == b'content-type':
            content_type = value.strip().split(b';', 1)[0].decode('ascii')
    if b'transfer-encoding: chunked' in headers.lower():
        chunks = bytearray()
        while body:
            size, sep, body = body.partition(b'\r\n')
            if not sep:
                if allow_partial:
                    return content_type, bytes(chunks)
                raise ValueError('Truncated chunk header')
            count = int(size.split(b';', 1)[0], 16)
            if not count:
                return content_type, bytes(chunks)
            if len(body) < count+2 or body[count:count+2] != b'\r\n':
                if allow_partial:
                    return content_type, bytes(chunks)
                raise ValueError('Truncated chunk body')
            chunks.extend(body[:count])
            body = body[count+2:]
        if allow_partial:
            return content_type, bytes(chunks)
        raise ValueError('Truncated chunked response')
    return content_type, body


def sse_bodies(raw_bytes):
    # Keepalive connections contain several complete HTTP responses.
    # Status lines cannot occur in these fixed fixture payload strings.
    responses = re.split(br'(?=HTTP/1\.[01] [0-9]{3} )', raw_bytes)
    for index, raw in enumerate(filter(None, responses)):
        try:
            mime, body = http_body(raw, allow_partial=True)
        except ValueError:
            continue
        if mime != 'text/event-stream' or b'data:' not in body:
            continue
        if b'event: endpoint' in body:
            # The legacy stream intentionally ends by cancellation.
            # Extract complete message events; omit its opaque endpoint.
            end = 0
            selected = []
            for boundary in re.finditer(br'\r\n\r\n|\n\n|\r\r', body):
                event = body[end:boundary.end()]
                end = boundary.end()
                if b'data:' in event and b'event: endpoint' not in event:
                    selected.append(event)
            body = b''.join(selected)
        if not body:
            continue
        yield index, body


def capture(results, prepared, destination):
    destination.mkdir(parents=True, exist_ok=True)
    previous = destination/'sources.json'
    if previous.exists():
        for name in json.loads(previous.read_text())['files']:
            path = destination/name
            if not path.resolve().is_relative_to(destination.resolve()):
                raise ValueError('Previous fixture manifest escapes its output directory')
            path.unlink(missing_ok=True)
    manifest = json.loads((prepared/'build-manifest.json').read_text())
    rows = []
    for directory in sorted(results.iterdir()):
        if not directory.is_dir():
            continue
        result = json.loads((directory/'result.json').read_text())  # A failed row cannot be captured as passing.
        if result['preparationSha256'] != hashlib.sha256((prepared/'build-manifest.json').read_bytes()).hexdigest():
            raise ValueError('Workflow and preparation manifests differ')
        normalize = Sanitizer()
        target = destination/directory.name
        target.mkdir(exist_ok=True)
        # RPC traces retain original SDK JSON spelling alongside parsed objects.
        exchanges = [normalize.value(json.loads(line)) for line in (directory/'wire.jsonl').read_text().splitlines()]
        (target/'rpc.json').write_text(json.dumps(exchanges, indent=2, ensure_ascii=False)+'\n')
        if (directory/'server.jsonl').exists():
            receipts = [normalize.value(json.loads(line)) for line in (directory/'server.jsonl').read_text().splitlines()]
            (target/'server.json').write_text(json.dumps(receipts, indent=2, ensure_ascii=False)+'\n')
        sse = []
        for path in sorted((directory/'http').glob('*-response.http')):
            for index, body in sse_bodies(path.read_bytes()):
                name = path.stem+f'-{index}.sse'
                (target/name).write_bytes(normalize.text(body.decode()).encode())
                sse.append(name)
        rows.append({**result, 'directory': directory.name, 'sse': sse})
    expected = 22
    if len(rows) != expected:
        raise ValueError(f'Expected {expected} workflow rows, found {len(rows)}')
    source = {'a2ui': manifest['source'], 'runtimes': manifest['runtimes'], 'locks': manifest['locks'],
              'wheels': manifest['wheels'], 'fixtures': manifest['fixtures'], 'peerFiles': manifest['peerFiles'],
              'normalization': ['Consistent UUID/opaque session IDs', 'Loopback ports 8000', 'HTTP dates and timestamps fixed',
                                'HTTP chunk framing removed for complete SSE events; opaque legacy endpoint event omitted; raw bytes remain in build results'],
              'provenance': 'Unmodified official SDK libraries running the authored native fixture servers and frozen upstream samples',
              'rows': rows}
    license_text = 'SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>\nSPDX-License-Identifier: Apache-2.0\n'
    for path in [*destination.rglob('*.json'), *destination.rglob('*.sse'), destination/'sources.json']:
        Path(str(path)+'.license').write_text(license_text)
    source['files'] = {str(p.relative_to(destination)): hashlib.sha256(p.read_bytes()).hexdigest()
                       for p in sorted(destination.rglob('*')) if p.is_file() and p.name != 'sources.json'}
    (destination/'sources.json').write_text(json.dumps(source, indent=2, ensure_ascii=False)+'\n')
