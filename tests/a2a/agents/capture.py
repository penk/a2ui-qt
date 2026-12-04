#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
# SPDX-License-Identifier: Apache-2.0
"""Capture real SDK card, typed-error and Value responses in both dialects."""
import argparse
import http.client
import json
from pathlib import Path
import socket
import subprocess
import time

ROOT = Path(__file__).resolve().parent


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--python', required=True)
    parser.add_argument('--node', required=True)
    parser.add_argument('--js-dir', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    for runtime in ('python', 'js'):
        for wire in ('1.0', '0.3'):
            with socket.socket() as reserve:
                reserve.bind(('127.0.0.1', 0))
                port = reserve.getsockname()[1]
            command = [args.python, str(ROOT / 'python_agent.py')] if runtime == 'python' else [args.node, str(args.js_dir / 'js_agent.mjs')]
            label = f'{runtime}-{wire}'
            with (args.output / (label + '.log')).open('wb') as log:
                agent = subprocess.Popen([*command, '--port', str(port), '--wire', wire], stdout=log, stderr=log)
                exchanges = []
                try:
                    deadline = time.monotonic() + 10
                    while True:
                        if agent.poll() is not None:
                            raise RuntimeError(f'{label} exited with {agent.returncode}')
                        try:
                            with socket.create_connection(('127.0.0.1', port), timeout=.1):
                                break
                        except OSError:
                            if time.monotonic() > deadline:
                                raise TimeoutError(label)
                            time.sleep(.025)

                    def request(method, path, body=None, version=wire):
                        connection = http.client.HTTPConnection('127.0.0.1', port, timeout=5)
                        headers = {'A2A-Version': version, 'Accept-Encoding': 'identity'}
                        if body is not None:
                            headers['Content-Type'] = 'application/json'
                            body = json.dumps(body, separators=(',', ':'), ensure_ascii=False).encode()
                        connection.request(method, path, body=body, headers=headers)
                        response = connection.getresponse()
                        data = response.read().decode()
                        exchanges.append({'method': method, 'path': path, 'headers': headers,
                            'requestBody': body.decode() if body else '', 'status': response.status,
                            'responseHeaders': response.getheaders(), 'responseBody': data})
                        connection.close()
                        return data

                    request('GET', '/.well-known/agent-card.json')
                    # JS card handling depends on this header. Preserve both shapes.
                    if runtime == 'js' and wire == '0.3':
                        request('GET', '/.well-known/agent-card.json', version='1.0')
                    request('POST', '/rpc', {'jsonrpc': '2.0', 'id': 'missing',
                        'method': 'GetTask' if wire == '1.0' else 'tasks/get',
                        'params': {'id': 'missing-task', **({'tenant': 'qt-test'} if wire == '1.0' else {})}})
                    if wire == '1.0':
                        request('POST', '/rpc', {'jsonrpc': '2.0', 'id': 'values', 'method': 'SendStreamingMessage',
                            'params': {'tenant': 'qt-test', 'message': {'messageId': 'input-values',
                                'contextId': 'values-context', 'role': 'ROLE_USER', 'parts': [{'text': 'values'}]}}})
                finally:
                    agent.terminate()
                    try:
                        agent.wait(timeout=3)
                    except subprocess.TimeoutExpired:
                        agent.kill()
                        agent.wait()
                (args.output / (label + '.json')).write_text(json.dumps(exchanges, indent=2, ensure_ascii=False) + '\n')
                print(label, len(exchanges), 'exchanges', flush=True)


if __name__ == '__main__':
    main()
