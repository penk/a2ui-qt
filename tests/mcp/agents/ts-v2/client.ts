// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0
import { Client, StreamableHTTPClientTransport } from '@modelcontextprotocol/client';
const [endpoint, wire] = process.argv.slice(2);
const client = new Client({ name: 'qt-capture', version: '1' }, {
    versionNegotiation: { mode: wire === '2025-11-25' ? 'legacy' : { pin: '2026-07-28' } }
});
await client.connect(new StreamableHTTPClientTransport(new URL(endpoint)));
const actual = client.getNegotiatedProtocolVersion();
if (actual !== wire) throw new Error('SDK client negotiated another wire');
console.log(JSON.stringify({ sdk: '2.4.0', wire: actual, tools: await client.listTools(), resource: await client.readResource({ uri: 'a2ui://peer/layout' }), result: await client.callTool({ name: 'show', arguments: { n: 1 } }) }));
await client.close();
