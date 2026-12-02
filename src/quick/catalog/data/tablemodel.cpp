// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "tablemodel.h"
#include <QDateTime>
#include <QSet>
#include <algorithm>
#include <cmath>

namespace a2ui::quick::data {
static QString identity(const QVariant &key)
{
    return (key.metaType().id() == QMetaType::QString ? QStringLiteral("s:") : QStringLiteral("n:")) + key.toString();
}
QHash<int, QByteArray> TableModel::roleNames() const
{
    return {{Qt::DisplayRole, "display"}, {Qt::TextAlignmentRole, "alignment"}, {Qt::UserRole, "rowIdentity"}};
}
QVariant TableModel::keyAt(int row) const
{
    return row >= 0 && row < m_order.size() ? m_keys.value(m_order[row]) : QVariant{};
}
int TableModel::indexOf(const QVariant &key) const { return m_positions.value(identity(key), -1); }
QString TableModel::formatted(const QVariant &value, int column) const
{
    const auto type = m_columns.value(column).toMap().value(QStringLiteral("type")).toString();
    if (!value.isValid() || value.isNull()) return {};
    if (type == QLatin1String("number")) {
        bool ok = false;
        const double n = value.toDouble(&ok);
        return ok && std::isfinite(n) ? m_locale.toString(n, 'g', 12) : QString{};
    }
    if (type == QLatin1String("date")) {
        const auto date = QDateTime::fromString(value.toString(), Qt::ISODate);
        return date.isValid() ? m_locale.toString(date, QLocale::ShortFormat) : QString{};
    }
    if (type == QLatin1String("boolean")) return value.toBool() ? tr("Yes") : tr("No");
    return value.toString();
}
QString TableModel::cellText(int row, int column) const
{
    if (row < 0 || row >= m_order.size() || column < 0 || column >= m_columns.size()) return {};
    return formatted(m_values.value(m_order[row]).value(m_columns[column].toMap().value(QStringLiteral("key")).toString()), column);
}
QVariant TableModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() >= rowCount() || index.column() >= columnCount()) return {};
    if (role == Qt::DisplayRole) return cellText(index.row(), index.column());
    if (role == Qt::UserRole) return keyAt(index.row());
    if (role == Qt::TextAlignmentRole) {
        const auto column = m_columns[index.column()].toMap();
        const auto alignment = column.value(QStringLiteral("alignment")).toString();
        return int(alignment == QLatin1String("center") ? Qt::AlignHCenter
                   : alignment == QLatin1String("end") || (alignment.isEmpty() && column.value(QStringLiteral("type")) == QLatin1String("number")) ? Qt::AlignRight : Qt::AlignLeft);
    }
    return {};
}
QVariant TableModel::headerData(int section, Qt::Orientation orientation, int role) const
{
    if (role != Qt::DisplayRole || orientation != Qt::Horizontal) return {};
    const auto column = m_columns.value(section).toMap();
    return column.value(QStringLiteral("title"), column.value(QStringLiteral("key")));
}
void TableModel::setColumns(const QVariantList &columns)
{
    if (m_columns == columns) return;
    beginResetModel();
    m_columns = columns;
    m_order.clear();
    m_positions.clear();
    m_sortColumn = -1;
    endResetModel();
    rebuild();
    emit columnsChanged();
}
void TableModel::setRows(const QVariantList &rows)
{
    if (m_rows == rows) return;
    m_rows = rows;
    rebuild();
    emit rowsChanged();
}
void TableModel::setRowKey(const QString &key)
{
    if (m_rowKey == key) return;
    m_rowKey = key;
    rebuild();
    emit rowKeyChanged();
}
void TableModel::setFilter(const QString &filter)
{
    if (m_filter == filter) return;
    m_filter = filter;
    rebuild();
    emit filterChanged();
}
void TableModel::setLocale(const QLocale &locale)
{
    if (m_locale == locale) return;
    m_locale = locale;
    rebuild();
    emit localeChanged();
}
void TableModel::sort(int column, Qt::SortOrder order)
{
    if (column < 0 || column >= m_columns.size()) return;
    m_sortColumn = column;
    m_sortOrder = order;
    rebuild();
}
void TableModel::updatePositions()
{
    m_positions.clear();
    m_positions.reserve(m_order.size());
    for (int i = 0; i < m_order.size(); ++i) m_positions.insert(m_order[i], i);
}
void TableModel::reorder(QStringList order)
{
    if (m_order == order) return;
    emit layoutAboutToBeChanged({}, QAbstractItemModel::VerticalSortHint);
    const auto persistent = persistentIndexList();
    QStringList identities;
    identities.reserve(persistent.size());
    for (const auto &index : persistent) identities << m_order[index.row()];
    m_order = std::move(order);
    updatePositions();
    QModelIndexList remapped;
    remapped.reserve(persistent.size());
    for (int i = 0; i < persistent.size(); ++i)
        remapped << index(m_positions.value(identities[i]), persistent[i].column());
    changePersistentIndexList(persistent, remapped);
    emit layoutChanged({}, QAbstractItemModel::VerticalSortHint);
}
void TableModel::rebuild()
{
    emit contentsChanging();
    QHash<QString, QVariantMap> values;
    QHash<QString, QVariant> keys;
    QStringList order;
    QString error;
    if (m_columns.size() > 64 || m_rows.size() > 100000)
        error = tr("At most 64 columns and 100000 rows are supported.");
    QSet<QString> columnKeys;
    for (const auto &v : std::as_const(m_columns)) {
        const auto key = v.toMap().value(QStringLiteral("key")).toString();
        if (key.isEmpty() || columnKeys.contains(key)) error = tr("Column keys must be nonempty and unique.");
        columnKeys.insert(key);
    }
    if (error.isEmpty()) {
        values.reserve(m_rows.size());
        keys.reserve(m_rows.size());
        order.reserve(m_rows.size());
    }
    if (error.isEmpty()) for (const auto &v : std::as_const(m_rows)) {
        const auto row = v.toMap();
        const auto key = row.value(m_rowKey);
        const auto id = identity(key);
        if (!key.isValid() || key.isNull() || (key.metaType().id() != QMetaType::QString && !key.canConvert<double>()) || keys.contains(id)) {
            error = tr("Rows need unique text or number keys.");
            break;
        }
        keys.insert(id, key);
        values.insert(id, row);
        bool matches = m_filter.isEmpty();
        for (int c = 0; !matches && c < m_columns.size(); ++c)
            matches = formatted(row.value(m_columns[c].toMap().value(QStringLiteral("key")).toString()), c).contains(m_filter, Qt::CaseInsensitive);
        if (matches) order << id;
    }
    if (!error.isEmpty()) { values.clear(); keys.clear(); order.clear(); }
    if (m_sortColumn >= 0 && error.isEmpty()) {
        const auto column = m_columns[m_sortColumn].toMap();
        const auto key = column.value(QStringLiteral("key")).toString();
        const auto type = column.value(QStringLiteral("type")).toString();
        struct SortKey {
            QString id, text;
            double number = 0;
            QDateTime date;
        };
        QList<SortKey> sorted;
        sorted.reserve(order.size());
        const bool numeric = type == QLatin1String("number") || type == QLatin1String("boolean");
        const bool date = type == QLatin1String("date");
        for (const auto &id : std::as_const(order)) {
            const auto value = values.value(id).value(key);
            SortKey entry;
            entry.id = id;
            if (numeric) {
                entry.number = value.toDouble();
                if (!std::isfinite(entry.number)) entry.number = 0;
            } else if (date) entry.date = QDateTime::fromString(value.toString(), Qt::ISODate);
            else entry.text = value.toString();
            sorted << std::move(entry);
        }
        std::stable_sort(sorted.begin(), sorted.end(), [&](const SortKey &a, const SortKey &b) {
            int comparison;
            if (numeric) comparison = a.number < b.number ? -1 : a.number > b.number ? 1 : 0;
            else if (date) comparison = a.date < b.date ? -1 : a.date > b.date ? 1 : 0;
            else comparison = QString::localeAwareCompare(a.text, b.text);
            return m_sortOrder == Qt::AscendingOrder ? comparison < 0 : comparison > 0;
        });
        for (int i = 0; i < sorted.size(); ++i) order[i] = std::move(sorted[i].id);
    }
    const QSet<QString> wanted(order.begin(), order.end());
    QStringList retained, removed;
    retained.reserve(m_order.size());
    for (const auto &id : std::as_const(m_order)) {
        if (wanted.contains(id)) retained << id;
        else removed << id;
    }
    if (!removed.isEmpty()) {
        const int remaining = int(retained.size());
        // Put removed rows together so views receive one removal.
        retained.append(removed);
        reorder(std::move(retained));
        beginRemoveRows({}, remaining, int(m_order.size()) - 1);
        m_order.resize(remaining);
        updatePositions();
        endRemoveRows();
    }
    m_values = std::move(values);
    m_keys = std::move(keys);
    QStringList added;
    for (const auto &id : std::as_const(order)) if (!m_positions.contains(id)) added << id;
    if (!added.isEmpty()) {
        const int first = int(m_order.size());
        beginInsertRows({}, first, first + int(added.size()) - 1);
        m_order.append(added);
        updatePositions();
        endInsertRows();
    }
    reorder(std::move(order));
    if (rowCount() && columnCount()) emit dataChanged(index(0, 0), index(rowCount() - 1, columnCount() - 1));
    if (m_error != error) { m_error = error; emit errorChanged(); }
    emit countChanged();
}
}
