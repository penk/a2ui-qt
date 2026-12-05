// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include <mcp/types.h>

namespace a2ui::mcp::detail {
// Private dialect adaptation before Core compilation. Never resolves remote URIs.
A2UIMCP_EXPORT QString normalizeToolSchema(const QJsonValue &, const Limits &, QJsonValue &);
}
