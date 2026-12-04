#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
# SPDX-License-Identifier: Apache-2.0
"""Keep raw SDK exchanges beside deterministic codec fixtures."""
import argparse
import json
from pathlib import Path
import re
import shutil


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--workflow-results', type=Path, required=True)
    parser.add_argument('--extra-captures', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    root = args.output
    raw = root / 'raw'
    raw.mkdir(parents=True, exist_ok=True)
    rows = []
    for runtime in ('python', 'js'):
        for wire in ('1.0', '0.3'):
            label = f'{runtime}-{wire}'
            tokens = {}

            def sanitize(text):
                text = re.sub(r'[0-9a-f]{8}(?:-[0-9a-f]{4}){3}-[0-9a-f]{12}',
                              lambda m: tokens.setdefault(m[0], f'id{len(tokens) + 1}'), text)
                return re.sub(r'127\.0\.0\.1:[0-9]+', '127.0.0.1:8000', text)

            def save(name, value):
                name = label + '-' + name
                (root / name).write_bytes(sanitize(value).encode())
                return name

            def add(name, body, request, context, mime):
                if not body.strip():
                    return
                if mime == 'card':
                    rows.append({'file': save(name + '.json', body), 'wire': wire, 'kind': 'card', 'sdk': runtime})
                    return
                request = json.loads(sanitize(request))
                rpc = request['id']
                control = request['method'] in ('GetTask', 'CancelTask', 'tasks/get', 'tasks/cancel')
                if mime == 'sse':
                    name = save(name + '.sse', body)
                    events = [json.loads(line[5:].strip()) for line in sanitize(body).splitlines() if line.startswith('data:')]
                else:
                    name = save(name + '.json', body)
                    events = [json.loads(sanitize(body))]
                texts = envelopes = 0
                complete = False
                error = None
                for reply in events:
                    if 'error' in reply:
                        error = reply['error']['code']
                        continue
                    result = reply['result']
                    if wire == '1.0' and not control:
                        kind, result = next(iter(result.items()))
                    else:
                        kind = result.get('kind', 'task')
                    state = result.get('status', {}).get('state', '')
                    if state:
                        complete = state in ('TASK_STATE_COMPLETED', 'TASK_STATE_FAILED', 'TASK_STATE_CANCELED', 'TASK_STATE_REJECTED',
                                             'TASK_STATE_AUTH_REQUIRED', 'TASK_STATE_INPUT_REQUIRED', 'completed', 'failed', 'canceled', 'rejected', 'input-required') or result.get('final', False)
                    msg = result if kind == 'message' else result.get('status', {}).get('message', {})
                    if kind == 'message' and msg.get('role') in ('agent', 'ROLE_AGENT'):
                        complete = True
                    if not control and msg.get('role') in ('agent', 'ROLE_AGENT'):
                        for part in msg.get('parts', []):
                            texts += 'text' in part
                            mime_type = part.get('mediaType', part.get('metadata', {}).get('mimeType'))
                            if mime_type == 'application/a2ui+json':
                                payload = part['data']
                                envelopes += len(payload) if isinstance(payload, list) else 1
                rows.append({'file': name, 'wire': wire, 'sdk': runtime, 'kind': 'sse' if mime == 'sse' else 'json',
                             'rpcId': rpc, 'contextId': sanitize(context), 'control': control, 'events': len(events),
                             'texts': texts, 'envelopes': envelopes, 'complete': complete, 'error': error})

            workflow = args.workflow_results / (label + '-advertised.json')
            shutil.copyfile(workflow, raw / (label + '-workflow.json'))
            shutil.copyfile(workflow.with_suffix('.log'), raw / (label + '-workflow.log'))
            context = ''
            for i, exchange in enumerate(json.loads(workflow.read_text())['exchanges']):
                request = exchange['request'].split('\r\n\r\n', 1)[-1]
                headers, _, body = exchange['response'].partition('\r\n\r\n')
                if not headers:
                    continue
                if exchange['request'].startswith('GET '):
                    add(f'workflow-{i}', body, '{}', context, 'card')
                else:
                    msg = json.loads(request).get('params', {}).get('message', {})
                    context = msg.get('contextId', context)
                    add(f'workflow-{i}', body, request, context, 'sse' if 'text/event-stream' in headers else 'json')
            extra = args.extra_captures / (label + '.json')
            shutil.copyfile(extra, raw / (label + '.json'))
            shutil.copyfile(extra.with_suffix('.log'), raw / (label + '.log'))
            for i, exchange in enumerate(json.loads(extra.read_text())):
                request = exchange['requestBody']
                context = json.loads(request).get('params', {}).get('message', {}).get('contextId', 'c') if request else 'c'
                add(f'extra-{i}', exchange['responseBody'], request or '{}', context,
                    'card' if exchange['method'] == 'GET' else 'sse' if request and json.loads(request)['id'] == 'values' else 'json')
    manifest = {'pythonSdk': '1.4.0', 'jsSdk': '1.3.0', 'a2uiHelper': '0.5.0',
        'helperCommit': 'cb1cadc248e1f9d36a6f23ff374106dac30d26e5',
        'changes': ['UUIDs replaced consistently by short IDs', 'Loopback ports replaced by 8000', 'HTTP framing omitted from codec fixtures; retained in raw exchanges'],
        'notes': ['Both compatibility adapters emit final:false at input-required followed by EOF',
                  'The Value captures show both SDKs rounding 9007199254740993 to 9007199254740992 before it reaches Qt',
                  'The working-task disconnect is injected by RecordingProxy; SDK task status observation uses the real handler'],
        'entities': rows}
    (root / 'sources.json').write_text(json.dumps(manifest, indent=2) + '\n')


if __name__ == '__main__':
    main()
