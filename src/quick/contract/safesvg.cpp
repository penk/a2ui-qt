// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "safesvg.h"
#include <QRegularExpression>
#include <cmath>
namespace a2ui::quick::contract {
QString SafeSvg::prepare(const QString &path)
{
    if (path.isEmpty() || path.size() > 8192) return {};
    // SVG's path grammar is ASCII. Do not let Unicode whitespace or control
    // normalization create a disagreement with Qt's downstream path parser.
    for (const auto c : path) {
        if (c.unicode() > 127 || (c.unicode() < 32 && c != QLatin1Char('\t') && c != QLatin1Char('\n') && c != QLatin1Char('\r')))
            return {};
    }
    static const QRegularExpression number(QStringLiteral("[+-]?(?:[0-9]+(?:\\.[0-9]*)?|\\.[0-9]+)(?:[eE][+-]?[0-9]+)?"));
    qsizetype pos = 0;
    int tokens = 0;
    bool first = true;
    while (pos < path.size()) {
        while (pos < path.size() && path[pos].isSpace()) ++pos;
        if (pos == path.size()) break;
        const auto cmd = path[pos++].toUpper();
        if (first && cmd != QLatin1Char('M')) return {};
        first = false;
        const auto index = QStringView(u"MLHVCSQTAZ").indexOf(cmd);
        if (index < 0) return {};
        const int arity[] = {2, 2, 1, 1, 6, 4, 4, 2, 7, 0};
        const int n = arity[index];
        int count = 0;
        bool comma = false;
        while (pos < path.size()) {
            while (pos < path.size() && path[pos].isSpace()) ++pos;
            if (pos == path.size() || path[pos].isLetter()) break;
            if (path[pos] == QLatin1Char(',')) {
                if (!count || comma) return {};
                comma = true; ++pos; continue;
            }
            if (!n || ++tokens > 2048) return {};
            const auto match = number.match(path, pos, QRegularExpression::NormalMatch, QRegularExpression::AnchorAtOffsetMatchOption);
            if (!match.hasMatch()) return {};
            bool ok = false;
            const auto value = match.captured().toDouble(&ok);
            if (!ok || !std::isfinite(value) || std::abs(value) > 100000) return {};
            if (cmd == QLatin1Char('A')) {
                const int arg = count % 7;
                if ((arg < 2 && value < 0) || ((arg == 3 || arg == 4) && match.captured() != QLatin1String("0") && match.captured() != QLatin1String("1"))) return {};
            }
            pos = match.capturedEnd(); ++count; comma = false;
        }
        if (comma || (n && (!count || count % n)) || (!n && count)) return {};
    }
    return first ? QString{} : path;
}
}
