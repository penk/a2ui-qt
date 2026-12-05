// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include "types.h"

namespace a2ui::mcp::detail {
struct SseEvent { QString type; QByteArray data; };
// Private bounded decoder. Event IDs/retry are ignored, never resumed.
class A2UIMCP_EXPORT SseDecoder {
public:
    explicit SseDecoder(qsizetype limit) : m_limit(limit) {}
    Error append(QByteArrayView, QList<SseEvent> &);
    Error finish() const;
    bool pending() const { return !m_line.isEmpty() || m_hasData || !m_type.isEmpty(); }
private:
    Error line(QList<SseEvent> &);
    qsizetype m_limit;
    QByteArray m_line, m_data;
    QString m_type;
    bool m_afterCr = false, m_first = true, m_hasData = false;
};
}
