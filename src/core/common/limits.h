// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include <QtCore/QtGlobal>

namespace a2ui::limits {
inline constexpr qsizetype SurfacePendingAgentCalls = 256;
inline constexpr qsizetype PendingAgentCalls = 1024;
inline constexpr qsizetype WaitingActions = 64;
inline constexpr qsizetype RpcCacheEntries = 256;
inline constexpr qsizetype RpcCacheBytes = 4 * 1024 * 1024;
inline constexpr qsizetype RpcArgumentsBytes = 64 * 1024;
inline constexpr qsizetype PendingRequestBytes = 4 * 1024 * 1024;
inline constexpr qsizetype WaitingActionBytes = 4 * 1024 * 1024;
inline constexpr qsizetype RpcErrorMessageUnits = 4096;
inline constexpr qsizetype RpcAnswerBytes = 1024 * 1024;
inline constexpr qsizetype MountedNodes = 20000;
inline constexpr qsizetype Listeners = 100000;
inline constexpr qsizetype ArrayPadding = 100000;
inline constexpr qsizetype DrainWaves = 100;
inline constexpr qsizetype ExpressionDepth = 100;
inline constexpr qsizetype EvaluationVisits = 200000;
inline constexpr qsizetype GraphDepth = 50;
inline constexpr qsizetype JsonNodeBytes = 32;
inline constexpr qsizetype PresenceNodeBytes = 64;
inline constexpr qsizetype PresenceEdgeBytes = 32;
inline constexpr qsizetype SparseIndexBytes = 32;
inline constexpr qsizetype SurfaceDataBytes = 16 * 1024 * 1024;
inline constexpr qsizetype SurfaceTextBytes = 16 * 1024 * 1024;
inline constexpr qsizetype ExpressionCharacters = 4 * 1024 * 1024;
}
