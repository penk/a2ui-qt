// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include <a2uimcp_export.h>
#include <QPair>
namespace a2ui::mcp {
class McpUiBinding;
namespace detail {
// Private accounting snapshot; never installed with the public headers.
struct A2UIMCP_EXPORT BindingAccess {
    static QPair<qsizetype,qsizetype> presentationRecords(const McpUiBinding &);
};
}
}
