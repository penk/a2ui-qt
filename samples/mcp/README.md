<!-- SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io> -->
<!-- SPDX-License-Identifier: Apache-2.0 -->

# MCP greeting form

This stdio server returns a native A2UI 1.0 form from `a2ui://greeting/form`.
Edit the name and press **Greet**; the button calls `greet` and writes the result
to `/answer`. It needs no model, API key or network connection while running.

Build the viewer with `-DA2UI_WITH_MCP=ON`. From the repository root, prepare
Python 3.13 or above and the locked MCP 2.3.0 environment once:

```sh
UV_PROJECT_ENVIRONMENT="$PWD/build/mcp/venv" uv sync --frozen --project samples/mcp
```

Run the sample with one command:

```sh
./build/tools/a2ui-viewer/a2ui-viewer --mcp-stdio-config samples/mcp/stdio.json --mcp-tools samples/mcp/grants.json --mcp-call show_form
```

The viewer starts the configured executable directly. It never installs a
server or invokes a shell. `stdio.json` resolves its program and working
directory relative to that file; change the program if you put the environment
elsewhere. Only the listed environment variables reach the child.

`grants.json` allows the read-only `show_form` bootstrap to load this exact
resource. Its separate `greet` grant requires a native button action and permits
the target write. The startup call supplies no user activation. A grant covers
all arguments for its named tool, so use only files you trust.

The grants file is an array of objects with `name` and `mode`
(`activatedAction` or `readOnlyBackground`). Optional `allowTargetWrite` and
`allowHydration` default to false. `resourceUris` lists exact `a2ui://` URIs;
`resourcePrefixes` lists namespaces ending in `/`. Both require
`allowHydration`. Unknown fields, duplicate names or keys, and invalid types
fail before connection. Configuration files are limited to 256 KiB and 32
nesting levels; at most 64 tool grants are accepted.

The stdio object accepts `program`, `arguments`, `workingDirectory`,
`inheritEnvironment` (variable names), and `environment` (string overrides).
The program must already exist and be executable; no PATH lookup occurs.

**Cancel calls** stops waiting for current work; it does not undo remote effects.
**Close MCP** closes the connection and removes its surfaces. The viewer stops the server when its window closes. The result log
shows plain text; the data inspector shows the target result object.

The SDK and its dependencies stay in `build/mcp/venv`; `uv.lock` records their
versions and hashes. Delete that directory to remove the sample environment.
