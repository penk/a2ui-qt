#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
# SPDX-License-Identifier: Apache-2.0
"""Exercise the locked official TS clients with explicit v2 negotiation modes."""
import argparse
import json
import os
from pathlib import Path
import socket
import subprocess
import time


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--peers', type=Path, required=True)
    parser.add_argument('--node', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    root = args.output.resolve()
    root.mkdir(parents=True, exist_ok=True)
    env = {'PATH': str(args.node.parent)+':/usr/bin:/bin', 'HOME': str(root)}
    manifest = json.loads((args.peers/'build-manifest.json').read_text())
    if subprocess.check_output([args.node, '--version'], env=env, text=True).strip() != manifest['runtimes']['node']:
        raise ValueError('Node version differs from the prepared runtime')
    results = []
    for sdk, wire in (('ts-v1', '2025-11-25'), ('ts-v2', '2025-11-25'), ('ts-v2', '2026-07-28')):
        for mode in ('json', 'sse'):
            label = f'{sdk}-{wire}-{mode}'
            with socket.socket() as reserve:
                reserve.bind(('127.0.0.1', 0))
                port = reserve.getsockname()[1]
            directory = args.peers/sdk
            with (root/(label+'.log')).open('wb') as log:
                server = subprocess.Popen([args.node, directory/'dist/server.js', '--wire', wire, '--transport', mode,
                    '--port', str(port), '--receipt', str(root/(label+'.jsonl'))], env=env, stdout=log, stderr=log)
                try:
                    deadline = time.monotonic()+15
                    while True:
                        if server.poll() is not None:
                            raise RuntimeError(f'{label} exited early')
                        try:
                            with socket.create_connection(('127.0.0.1', port), timeout=.5):
                                break
                        except OSError:
                            if time.monotonic() > deadline:
                                raise TimeoutError(label)
                            time.sleep(.05)
                    response = subprocess.run([args.node, directory/'dist/client.js', f'http://127.0.0.1:{port}/mcp', wire],
                        env=env, check=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=15)
                    value = json.loads(response.stdout)
                    if value['wire'] != wire or len(value['tools']['tools']) != 5 or value['result']['structuredContent'] != {'n': 1}:
                        raise ValueError('Unexpected SDK client response: '+label)
                    if len(value['resource']['contents']) != 1:
                        raise ValueError('Unexpected resource response: '+label)
                    results.append({'peer': sdk, 'wire': value['wire'], 'transport': mode, 'sdk': value['sdk'], 'result': 'passed'})
                    print(json.dumps(results[-1]), flush=True)
                finally:
                    server.terminate()
                    try:
                        server.wait(timeout=5)
                    except subprocess.TimeoutExpired:
                        server.kill()
                        server.wait(timeout=5)
    (root/'results.json').write_text(json.dumps(results, indent=2)+'\n')


if __name__ == '__main__':
    main()
