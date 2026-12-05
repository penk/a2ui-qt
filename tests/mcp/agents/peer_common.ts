// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0
import { appendFileSync, readFileSync } from 'node:fs';
import { setTimeout as sleep } from 'node:timers/promises';
import { z } from 'zod';

export const options = Object.fromEntries(process.argv.slice(2).reduce<string[][]>((out, value, i, all) => {
    if (value.startsWith('--')) out.push([value.slice(2), all[i + 1]]);
    return out;
}, []));
if (!['stdio', 'json', 'sse'].includes(options.transport) || !['2025-11-25', '2026-07-28'].includes(options.wire) || !options.receipt)
    throw new Error('Expected transport, wire and receipt');
export const payload = JSON.parse(readFileSync(new URL('../../payload.json', import.meta.url), 'utf8'));
export const record = (event: string, fields: Record<string, unknown> = {}) => {
    appendFileSync(options.receipt, JSON.stringify({ event, sdk: options.sdk, monotonic: Number(process.hrtime.bigint()) / 1e9, ...fields }) + '\n');
};
function result(n: number, error = false) {
    const messages: object[] = [];
    for (const [identity, value] of [['peer-a', n], ['peer-b', n + 100]] as const) {
        for (const [path, item] of [['/value', value], ['/display', 'card ' + value]] as const)
            messages.push({ version: '1.0', updateDataModel: { surfaceId: identity, path, value: item } });
    }
    if (error) messages.unshift({ version: '1.0', createSurface: { surfaceId: 'must-not-appear', catalogId: payload.layout[0].createSurface.catalogId } });
    return { content: [{ type: 'text', text: 'value ✓ ' + n }, { type: 'resource', resource: {
        uri: payload.dataUri, mimeType: payload.mimeType, text: JSON.stringify(messages) } }],
        structuredContent: { n }, _meta: { ui: { resourceUri: payload.actualUri } }, isError: error };
}
// SDK callback context types differ across the two pinned lines. The adapters
// below pass their public registration APIs and cancellation signal explicitly.
export function configure(server: any, actualWire: () => string, abortSignal: (context: any) => AbortSignal) {
    server.registerResource('layout', payload.actualUri, { mimeType: payload.mimeType }, async () => {
        record('resource_read', { uri: payload.actualUri });
        return { contents: [{ uri: payload.actualUri, mimeType: payload.mimeType, text: JSON.stringify(payload.layout) }] };
    });
    server.registerResource('unused', payload.descriptorUri, { mimeType: payload.mimeType }, async () => {
        record('resource_read', { uri: payload.descriptorUri }); throw new Error('Result metadata must override descriptor URI');
    });
    // Exercise SDK v1's default draft-07 output. SDK v2 declares 2020-12.
    for (const name of ['show', 'error', 'denied', 'delay', 'slow']) {
        server.registerTool(name, { inputSchema: options.sdk === '1.30.1' ? z.object({ n: z.number().int() })
                : z.object({ n: z.number().int() }).meta({ '$schema': 'https://json-schema.org/draft/2020-12/schema' }),
            ...(name === 'show' ? { _meta: { ui: { resourceUri: payload.descriptorUri } } } : {}) },
        async ({ n }: { n: number }, context: any) => {
            const wire = actualWire();
            if (wire !== options.wire) throw new Error('Unexpected negotiated revision');
            if (name === 'denied') record('unauthorized', { arguments: { n }, wire });
            else if (name === 'slow') record('slow_started', { arguments: { n }, wire });
            else record('tool', { name, arguments: { n }, wire });
            if (name === 'show') return result(n);
            if (name === 'error') return result(999, true);
            if (name === 'slow') {
                try { await sleep(2000, undefined, { signal: abortSignal(context) }); }
                catch (error) { record('slow_cancelled'); throw error; }
                record('slow_completed');
            } else if (name === 'delay') await sleep(2000);
            return { content: [{ type: 'text', text: name + ' ' + n }] };
        });
    }
    return server;
}
