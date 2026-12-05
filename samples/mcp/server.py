#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
# SPDX-License-Identifier: Apache-2.0
"""A stdio form, read-only bootstrap and explicitly activated greeting tool."""
from pathlib import Path
from mcp.server import MCPServer
import mcp.types as types

server = MCPServer('Greeting form', version='1.0')
URI = 'a2ui://greeting/form'
MIME = 'application/a2ui+json'


@server.resource(URI, mime_type=MIME)
def form() -> str:
    return (Path(__file__).parent/'form.json').read_text(encoding='utf-8')


@server.tool(annotations={'readOnlyHint': True, 'destructiveHint': False},
             meta={'ui': {'resourceUri': URI}})
def show_form() -> str:
    """Display the greeting form without changing remote state."""
    return 'Edit the name, then press Greet.'


@server.tool(annotations={'readOnlyHint': False}, structured_output=False)
def greet(name: str) -> types.CallToolResult:
    """Return a greeting after the host grants an activated UI action."""
    # The result is displayed as plain text and written only to the caller's target.
    message = 'Hello, '+name+'!'
    return types.CallToolResult(content=[types.TextContent(type='text', text=message)],
                                structuredContent={'message': message})


if __name__ == '__main__':
    server.run(transport='stdio')
