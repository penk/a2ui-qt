// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "jsonpointer.h"
#include <core/common/errors.h>
namespace a2ui {
static void checkSegment(QStringView segment)
{
    if (segment == QLatin1String("__proto__") || segment == QLatin1String("prototype") || segment == QLatin1String("constructor"))
        throw A2uiDataError(QStringLiteral("Forbidden path segment: %1").arg(segment));
}
JsonPointer JsonPointer::parse(QStringView text)
{
    JsonPointer result;
    // Paths are bounded before splitting or allocating per-segment storage.
    if (text.size() > 65536) throw A2uiDataError(QStringLiteral("Pointer length limit exceeded"));
    for (const auto part : text.split(QLatin1Char('/'), Qt::SkipEmptyParts)) {
        QString decoded;
        decoded.reserve(part.size());
        for (qsizetype i = 0; i < part.size(); ++i) {
            if (part[i] != QLatin1Char('~')) { decoded += part[i]; continue; }
            if (++i >= part.size() || (part[i] != QLatin1Char('0') && part[i] != QLatin1Char('1')))
                throw A2uiDataError(QStringLiteral("Malformed JSON pointer escape"));
            decoded += part[i] == QLatin1Char('0') ? QLatin1Char('~') : QLatin1Char('/');
        }
        checkSegment(decoded);
        result.m_segments.append(decoded);
    }
    return result;
}
JsonPointer JsonPointer::resolve(QStringView text, const JsonPointer &scope)
{
    if (text.isEmpty() || text == QLatin1String(".")) return scope;
    auto result = parse(text);
    if (!text.startsWith(QLatin1Char('/'))) result.m_segments = scope.m_segments + result.m_segments;
    return result;
}
QString JsonPointer::toString() const
{
    QString result;
    for (auto segment : m_segments) {
        segment.replace(QLatin1Char('~'), QStringLiteral("~0")).replace(QLatin1Char('/'), QStringLiteral("~1"));
        result += QLatin1Char('/') + segment;
    }
    return result.isEmpty() ? QStringLiteral("/") : result;
}
JsonPointer JsonPointer::parent() const { auto result = *this; if (!result.m_segments.isEmpty()) result.m_segments.removeLast(); return result; }
JsonPointer JsonPointer::child(QStringView segment) const
{
    checkSegment(segment);
    if (segment.isEmpty()) throw A2uiDataError(QStringLiteral("Empty A2UI pointer segment"));
    auto result = *this; result.m_segments.append(segment.toString()); return result;
}
bool JsonPointer::isAncestorOf(const JsonPointer &other) const
{
    if (m_segments.size() > other.m_segments.size()) return false;
    for (qsizetype i = 0; i < m_segments.size(); ++i) if (m_segments[i] != other.m_segments[i]) return false;
    return true;
}
}
