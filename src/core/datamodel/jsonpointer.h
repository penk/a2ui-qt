// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include <a2uicore_export.h>
#include <QtCore/QStringList>
#include <QtCore/QStringView>
namespace a2ui {
// A2UI normalization: repeated/trailing slashes collapse. Empty object keys
// are not addressable. Escape decoding within nonempty segments is RFC 6901.
class A2UICORE_EXPORT JsonPointer {
public:
    static JsonPointer parse(QStringView);
    static JsonPointer resolve(QStringView, const JsonPointer &scope);
    QString toString() const;
    QStringList segments() const { return m_segments; }
    JsonPointer parent() const;
    JsonPointer child(QStringView decodedSegment) const;
    bool isAncestorOf(const JsonPointer &) const;
    bool operator==(const JsonPointer &) const = default;
    friend size_t qHash(const JsonPointer &p, size_t seed = 0) { return qHash(p.m_segments, seed); }
private:
    QStringList m_segments;
};
}
