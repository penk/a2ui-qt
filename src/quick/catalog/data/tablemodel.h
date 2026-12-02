// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include <QAbstractTableModel>
#include <QLocale>
#include <QVariant>
#include <QtQml/qqmlregistration.h>
#include <a2uidata_export.h>

namespace a2ui::quick::data {
class A2UIDATA_EXPORT TableModel : public QAbstractTableModel
{
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(QVariantList columns READ columns WRITE setColumns NOTIFY columnsChanged)
    Q_PROPERTY(QVariantList rows READ rows WRITE setRows NOTIFY rowsChanged)
    Q_PROPERTY(QString rowKey READ rowKey WRITE setRowKey NOTIFY rowKeyChanged)
    Q_PROPERTY(QString filter READ filter WRITE setFilter NOTIFY filterChanged)
    Q_PROPERTY(QLocale locale READ locale WRITE setLocale NOTIFY localeChanged)
    Q_PROPERTY(QString error READ error NOTIFY errorChanged)
    Q_PROPERTY(int count READ rowCount NOTIFY countChanged)
public:
    using QAbstractTableModel::QAbstractTableModel;
    int rowCount(const QModelIndex &parent = {}) const override { return parent.isValid() ? 0 : int(m_order.size()); }
    int columnCount(const QModelIndex &parent = {}) const override { return parent.isValid() ? 0 : int(m_columns.size()); }
    QVariant data(const QModelIndex &, int role = Qt::DisplayRole) const override;
    QVariant headerData(int section, Qt::Orientation, int role) const override;
    QHash<int, QByteArray> roleNames() const override;
    QVariantList columns() const { return m_columns; }
    QVariantList rows() const { return m_rows; }
    QString rowKey() const { return m_rowKey; }
    QString filter() const { return m_filter; }
    QString error() const { return m_error; }
    QLocale locale() const { return m_locale; }
    void setColumns(const QVariantList &);
    void setRows(const QVariantList &);
    void setRowKey(const QString &);
    void setFilter(const QString &);
    void setLocale(const QLocale &);
    void sort(int column, Qt::SortOrder order = Qt::AscendingOrder) override;
    Q_INVOKABLE void sortColumn(int column, bool descending) { sort(column, descending ? Qt::DescendingOrder : Qt::AscendingOrder); }
    Q_INVOKABLE QVariant keyAt(int row) const;
    Q_INVOKABLE int indexOf(const QVariant &key) const;
    Q_INVOKABLE QString cellText(int row, int column) const;
signals:
    void contentsChanging();
    void columnsChanged();
    void rowsChanged();
    void rowKeyChanged();
    void filterChanged();
    void localeChanged();
    void errorChanged();
    void countChanged();
private:
    void rebuild();
    void reorder(QStringList order);
    void updatePositions();
    QString formatted(const QVariant &value, int column) const;
    QVariantList m_columns, m_rows;
    QHash<QString, QVariantMap> m_values;
    QStringList m_order;
    QHash<QString, int> m_positions;
    QHash<QString, QVariant> m_keys;
    QString m_rowKey = QStringLiteral("id"), m_filter, m_error;
    int m_sortColumn = -1;
    Qt::SortOrder m_sortOrder = Qt::AscendingOrder;
    QLocale m_locale;
};
}
