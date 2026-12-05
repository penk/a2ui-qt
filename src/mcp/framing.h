// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include "types.h"

namespace a2ui::mcp::detail {
// Private LF framing. UTF-8 is decoded only after a complete frame exists.
class A2UIMCP_EXPORT JsonLines {
public:
    explicit JsonLines(qsizetype limit) : m_limit(limit) {}
    Error append(QByteArrayView, QList<QByteArray> &frames);
    Error finish() const;
    bool pending() const { return !m_line.isEmpty(); }
private:
    qsizetype m_limit;
    QByteArray m_line;
};
}
