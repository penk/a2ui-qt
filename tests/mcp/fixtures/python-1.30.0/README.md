<!-- SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io> -->
<!-- SPDX-License-Identifier: Apache-2.0 -->

# Python SDK 1.30.0 fixtures

Captured on 2026-12-04 from the unmodified `mcp==1.30.0` library running a
local deterministic server over stdio. The server exposes echo/slow tools
and a plain text resource. Only JSON formatting and the JSON-RPC response ID
(normalized to `fixture`) changed. All result fields, schemas and metadata
are the actual peer output. The live client used automatic discovery and
selected 2025-11-25.

These are offline wire fixtures, not a peer installation recipe or a claim
of rendering support. Exact environments and live transcripts are recorded
in the phase report; hash-locked peer preparation belongs to a later change.
