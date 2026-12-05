<!-- SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io> -->
<!-- SPDX-License-Identifier: Apache-2.0 -->

# JMESPath evaluation limits

The MCP module contains a private implementation of JMESPath 2015 over
`QJsonValue`. It has no third-party interpreter or extensions. Catalog function
registration is separate from the evaluator.

Limits apply to every invocation. Exceeding one fails with an expression error;
results are never truncated. These are maximums, not configuration knobs in the
public API.

| Resource | Maximum |
| --- | ---: |
| Expression length | 16,384 UTF-16 code units |
| Parser recursion and AST height | 256 each |
| AST nodes | 4,096 |
| Evaluation recursion | 256 |
| Evaluation fuel | 1,000,000 units |
| Input and each intermediate/result value | 65,536 JSON nodes, 1 MiB JSON-size estimate, depth 128 |
| Constructed collection or string-index buffer | 16,384 elements |
| Cumulative constructed/scratch nodes | 262,144 |
| Cumulative constructed/scratch bytes | 8 MiB |

The JSON-size estimate counts string escapes and UTF-8 bytes, with a conservative
32-byte allowance for each number. Containers and their descendants count toward
the node limit. Cumulative accounting charges retained children again when they
are inserted into another result, even if Qt can share their storage. Byte
accounting measures JSON storage and explicit scratch buffers; Qt's object
headers, capacity and UTF-16 storage add overhead. Both node and byte counters
are bounded, so that overhead cannot grow independently of the limits.

Fuel is consumed on AST evaluation, value traversal, Unicode code points and
comparisons. It also covers work inside functions. Substring search uses a
bounded prefix table. Sorting uses two explicitly charged buffers and a stable
merge sort; keys are evaluated once. Projections, flatten, map and multiselects
check growth before insertion. Join checks each append before growing its
string. The input is checked before evaluation, and JSON literals have a depth
check before parsing. No timer is needed to interrupt an interpreter operation.

The test corpus is pinned in `tests/mcp/fixtures/jmespath/sources.json`. It keeps
the original bytes of all `tests/*.json` files, checks their hashes and runs
every entry, including expected errors and the corpus's benchmark queries.
Authored adversarial tests are separate from that corpus. The standalone
`bench-mcp-jmespath` executable measures the frozen upstream filesystem payload's
list, search and read expressions over 100 rows, including parsing.
