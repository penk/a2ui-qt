#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
# SPDX-License-Identifier: Apache-2.0
"""Preparation and fixture sanitation gates; standard library only."""
import hashlib
import io
from pathlib import Path
import tarfile
import tempfile
import unittest
from unittest.mock import patch
import prepare
from sanitize import Sanitizer, http_body, sse_bodies


class ToolTests(unittest.TestCase):
    def test_bad_hash_is_rejected_before_extraction(self):
        with tempfile.TemporaryDirectory() as root:
            archive = Path(root)/'archive.tar.gz'
            archive.write_bytes(b'not an archive')
            target = Path(root)/'source'
            with self.assertRaisesRegex(RuntimeError, 'SHA-256 mismatch before extraction'):
                prepare.extract_source(archive, target)
            self.assertFalse(target.exists())

    def test_verified_archive_filters_paths(self):
        with tempfile.TemporaryDirectory() as root:
            archive = Path(root)/'archive.tar.gz'
            prefix = 'a2ui-'+prepare.PINS['a2ui']['revision']+'/'
            with tarfile.open(archive, 'w:gz') as tar:
                for name in ('python/a.py', 'samples/community/mcp/server.py', 'private/secret', '../escape'):
                    member = tarfile.TarInfo(prefix+name)
                    member.size = 4
                    tar.addfile(member, io.BytesIO(b'test'))
            pins = {**prepare.PINS, 'a2ui': {**prepare.PINS['a2ui'], 'sha256': hashlib.sha256(archive.read_bytes()).hexdigest()}}
            target = Path(root)/'source'
            with patch.object(prepare, 'PINS', pins):
                prepare.extract_source(archive, target)
            self.assertEqual((target/'python/a.py').read_bytes(), b'test')
            self.assertTrue((target/'samples/community/mcp/server.py').exists())
            self.assertFalse((target/'private').exists())
            self.assertFalse((Path(root)/'escape').exists())

    def test_ids_keep_request_progress_cancel_relationships(self):
        token = 'ab012345-6789-4abc-8765-123456789abc'
        clean = Sanitizer().value({'id': token+':4', 'progressToken': 'progress:'+token+':4',
            'requestId': token+':4', 'url': 'http://127.0.0.1:53217/mcp', 'monotonic': 123.45,
            'timestamp': '2026-12-05T05:10:01.123Z', 'wire': '2026-07-28', 'surfaceId': 'peer-a', 'value': 102})
        self.assertEqual(clean['id'], clean['requestId'])
        self.assertEqual(clean['progressToken'], 'progress:'+clean['id'])
        self.assertEqual(clean['url'], 'http://127.0.0.1:8000/mcp')
        self.assertEqual(clean['monotonic'], 0)
        self.assertEqual(clean['timestamp'], 0)
        self.assertEqual((clean['wire'], clean['surfaceId'], clean['value']), ('2026-07-28', 'peer-a', 102))

    def test_keepalive_responses_and_legacy_endpoint_selection(self):
        first = b'data: {"id":"one"}\r\n\r\n'
        second = 'data: {"text":"✓"}\n\n'.encode()
        header = b'HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\n\r\n'
        self.assertEqual(list(sse_bodies(header+first+header+second)), [(0, first), (1, second)])
        endpoint = b'event: endpoint\r\ndata: /messages/?session_id=opaque\r\n\r\n'
        self.assertEqual(list(sse_bodies(header+endpoint+first)), [(0, first)])

    def test_http_dates_and_utf8_chunk_boundaries(self):
        body = 'event: message\r\ndata: {"text":"✓"}\r\n\r\n'.encode()
        chunks = b''.join(f'{len(chunk):x}\r\n'.encode()+chunk+b'\r\n' for chunk in (body[:33], body[33:]))+b'0\r\n\r\n'
        raw = b'HTTP/1.1 200 OK\r\nContent-Type: text/event-stream; charset=utf-8\r\nTransfer-Encoding: chunked\r\n\r\n'+chunks
        mime, decoded = http_body(raw)
        self.assertEqual(mime, 'text/event-stream')
        self.assertEqual(decoded, body)
        with self.assertRaisesRegex(ValueError, 'Truncated'):
            http_body(raw[:-8])
        self.assertEqual(Sanitizer().text('Date: Sat, 05 Dec 2026 05:12:34 GMT\r\n'), 'Date: Thu, 01 Jan 1970 00:00:00 GMT\r\n')


if __name__ == '__main__':
    unittest.main()
