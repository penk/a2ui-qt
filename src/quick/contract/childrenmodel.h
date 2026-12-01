// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "node.h"

namespace a2ui::quick::contract {
// Stable facade per instanceId. Replacing a source retargets the facade;
// row insertion, removal and movement are forwarded without model resets.
class A2UICONTRACT_EXPORT ChildrenModel : public QAbstractListModel
{
    Q_OBJECT
public:
    enum Role { NodeRole = Qt::UserRole + 1, InstanceIdRole };
    explicit ChildrenModel(QObject *parent = nullptr);
    void setSource(QAbstractItemModel *source);
    int rowCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;
private:
    struct Entry { QString id; Node *node = nullptr; };
    Entry entry(int row);
    void refresh(int first, int last);
    QPointer<QAbstractItemModel> m_source;
    QList<Entry> m_entries;
    QList<QMetaObject::Connection> m_connections;
    quint64 m_revision = 0;
    int m_nodeRole = -1;
    int m_idRole = -1;
};
}
