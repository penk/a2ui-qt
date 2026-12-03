// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include <a2uiquick_export.h>
#include <core/resolution/node.h>
#include <quick/contract/nodesource.h>
#include <QPointer>

namespace a2ui::quick {
class ComponentSource;
class A2UIQUICK_EXPORT SourcePool : public QObject {
public:
    using QObject::QObject;
    ComponentSource *source(ComponentNode *node);
    qsizetype size() const { return m_sources.size(); }
private:
    QHash<ComponentNode *, QPointer<ComponentSource>> m_sources;
    friend class ComponentSource;
};
class A2UIQUICK_EXPORT ComponentSource : public contract::NodeSource {
    Q_OBJECT
public:
    ComponentSource(ComponentNode *node, SourcePool *pool);
    ComponentNode *coreNode() const { return m_node; }
    QVariantMap props() const override;
    std::shared_ptr<void> retain() override;
    QVariant metadata() const override;
    QString componentId() const override;
    QString type() const override;
    QAbstractItemModel *children() const override;
    bool lazyChildren() const override { return true; }
    bool write(const QString &, const QVariant &) override;
    bool invokeAction(const QString &, const QVariantMap &) override;
    void observeMetadata(bool) override;
private:
    QVariant unwrap(const QVariant &) const;
    QPointer<ComponentNode> m_node;
    SourcePool *m_pool;
    mutable QHash<ChildListModel *, QAbstractItemModel *> m_lists;
    Subscription m_props, m_disposed, m_metadata;
    int m_metadataReaders = 0;
};
}
