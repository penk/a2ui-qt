// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0
import { createServer } from 'node:http';
import { once } from 'node:events';
import { McpServer, createMcpHandler, WebStandardStreamableHTTPServerTransport } from '@modelcontextprotocol/server';
import { serveStdio } from '@modelcontextprotocol/server/stdio';
import { configure, options, record } from './peer_common.js';
options.sdk = '2.4.0';
const factory = (context: { era: 'modern' | 'legacy' }) => {
    const wire = context.era === 'modern' ? '2026-07-28' : '2025-11-25';
    if (wire !== options.wire) throw new Error('Unexpected SDK v2 serving era');
    return configure(new McpServer({ name: 'qt-mcp-fixture', version: '2.4.0' }, {
        cacheHints: { 'resources/read': { ttlMs: 60000, cacheScope: 'private' } }
    }), () => wire, context => context.mcpReq.signal);
};
record('server_start', { requestedWire: options.wire, transport: options.transport, legacy: options.wire === '2025-11-25' ? 'serve' : 'reject' });
if (options.transport === 'stdio') serveStdio(factory, { legacy: options.wire === '2025-11-25' ? 'serve' : 'reject' });
else {
    const handler = createMcpHandler(factory, { legacy: options.wire === '2025-11-25' ? 'stateless' : 'reject', responseMode: options.transport === 'json' ? 'json' : 'sse' });
    // A small bounded Node HTTP/Fetch adapter; all MCP framing/dispatch is SDK code.
    createServer(async (req, res) => {
        const controller = new AbortController();
        req.on('aborted', () => controller.abort());
        res.on('close', () => { if (!res.writableEnded) controller.abort(); });
        try {
            const chunks: Buffer[] = []; let size = 0;
            for await (const chunk of req) { size += chunk.length; if (size > 1024 * 1024) throw new Error('Request too large'); chunks.push(chunk); }
            const headers = new Headers();
            for (const [name, value] of Object.entries(req.headers)) if (value !== undefined) headers.set(name, Array.isArray(value) ? value.join(', ') : value);
            const method = req.method ?? 'GET';
            const request = new Request(`http://127.0.0.1:${options.port}${req.url}`, {
                method, headers, signal: controller.signal,
                ...(!['GET', 'HEAD'].includes(method) ? { body: Buffer.concat(chunks) } : {})
            });
            let response: Response;
            if (options.wire === '2025-11-25') {
                // The modern entry's legacy fallback always streams. Choose
                // the public legacy transport explicitly to test JSON as well.
                const transport = new WebStandardStreamableHTTPServerTransport({ sessionIdGenerator: undefined,
                    enableJsonResponse: options.transport === 'json', supportedProtocolVersions: ['2025-11-25'] });
                const server = factory({ era: 'legacy' });
                res.on('close', () => { void transport.close(); void server.close(); });
                await server.connect(transport);
                response = await transport.handleRequest(request);
            } else response = await handler.fetch(request);
            record('http_response', { contentType: response.headers.get('content-type'), status: response.status });
            res.writeHead(response.status, Object.fromEntries(response.headers));
            if (response.body) for await (const chunk of response.body) {
                if (!res.write(Buffer.from(chunk))) await once(res, 'drain', { signal: controller.signal });
            }
            res.end();
        } catch (error) { if (!res.headersSent) res.writeHead(500).end(); else res.destroy(); }
    }).listen(Number(options.port), '127.0.0.1');
}
