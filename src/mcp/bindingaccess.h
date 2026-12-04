// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include <a2uimcp_export.h>
#include <QPair>
#include <QStringView>
namespace a2ui::mcp {
class McpUiBinding;
namespace detail {
struct BindingPeerRecords {
    qsizetype cacheEntries = 0, cacheBytes = 0, fetches = 0, operations = 0;
};
// Private accounting snapshot; never installed with the public headers.
struct A2UIMCP_EXPORT BindingAccess {
    static QPair<qsizetype,qsizetype> presentationRecords(const McpUiBinding &);
    static BindingPeerRecords peerRecords(const McpUiBinding &, QStringView hostId);
};
}
}
