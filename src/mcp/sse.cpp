// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "sse.h"
#include <QStringDecoder>

namespace a2ui::mcp::detail {
Error SseDecoder::append(QByteArrayView chunk, QList<SseEvent> &events)
{
    for (char byte : chunk) {
        if (m_afterCr && byte == '\n') { m_afterCr = false; continue; }
        m_afterCr = false;
        if (byte == '\r' || byte == '\n') {
            if (auto error = line(events)) return error;
            m_afterCr = byte == '\r';
        } else {
            if (m_line.size() >= m_limit)
                return {Error::LimitExceeded, QStringLiteral("SSE line budget exceeded")};
            m_line.append(byte);
        }
    }
    return {};
}
Error SseDecoder::line(QList<SseEvent> &events)
{
    QStringDecoder decoder(QStringDecoder::Utf8, QStringConverter::Flag::Stateless);
    const QString decoded = decoder(m_line);
    Q_UNUSED(decoded);
    if (decoder.hasError()) return {Error::InvalidMessage, QStringLiteral("Invalid SSE UTF-8")};
    if (m_first) {
        if (m_line.startsWith("\xef\xbb\xbf")) m_line.remove(0,3);
        m_first = false;
    }
    if (m_line.isEmpty()) {
        if (m_hasData) {
            if (events.size() >= 1024)
                return {Error::LimitExceeded, QStringLiteral("SSE event burst exceeded")};
            if (m_data.endsWith('\n')) m_data.chop(1);
            events.append({m_type.isEmpty() ? QStringLiteral("message") : m_type, std::move(m_data)});
        }
        m_data.clear(); m_type.clear(); m_hasData = false;
    } else if (!m_line.startsWith(':')) {
        const auto colon = m_line.indexOf(':');
        const auto field = colon < 0 ? m_line : m_line.first(colon);
        auto value = colon < 0 ? QByteArray{} : m_line.sliced(colon + 1);
        if (value.startsWith(' ')) value.remove(0,1);
        if (field == "data") {
            if (value.size() + 1 > m_limit - m_data.size())
                return {Error::LimitExceeded, QStringLiteral("SSE event budget exceeded")};
            m_data.append(value); m_data.append('\n'); m_hasData = true;
        } else if (field == "event") {
            m_type = QString::fromUtf8(value);
        }
        // id, retry, and unknown fields have no effect on a non-resuming client.
    }
    m_line.clear();
    return {};
}
Error SseDecoder::finish() const
{
    if (!m_line.isEmpty() || m_hasData || !m_type.isEmpty())
        return {Error::Interrupted, QStringLiteral("Unterminated SSE event")};
    return {};
}
}
