// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "nodesource.h"
#include <QPointer>
#include <QSet>
#include <QtQml/qqmlregistration.h>
#include <atomic>

namespace a2ui::quick::contract {
class ChildrenModel;
class A2UICONTRACT_EXPORT Node : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Nodes are supplied by a host bridge")
    Q_PROPERTY(QVariantMap props READ props NOTIFY propsChanged)
    Q_PROPERTY(QAbstractItemModel *children READ children CONSTANT)
    Q_PROPERTY(QVariant metadata READ metadata NOTIFY metadataChanged)
    Q_PROPERTY(QString componentId READ componentId NOTIFY identityChanged)
    Q_PROPERTY(QString type READ type NOTIFY identityChanged)
public:
    explicit Node(NodeSource *source = nullptr, QObject *parent = nullptr);
    Node(NodeSource *source, QObject *parent, bool deferChildren);
    ~Node() override;
    // The adapter publishes child rows after completing the implementation.
    void completeCreation();
    QVariantMap props() const { return m_props; }
    QAbstractItemModel *children() const;
    QVariant metadata() const;
    QString componentId() const;
    QString type() const;
    NodeSource *source() const { return m_source; }
    void setSource(NodeSource *source);
    /// GUI-thread user edit to a name or nested property path. Never throws.
    /// False means refused; callbacks may destroy this mount synchronously.
    Q_INVOKABLE bool write(QString property, QVariant value) noexcept;
    /// GUI-thread synchronous gesture dispatch to a name or nested path. Never throws.
    /// Callbacks may destroy this mount; completion of effects is separate.
    Q_INVOKABLE bool invokeAction(QString property, QVariantMap options = {}) noexcept;
signals:
    void propsChanged();
    void metadataChanged();
    void identityChanged();
protected:
    void connectNotify(const QMetaMethod &signal) override;
    void disconnectNotify(const QMetaMethod &signal) override;
private:
    void refresh();
    void attachChildren(ChildrenModel *, QAbstractItemModel *, bool lazy);
    void updateMetadataObservation();
    QVariant unwrap(const QVariant &value, const QString &slot, QSet<QString> &live);
    QPointer<NodeSource> m_source;
    std::shared_ptr<void> m_retention;
    QVariantMap m_props;
    ChildrenModel *m_children;
    QHash<QString, Node *> m_references;
    QHash<QString, ChildrenModel *> m_lists;
    QList<QMetaObject::Connection> m_connections;
    QMetaObject::Connection m_metadataConnection;
    std::atomic<int> m_metadataReaders{0};
    bool m_observingMetadata = false;
    bool m_deferChildren = false;
    struct PendingChildren {
        QPointer<ChildrenModel> model;
        QPointer<QAbstractItemModel> source;
        bool lazy;
    };
    QHash<ChildrenModel *, PendingChildren> m_pendingChildren;
};
}
