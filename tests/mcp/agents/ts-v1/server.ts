// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0
import { createServer } from 'node:http';
import { McpServer } from '@modelcontextprotocol/sdk/server/mcp.js';
import { StdioServerTransport } from '@modelcontextprotocol/sdk/server/stdio.js';
import { StreamableHTTPServerTransport } from '@modelcontextprotocol/sdk/server/streamableHttp.js';
import { configure, options, record } from './peer_common.js';
options.sdk = '1.30.1';
if (options.wire !== '2025-11-25') throw new Error('SDK v1 supports only the older revision');
const factory = () => configure(new McpServer({ name: 'qt-mcp-fixture', version: '1.30.1' }), () => '2025-11-25', context => context.signal);
record('server_start', { requestedWire: options.wire, transport: options.transport });
if (options.transport === 'stdio') await factory().connect(new StdioServerTransport());
else createServer(async (req, res) => {
    // Stateless SDK serving uses a fresh transport/server for each HTTP request.
    const transport = new StreamableHTTPServerTransport({ sessionIdGenerator: undefined, enableJsonResponse: options.transport === 'json' });
    const server = factory();
    res.on('close', () => { void transport.close(); void server.close(); });
    try { await server.connect(transport); await transport.handleRequest(req, res); }
    catch (error) { if (!res.headersSent) res.writeHead(500).end(); }
}).listen(Number(options.port), '127.0.0.1');
