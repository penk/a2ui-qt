<!-- SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io> -->
<!-- SPDX-License-Identifier: Apache-2.0 -->

# MCP validation coverage

Audit before the pinned-peer phase. Names below are QtTest functions; data rows
exercise both revisions where applicable. Transport, codec and native-function
unit tests use local deterministic fixtures. SDK captures and live peers are
recorded separately.

| Plan 6.3 gate | Existing evidence before this phase | Remaining work in this phase |
| --- | --- | --- |
| Discovery-only fallback; no downgrade after TLS/auth/network failure | client `fallback`, `noHttpTimeoutDowngrade`; HTTP `fallback`, `tlsAndCredentials`; legacy SSE `versionsAndConfiguredUrls` | Live negotiated-version records for every peer |
| No effect replay after dispatch | client `noReplayAndHeaderMismatch`; HTTP `noReplay`, `cancellation`; stdio `cancellationDropsLateReply` | Binding per-press dispatch counts; live server receipts |
| Modern input_required and unsupported server requests | binding `failedToolNeverApplies(interaction)`; client `serverRequests` | Retain in the final suite |
| Session 404, reopen, credential changes | HTTP `sessions`, `fatalCallbackCanOpenReplacement`, `legacyCancellationWithChangedCredentialSettlesOnce` | Explicit fresh-generation ID/cookie checks after expired session |
| Endpoint query validation, redirects, cookies, proxies | legacy SSE `endpointRejected`, `authenticatedEndpoints`, `tlsAndCredentials`, `explicitProxy`; HTTP `endpointPolicy`, `tlsAndCredentials`, `proxies`, `proxyAuthenticationRefused`, `lifecycle` | Retain strict error codes and shared serverAuth TLS fixture |
| Queues, limits, deadlines, process EOF/shutdown | client `queueCancellationAndLimit`, `tombstoneExhaustionCloses`; binding `budgetRefusals`, `operationDeadlineIncludesResources`; HTTP/stdio/legacy SSE `callDeadlines`; stdio `failures`, `pipeErrorBeforeFinished`, `shutdownIsAsynchronousAndEscalates` | Live delayed response and cancellation rows |
| Single cancellation settlement; no writes after revocation/disposal/reuse | client `cancellation`, `cancellationNotificationFailureStillSettles`; binding `releaseAndLateResult`, `disposalAndReplacement`, `changedGrantStillCancels`, `revokedPolicyAtDispatch` | Resource-read completion after ID reuse; live cancellation accounting |
| Unmount versus grant revocation | binding `releaseAndLateResult` covers subscription disposal, not a mounted node | Detach a NodeResolver, then revoke grants and exercise retained invocation rights |
| Reentrant close/delete | binding `reentrantBindingDeletion`, `reentrantGrantReplacement`; client `reentrantCloseAndDestruction`; HTTP `completionCanDeleteClient` | Processor deletion and combined owner deletion from callbacks |
| Result shaping, several text blocks, modern scalar preservation | binding `resultShaping`, `audienceAndUntypedJson` | Explicit object/null/scalar golden rows and fixture provenance |
| Object-producing arguments and scoped targets | binding `argumentsAndTargets`; native functions `dynamicArgumentsAndReactivity`, `scopedUpdatesAndCopies`, `deferredToolThenLocalUpdate` | Live button action uses an object-producing local function |
| Latest write, stale return values, per-press independence | binding `latestWrite`, `independentPathsAndUiResponseOrder` checks writes | Assert each action's returned value and distinct dispatch, including stale success |
| isError no-write/no-hydration; failed resource fetch | binding `failedToolNeverApplies`, `failedHydrationCleansOnlyNewSurfaces`, `invalidTypedDocuments` | Plain failed-resource response and server-side live dispatch counts |
| Pending activation refusal; read-only sharing and release | binding `pendingArgumentsCannotCarryActivation`, `explicitReadOnlyBinding`, `concurrentTemplateReadAndCancellation` | Retain in the final suite |
| Unicode/coercion/regex work limits and all-path prevalidation | native functions `split`, `capture`, `unsafePatterns`, `nativeMatchWorkGuard`, `textBudgets`, `invalidUpdates`, `patternCodePointBoundary`, `countedExpansionIsBounded` | Retain in the final suite |
| Peer isolation and cache ownership | binding `toolsChangedKeepsOtherPeerResources`, `peerLossKeepsOtherPeerWork`, `cacheSharesProtectQuietPeer`, `resourceUpdateIsPeerAndUriScoped`, `otherPeerCanDisconnectDuringSurfaceCreation` | Multi-surface SDK resources and override/cache read counts |

The JMESPath phase adds bounded compliance tests and
`updateDataModel(transformData(callMcpTool(...)))` composition, including
response-order writes outside the tool's explicit latest-write target. The
native catalog has five functions. The explicit published runtime profile uses
the same implementations and the upstream wire signatures. Catalog round-trip
export remains a recorded skip.

`mcp-published` checks explicit registration, all five functions in one action,
grant/activation refusal and the published component schema. The viewer's
`publishedNotice` checks reactive plain text title, the fixed notice and HTML
omission from displayed messages; `publishedOuterHasNoSidecarGrants` checks
default denial across the two processors. The opt-in `mcp-upstream` exercises
the unchanged filesystem payload against a confined server root and the
scripted Kanban agent in the viewer. The frozen agent advertises
`streaming:false`; the existing A2A client refuses that card before sending a
turn. The test records the specific refusal and verifies that the independent
MCP sidecar still performs its read-only bootstrap and shows the fixed notice
on the explicit 2025 wire. No Kanban summary or Quick-Add UI arrives through
A2A. The row does not claim an HTML app or bridge implementation.

## Added in the pinned-peer phase

| Gap from the audit | Behavioral test added |
| --- | --- |
| Expired session followed by reopening | HTTP `expiredSessionReopensWithoutStateReuse`: 404 settles once, no replay, fresh IDs/session headers, no cookies, old handle cannot cancel the new call |
| Resource read after caller deletion and ID reuse | binding `resourceCompletionAfterCallerIdReuse`: replacement retains its data, no late surface/target, old grant cannot dispatch |
| Presentation withdrawal and effect withdrawal | binding `unmountAndRevocationHaveSeparateEffects`: retained writable endpoint refuses writes after unmount; an accepted call may finish; explicit revocation prevents later writes/calls |
| Reentrant processor/binding deletion | binding `reentrantProcessorDeletion`: standalone and sidecar processors deleted from surfaceAvailable, with and without binding deletion; no completion/write or pending work |
| Stale return values and independent presses | binding `staleCompletionReturnsItsOwnValue`: both invocations return their own payload, newest target wins, third press dispatches a third request |
| Resource RPC failure | binding `failedResourceReadDoesNotApply`: no inline hydration or target write, no pending work |
| Upstream shaping and modern raw values | binding `shapingGolden`, eight authored rows: structured object, several JSON blocks, joined document, scalar/plain text, raw scalar/null/string preservation |
| Captured wire behavior | `mcp-captured`: 22 real dialogs, complete SSE byte-split replay, package/source hashes; authored envelope mutations separately named |
| Real native UI effects and denial | `mcp-live`: 18 native rows across four SDKs, both supported wires and all supported transport modes; two mounted Core surfaces, resource override/cache counts, granted button actions, zero unauthorized dispatches, isError no-write, quiet calls and once-only cancellation |
| Frozen samples | `mcp-live`: recipe and calculator each over stdio/legacy SSE, unchanged-source hashes, explicit v0.9 refusal or missing HTML resource, default-deny then granted action |
| TS client negotiation | `mcp-sdk-clients`: six HTTP rows; v2 explicitly pins modern or selects legacy, and records the negotiated wire |
| Reproducible preparation and captures | `mcp-peer-tools`: bad archive hash refused before extraction, extraction allowlist, consistent request/progress/cancel IDs, ports/dates, chunked UTF-8, keepalive and endpoint-event selection |

The 18 native live rows mount Core nodes under QCoreApplication; they do not
claim physical display or manual gesture verification. Existing Quick tests
exercise the adapter. Cancellation proves local settlement and rejection of
late results; SDKs can still finish remote work after an HTTP response closes.
