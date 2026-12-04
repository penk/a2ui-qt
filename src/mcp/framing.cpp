// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "framing.h"

namespace a2ui::mcp::detail {
Error JsonLines::append(QByteArrayView chunk, QList<QByteArray> &frames)
{
    while (!chunk.isEmpty()) {
        const auto newline = chunk.indexOf('\n');
        const auto count = newline < 0 ? chunk.size() : newline;
        if (count > m_limit - m_line.size())
            return {Error::LimitExceeded, QStringLiteral("Stdio line budget exceeded")};
        m_line.append(chunk.first(count));
        if (newline < 0) break;
        if (m_line.endsWith('\r')) m_line.chop(1);
        if (m_line.isEmpty())
            return {Error::InvalidMessage, QStringLiteral("Empty stdio frame")};
        if (frames.size() >= 1024)
            return {Error::LimitExceeded, QStringLiteral("Stdio frame burst exceeded")};
        frames.append(std::move(m_line));
        m_line.clear();
        chunk = chunk.sliced(count + 1);
    }
    return {};
}
Error JsonLines::finish() const
{
    if (!m_line.isEmpty()) return {Error::Interrupted, QStringLiteral("Unterminated stdio frame")};
    return {};
}
}
