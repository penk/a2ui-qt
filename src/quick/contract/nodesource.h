// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <QObject>
#include <QAbstractItemModel>
#include <QVariantMap>
#include "a2uicontract_export.h"

namespace a2ui::quick::contract {

// Implemented by the host bridge. All calls and signals use the owning GUI thread.
// Snapshots contain primitives, NodeSource* references and QAbstractItemModel*
// child lists, recursively. Actions are availability booleans, never payloads.
// Child list roles: node (NodeSource*) and instanceId (stable, unique string).
// Lists emit insert/remove/move/dataChanged, never reset or layoutChanged.
class A2UICONTRACT_EXPORT NodeSource : public QObject
{
    Q_OBJECT
public:
    using QObject::QObject;
    virtual QVariantMap props() const = 0;
    virtual QVariant metadata() const = 0;
    virtual QString componentId() const = 0;
    virtual QString type() const = 0;
    virtual QAbstractItemModel *children() const = 0;
    virtual bool write(const QString &property, const QVariant &value) = 0;
    virtual bool invokeAction(const QString &property, const QVariantMap &options) = 0;
    // A bridge may acquire/release a metadata lease here. No initial emission
    // required: the facade reads the current snapshot when the lease is acquired.
    virtual void observeMetadata(bool observed) { Q_UNUSED(observed); }
signals:
    void propsChanged();
    void metadataChanged();
    void identityChanged();
    void childrenChanged();
};
}
Q_DECLARE_METATYPE(a2ui::quick::contract::NodeSource *)
