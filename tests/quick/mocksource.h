// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "quick/contract/childrenmodel.h"
#include "quick/contract/childview.h"
#include <quick/registry/basicresources.h>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickWindow>
#include <QtTest>
#include <functional>

using namespace a2ui::quick::contract;

class MockList : public QAbstractListModel
{
public:
    struct Entry { QString id; NodeSource *node; };
    QList<Entry> entries;
    using QAbstractListModel::QAbstractListModel;
    int rowCount(const QModelIndex &parent = {}) const override { return parent.isValid() ? 0 : entries.size(); }
    QHash<int, QByteArray> roleNames() const override { return {{Qt::UserRole, "node"}, {Qt::UserRole + 1, "instanceId"}}; }
    QVariant data(const QModelIndex &index, int role) const override {
        if (!index.isValid() || index.row() >= entries.size()) return {};
        if (role == Qt::UserRole) return QVariant::fromValue(entries[index.row()].node);
        if (role == Qt::UserRole + 1) return entries[index.row()].id;
        return {};
    }
    void insert(int at, const QString &id, NodeSource *node) {
        beginInsertRows({}, at, at); entries.insert(at, {id, node}); endInsertRows();
    }
    void remove(int at) { beginRemoveRows({}, at, at); entries.removeAt(at); endRemoveRows(); }
    void move(int first, int count, int dest) {
        QVERIFY(beginMoveRows({}, first, first + count - 1, {}, dest));
        QList<Entry> moving;
        for (int i = 0; i < count; ++i) moving << entries.takeAt(first);
        int at = dest > first ? dest - count : dest;
        for (int i = 0; i < count; ++i) entries.insert(at + i, moving[i]);
        endMoveRows();
    }
    void replace(int at, NodeSource *node) {
        entries[at].node = node;
        emit dataChanged(index(at), index(at), {Qt::UserRole});
    }
};

class MockSource : public NodeSource
{
public:
    explicit MockSource(QString type, QString id = QStringLiteral("node"), QObject *parent = nullptr)
        : NodeSource(parent), component(std::move(type)), id(std::move(id)), list(this) {}
    QString component, id;
    QVariantMap values;
    QVariant envelope;
    MockList list;
    int writes = 0, invocations = 0, metadataLeases = 0;
    bool writable = true, actionAvailable = true, throws = false;
    QString lastProperty;
    QVariant lastValue;
    QVariantMap lastOptions;
    std::function<void()> onAction;
    QVariantMap props() const override { return values; }
    QVariant metadata() const override { return envelope; }
    QString componentId() const override { return id; }
    QString type() const override { return component; }
    QAbstractItemModel *children() const override { return const_cast<MockList *>(&list); }
    bool write(const QString &property, const QVariant &value) override {
        if (throws) throw 1;
        if (!writable) return false;
        ++writes; lastProperty = property; lastValue = value;
        set(property, value); return true;
    }
    bool invokeAction(const QString &property, const QVariantMap &options) override {
        if (throws) throw 1;
        if (!actionAvailable) return false;
        ++invocations; lastProperty = property; lastOptions = options;
        if (onAction) onAction();
        return true;
    }
    void observeMetadata(bool observed) override { metadataLeases += observed ? 1 : -1; }
    void set(const QString &key, const QVariant &value) { values.insert(key, value); emit propsChanged(); }
    void changeType(const QString &type) { component = type; emit identityChanged(); }
};

class MockView : public AbstractNodeView
{
    Q_OBJECT
public:
    MockView(Node *node, QQmlEngine *engine, QQuickItem *parent) : AbstractNodeView(parent), m_node(node), m_engine(engine) {
        connect(node, &Node::identityChanged, this, &MockView::refresh);
        refresh();
    }
    bool hasContents() const override { return m_item; }
    qreal contractMargin() const override { return m_item ? m_item->property("contractMargin").toDouble() : 0; }
    QQuickItem *implementation() const { return m_item; }
    void refresh() {
        if (m_type == m_node->type() && m_item) return;
        delete m_item;
        m_item = nullptr;
        m_type = m_node->type();
        if (m_type == QLatin1String("Box")) {
            m_item = new QQuickItem(this);
            m_item->setImplicitWidth(40);
            m_item->setImplicitHeight(20);
        } else if (QStringList{QStringLiteral("Text"), QStringLiteral("Row"), QStringLiteral("Column"),
                              QStringLiteral("Button"), QStringLiteral("TextField")}.contains(m_type)) {
            a2ui::quick::initializeBasicResources();
            QQmlComponent component(m_engine);
            component.loadUrl(QUrl(QStringLiteral("qrc:/qt/qml/A2UI/Basic/%1.qml").arg(m_type)));
            if (component.isError()) qFatal("%s", qPrintable(component.errorString()));
            auto *object = component.beginCreate(m_engine->rootContext());
            if (!object) qFatal("%s", qPrintable(component.errorString()));
            m_item = qobject_cast<QQuickItem *>(object);
            m_item->setParentItem(this);
            m_item->setParent(this);
            component.setInitialProperties(m_item, {{QStringLiteral("node"), QVariant::fromValue(m_node)}});
            component.completeCreate();
            if (component.isError()) qFatal("%s", qPrintable(component.errorString()));
            m_item->setObjectName(QStringLiteral("mock.") + m_node->componentId());
        }
        if (m_item) {
            connect(m_item, &QQuickItem::implicitWidthChanged, this, &MockView::sync);
            connect(m_item, &QQuickItem::implicitHeightChanged, this, &MockView::sync);
        }
        sync();
        emit hasContentsChanged();
    }
protected:
    void geometryChange(const QRectF &geometry, const QRectF &old) override {
        AbstractNodeView::geometryChange(geometry, old);
        if (m_item) m_item->setSize(geometry.size());
    }
private:
    void sync() {
        setImplicitWidth(m_item ? m_item->implicitWidth() : 0);
        setImplicitHeight(m_item ? m_item->implicitHeight() : 0);
        if (m_item) m_item->setSize(size());
    }
    Node *m_node;
    QQmlEngine *m_engine;
    QString m_type;
    QQuickItem *m_item = nullptr;
};
class MockFactory : public ViewFactory
{
public:
    explicit MockFactory(QQmlEngine *engine) : m_engine(engine) {}
    int created = 0;
    QStringList parentTypes;
    AbstractNodeView *create(Node *node, QQuickItem *parent, const QString &parentType) override {
        ++created; parentTypes << parentType;
        return new MockView(node, m_engine, parent);
    }
private:
    QQmlEngine *m_engine;
};

struct Scene {
    QQmlEngine engine;
    MockFactory factory{&engine};
    QQuickWindow window;
    QPointer<ChildView> root;
    explicit Scene(Node *node) {
        engine.addImportPath(QStringLiteral(A2UI_QML_DIR));
        window.resize(640, 480);
        QQmlComponent component(&engine);
        // This is static test code, never agent content.
        component.setData("import QtQuick\nimport A2UI.Contract\nChildView {}", QUrl(QStringLiteral("qrc:/test-root.qml")));
        auto *context = ViewContext::get(window.contentItem());
        Q_ASSERT(context);
        context->setFactory(&factory);
        auto *object = component.beginCreate(engine.rootContext());
        if (!object) qFatal("%s", qPrintable(component.errorString()));
        root = qobject_cast<ChildView *>(object);
        root->setParentItem(window.contentItem());
        root->setParent(window.contentItem());
        component.setInitialProperties(root, {{QStringLiteral("node"), QVariant::fromValue(node)}});
        component.completeCreate();
        if (component.isError()) qFatal("%s", qPrintable(component.errorString()));
        if (!root->item())
            qFatal("Missing root view: node=%p source=%p parent=%p factory=%p created=%d", static_cast<void *>(root->node()), static_cast<void *>(node), static_cast<void *>(root->parentItem()), static_cast<void *>(context->factory()), factory.created);
        root->setSize(QSizeF(640, 480));
        window.show();
    }
    ~Scene() { delete root; }
    QQuickItem *implementation() const { return static_cast<MockView *>(root->item())->implementation(); }
};
