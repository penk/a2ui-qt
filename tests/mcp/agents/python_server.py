#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
# SPDX-License-Identifier: Apache-2.0
"""Deterministic v1.0 fixture; imports unmodified, separately locked MCP SDKs."""
import argparse
import asyncio
import importlib.metadata
import json
from pathlib import Path
import time

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--transport', choices=('stdio', 'json', 'sse'), required=True)
parser.add_argument('--wire', choices=('2025-11-25', '2026-07-28'), required=True)
parser.add_argument('--port', type=int, default=0)
parser.add_argument('--receipt', type=Path, required=True)
args = parser.parse_args()
version = importlib.metadata.version('mcp')
assert version in ('1.30.0', '2.3.0')
modern = version == '2.3.0'
if not modern and args.wire != '2025-11-25':
    parser.error('SDK 1.30.0 serves only the older revision')
if modern:
    from mcp.server import MCPServer
    from mcp.server.mcpserver import Context
    from mcp.server.caching import CacheHint
    server = MCPServer('qt-mcp-fixture', version=version,
                       cache_hints={'resources/read': CacheHint(ttl_ms=60000, scope='private')})
else:
    from mcp.server.fastmcp import FastMCP, Context
    server = FastMCP('qt-mcp-fixture', host='127.0.0.1', port=args.port,
                     json_response=args.transport == 'json')
import mcp.types as types
payload = json.loads((Path(__file__).parent/'payload.json').read_text())


def record(event, **fields):
    with args.receipt.open('a') as f:
        f.write(json.dumps({'event': event, 'sdk': version, 'monotonic': time.monotonic(), **fields})+'\n')


def actual_wire(ctx):
    if modern:
        wire = ctx.request_context.protocol_version
    else:
        wire = ctx.session.client_params.protocolVersion
    if wire != args.wire:
        raise RuntimeError('Fixture received an unexpected protocol revision')
    return wire


@server.resource(payload['actualUri'], mime_type=payload['mimeType'])
def layout() -> str:
    record('resource_read', uri=payload['actualUri'])
    return json.dumps(payload['layout'], separators=(',', ':'))


@server.resource(payload['descriptorUri'], mime_type=payload['mimeType'])
def unused() -> str:
    record('resource_read', uri=payload['descriptorUri'])
    raise RuntimeError('Result metadata must override the descriptor URI')


def result(n, error=False):
    messages = []
    for identity, value in [('peer-a', n), ('peer-b', n+100)]:
        for path, item in [('/value', value), ('/display', 'card '+str(value))]:
            messages.append({'version': '1.0', 'updateDataModel': {'surfaceId': identity, 'path': path, 'value': item}})
    if error:
        messages.insert(0, {'version': '1.0', 'createSurface': {'surfaceId': 'must-not-appear', 'catalogId': payload['layout'][0]['createSurface']['catalogId']}})
    return types.CallToolResult.model_validate({'content': [
        {'type': 'text', 'text': 'value ✓ '+str(n)},
        {'type': 'resource', 'resource': {'uri': payload['dataUri'], 'mimeType': payload['mimeType'], 'text': json.dumps(messages)}}],
        'structuredContent': {'n': n}, '_meta': {'ui': {'resourceUri': payload['actualUri']}}, 'isError': error})


@server.tool(meta={'ui': {'resourceUri': payload['descriptorUri']}}, structured_output=False)
async def show(n: int, ctx: Context) -> types.CallToolResult:
    record('tool', name='show', arguments={'n': n}, wire=actual_wire(ctx))
    if args.transport == 'sse':
        await ctx.report_progress(0, 1, 'Rendering native cards')
    return result(n)


@server.tool(structured_output=False)
async def error(n: int, ctx: Context) -> types.CallToolResult:
    record('tool', name='error', arguments={'n': n}, wire=actual_wire(ctx))
    return result(999, True)


@server.tool()
async def denied(n: int, ctx: Context) -> str:
    record('unauthorized', arguments={'n': n}, wire=actual_wire(ctx))
    return 'must not dispatch'


@server.tool()
async def delay(n: int, ctx: Context) -> str:
    record('tool', name='delay', arguments={'n': n}, wire=actual_wire(ctx))
    await asyncio.sleep(2)
    return 'delayed '+str(n)


@server.tool()
async def slow(n: int, ctx: Context) -> str:
    record('slow_started', arguments={'n': n}, wire=actual_wire(ctx))
    try:
        await asyncio.sleep(2)
    except BaseException as error:
        record('slow_cancelled', exception=type(error).__name__)
        raise
    record('slow_completed')
    return 'slow '+str(n)


record('server_start', requestedWire=args.wire, transport=args.transport)
if args.transport == 'stdio':
    server.run(transport='stdio')
elif modern:
    server.run(transport='streamable-http', host='127.0.0.1', port=args.port, json_response=args.transport == 'json')
else:
    server.run(transport='streamable-http')
