// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "jsonlines.h"
#include <QRegularExpression>
#include <QVariantList>
#include <QVariantMap>

static QVariantList plainTokens(const QString &line, bool dark)
{
    static const QRegularExpression tokens(QStringLiteral(R"re("(?:[^"\\]|\\.)*"|\b(?:true|false|null)\b|-?\b\d+(?:\.\d+)?(?:[eE][+-]?\d+)?)re"));
    QVariantList result;
    const auto append = [&result](const QString &text, const QString &color = {}) {
        if (!text.isEmpty()) result.append(QVariantMap{{QStringLiteral("text"), text}, {QStringLiteral("color"), color}});
    };
    qsizetype offset = 0;
    auto matches = tokens.globalMatch(line);
    while (matches.hasNext()) {
        const auto match = matches.next();
        append(line.mid(offset, match.capturedStart() - offset));
        const auto token = match.captured();
        const bool string = token.startsWith(QLatin1Char('"'));
        auto next = match.capturedEnd();
        while (next < line.size() && line.at(next).isSpace()) ++next;
        const bool key = string && next < line.size() && line.at(next) == QLatin1Char(':');
        const auto color = key ? (dark ? QStringLiteral("#9bbcff") : QStringLiteral("#315eaf"))
            : string ? (dark ? QStringLiteral("#9ed6b0") : QStringLiteral("#32704c"))
            : (dark ? QStringLiteral("#e7b580") : QStringLiteral("#9a5924"));
        append(token, color);
        offset = match.capturedEnd();
    }
    append(line.mid(offset));
    return result;
}

int JsonLines::rowCount(const QModelIndex &parent) const { return parent.isValid() ? 0 : int(m_lines.size()); }
QHash<int, QByteArray> JsonLines::roleNames() const { return {{Qt::UserRole + 1, "html"}, {Qt::UserRole + 2, "lineNumber"}, {Qt::UserRole + 3, "plain"}, {Qt::UserRole + 4, "tokens"}}; }
QVariant JsonLines::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= m_lines.size()) return {};
    if (role == Qt::UserRole + 1) return highlight(m_lines.at(index.row()), m_dark);
    if (role == Qt::UserRole + 2) return index.row() + 1;
    if (role == Qt::UserRole + 3) return m_lines.at(index.row());
    if (role == Qt::UserRole + 4) return plainTokens(m_lines.at(index.row()), m_dark);
    return {};
}
void JsonLines::setSource(const QString &source)
{
    if (m_source == source) return;
    auto next = source.split(QLatin1Char('\n'));
    if (!next.isEmpty() && next.last().isEmpty()) next.removeLast();
    const auto common = qMin(m_lines.size(), next.size());
    if (next.size() < m_lines.size()) {
        beginRemoveRows({}, int(next.size()), int(m_lines.size() - 1));
        m_lines.erase(m_lines.begin() + next.size(), m_lines.end());
        endRemoveRows();
    }
    qsizetype first = -1, last = -1;
    for (qsizetype i = 0; i < common; ++i)
        if (m_lines[i] != next[i]) {
            m_lines[i] = next[i];
            if (first < 0)
                first = i;
            last = i;
        }
    if (first >= 0)
        emit dataChanged(index(int(first)), index(int(last)));
    if (next.size() > m_lines.size()) {
        const auto begin = m_lines.size();
        beginInsertRows({}, int(begin), int(next.size() - 1));
        for (auto i = begin; i < next.size(); ++i)
            m_lines.append(next[i]);
        endInsertRows();
    }
    m_source = source;
    m_columns = 0;
    for (const auto &line : std::as_const(m_lines))
        m_columns = qMax(m_columns, int(line.size()));
    emit sourceChanged();
}
void JsonLines::setDark(bool dark)
{
    if (m_dark == dark) return;
    m_dark = dark;
    if (rowCount()) emit dataChanged(index(0), index(rowCount() - 1));
    emit darkChanged();
}
QString JsonLines::highlight(const QString &line, bool dark)
{
    static const QRegularExpression tokens(QStringLiteral(R"re("(?:[^"\\]|\\.)*"|\b(?:true|false|null)\b|-?\b\d+(?:\.\d+)?(?:[eE][+-]?\d+)?)re"));
    QString result;
    qsizetype offset = 0;
    auto matches = tokens.globalMatch(line);
    while (matches.hasNext()) {
        const auto match = matches.next();
        result += line.mid(offset, match.capturedStart() - offset).toHtmlEscaped();
        const auto token = match.captured();
        const bool string = token.startsWith(QLatin1Char('"'));
        const bool key = string && line.mid(match.capturedEnd()).trimmed().startsWith(QLatin1Char(':'));
        const QString color = key ? (dark ? QStringLiteral("#9bbcff") : QStringLiteral("#315eaf"))
            : string ? (dark ? QStringLiteral("#9ed6b0") : QStringLiteral("#32704c"))
            : (dark ? QStringLiteral("#e7b580") : QStringLiteral("#9a5924"));
        result += QStringLiteral("<font color=\"%1\">%2</font>").arg(color, token.toHtmlEscaped());
        offset = match.capturedEnd();
    }
    result += line.mid(offset).toHtmlEscaped();
    return QStringLiteral("<pre style=\"margin:0\">%1</pre>").arg(result);
}
