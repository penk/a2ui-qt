// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include <QAbstractListModel>

// Only visible rows are tokenised and materialised as QML delegates.
class JsonLines : public QAbstractListModel
{
    Q_OBJECT
    Q_PROPERTY(QString source READ source WRITE setSource NOTIFY sourceChanged)
    Q_PROPERTY(bool dark READ dark WRITE setDark NOTIFY darkChanged)
    Q_PROPERTY(int columns READ columns NOTIFY sourceChanged)
public:
    using QAbstractListModel::QAbstractListModel;
    int rowCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &, int) const override;
    QHash<int, QByteArray> roleNames() const override;
    QString source() const { return m_source; }
    void setSource(const QString &);
    bool dark() const { return m_dark; }
    void setDark(bool);
    int columns() const { return m_columns; }
    static QString highlight(const QString &, bool dark);
signals:
    void sourceChanged();
    void darkChanged();
private:
    QString m_source;
    QStringList m_lines;
    int m_columns = 0;
    bool m_dark = false;
};
