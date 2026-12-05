// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0
import { Client } from '@modelcontextprotocol/sdk/client/index.js';
import { StreamableHTTPClientTransport } from '@modelcontextprotocol/sdk/client/streamableHttp.js';
const endpoint = process.argv[2];
const client = new Client({ name: 'qt-capture', version: '1' });
await client.connect(new StreamableHTTPClientTransport(new URL(endpoint)));
console.log(JSON.stringify({ sdk: '1.30.1', wire: '2025-11-25', tools: await client.listTools(), resource: await client.readResource({ uri: 'a2ui://peer/layout' }), result: await client.callTool({ name: 'show', arguments: { n: 1 } }) }));
await client.close();
