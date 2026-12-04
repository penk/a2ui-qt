// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include <a2uimcp_export.h>
class QProcess;
namespace a2ui::mcp {
class StdioTransport;
namespace detail {
// Private process-event seam for deterministic lifecycle tests; not installed.
struct A2UIMCP_EXPORT StdioAccess {
    static QProcess *process(const StdioTransport &);
};
}
}
