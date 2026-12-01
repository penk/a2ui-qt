// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include <QJsonDocument>
#include <quick/surface/a2uisurface.h>
#include <quick/surface/surfacecontext.h>
#include <quick/nodes/nodeview.h>
#include <quick/registry/a2uibasiccatalog.h>
#include <quick/policy/a2uihost.h>
#include <core/processing/messageprocessor.h>
#include <QQuickWindow>
#include <QQmlComponent>
#include <QAccessible>
#include <QtTest>

namespace quicktest {
using namespace a2ui;
using namespace a2ui::quick;
inline QJsonObject json(const char *text) { return QJsonDocument::fromJson(text).object(); }
inline void settle() {
    for (int i = 0; i < 4; ++i) {
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QCoreApplication::processEvents();
    }
}
inline QList<NodeView *> views(QQuickItem *item) {
    QList<NodeView *> result;
    QSet<QObject *> visited;
    std::function<void(QObject *)> walk = [&](QObject *object) {
        if (!object || visited.contains(object)) return;
        visited.insert(object);
        if (auto *view = qobject_cast<NodeView *>(object)) result << view;
        if (auto *visual = qobject_cast<QQuickItem *>(object))
            for (auto *child : visual->childItems()) walk(child);
        for (auto *child : object->children()) walk(child);
    };
    walk(item);
    return result;
}
inline NodeView *view(QQuickItem *root, const QString &id) {
    for (auto *v : views(root)) if (v->facade() && v->facade()->componentId() == id) return v;
    return nullptr;
}
// Deliberately advertised Core types with no Quick registration. Keep missing
// implementation tests independent of the growing stock catalog.
inline Catalog unimplementedCatalog() {
    const auto base = Catalog::basic();
    auto doc = base.api().document();
    auto components = doc.value(QStringLiteral("components")).toObject();
    auto defs = doc.value(QStringLiteral("$defs")).toObject();
    auto any = defs.value(QStringLiteral("anyComponent")).toObject();
    auto alternatives = any.value(QStringLiteral("oneOf")).toArray();
    for (const auto &name : {QStringLiteral("FallbackOnly"), QStringLiteral("FallbackOther")}) {
        components[name] = QJsonObject{{QStringLiteral("type"), QStringLiteral("object")},
            {QStringLiteral("properties"), QJsonObject{{QStringLiteral("component"), QJsonObject{{QStringLiteral("const"), name}}}}},
            {QStringLiteral("required"), QJsonArray{QStringLiteral("component")}}};
        alternatives << QJsonObject{{QStringLiteral("$ref"), QStringLiteral("#/components/") + name}};
    }
    doc[QStringLiteral("components")] = components;
    any[QStringLiteral("oneOf")] = alternatives;
    defs[QStringLiteral("anyComponent")] = any;
    doc[QStringLiteral("$defs")] = defs;
    QMap<QString, FunctionImplementation> functions;
    for (const auto &name : base.api().functions().keys()) functions.insert(name, *base.implementation(name));
    return Catalog(CatalogApi::fromJson(doc), functions);
}
struct Pipeline {
    // The warning sink must outlive the engine and its teardown callbacks.
    QStringList warnings;
    QQmlEngine engine;
    A2uiHost host;
    QQuickWindow window;
    std::unique_ptr<MessageProcessor> processor;
    QPointer<A2uiSurface> surface;
    QJsonArray outbound, errors, actions;
    std::vector<Subscription> listeners;
    int urlOpens = 0;
    explicit Pipeline(bool permissive = false, std::optional<Catalog> overrideCatalog = {}, bool strictValidation = false) {
        engine.addImportPath(QStringLiteral(A2UI_QML_DIR));
        host.configure(&engine);
        host.setOpenUrlHandler([this](const QUrl &) { ++urlOpens; });
        QObject::connect(&engine, &QQmlEngine::warnings, &engine, [this](const QList<QQmlError> &list) {
            for (const auto &w : list) warnings << w.toString();
        });
        auto basic = A2uiBasicCatalog::createCatalog(&engine);
        ProcessorOptions options;
        options.host = host.hostFunctions();
        if (permissive) options.validationConfig = std::nullopt;
        else options.validationConfig = strictValidation ? ValidationConfig{} : ValidationConfig{true, true, true, true, {}};
        processor = std::make_unique<MessageProcessor>(QList<Catalog>{overrideCatalog ? *overrideCatalog : basic}, options);
        processor->setOutboundListener([this](QJsonObject o) { validateOutbound(o); outbound << o; });
        QObject::connect(&processor->model(), &SurfaceGroupModel::surfaceAdded, &engine, [this](SurfaceModel *s) {
            listeners.push_back(s->errors().subscribe([this](const A2uiErrorInfo &e) { auto error = serializeError(e).value(QStringLiteral("error")).toObject(); if (e.surfaceId) error.insert(QStringLiteral("surfaceId"), *e.surfaceId); errors << error; }));
            listeners.push_back(s->actions().subscribe([this](const QJsonObject &o) { actions << o; }));
            mount(s);
        });
        window.setColor(Qt::white);
        window.resize(720, 600);
        window.show();
    }
    void mount(SurfaceModel *model) {
        if (!surface) {
            surface = new A2uiSurface(window.contentItem());
            surface->setEngine(&engine);
            surface->setSize(QSizeF(720, 600));
        }
        surface->setSurface(model);
    }
    ~Pipeline() {
        delete surface;
        settle();
        processor.reset();
        settle();
    }
    void process(QJsonValue messages) { processor->processMessages(messages); settle(); }
    SurfaceModel *model() const { const auto ids = processor->model().surfaceIds(); return ids.isEmpty() ? nullptr : processor->model().surface(ids.first()); }
    NodeView *node(const QString &id) const { return surface ? view(surface, id) : nullptr; }
    QQuickItem *item(const QString &id) const { auto *v = node(id); return v ? v->implementation() : nullptr; }
    bool click(const QString &id) {
        auto *v = node(id);
        auto *target = v ? v->accessibilityTarget() : nullptr;
        if (!target || !target->isEnabled() || target->width() <= 0 || target->height() <= 0) return false;
        QTest::mouseClick(&window, Qt::LeftButton, Qt::NoModifier, target->mapToScene(QPointF(target->width()/2, target->height()/2)).toPoint());
        settle();
        return true;
    }
    bool input(const QString &id, const QString &text) {
        auto *root = item(id);
        auto *target = root ? root->property("input").value<QQuickItem *>() : nullptr;
        if (!target) return false;
        target->forceActiveFocus();
        QTest::keyClick(&window, Qt::Key_A, Qt::ControlModifier);
        for (const auto c : text) QTest::keyClick(&window, c.toLatin1());
        settle();
        return true;
    }
    void clearEvents() { errors = {}; actions = {}; outbound = {}; }
};
inline QJsonObject create(QJsonArray components, QJsonObject data = {}, QString id = QStringLiteral("s")) {
    return {{QStringLiteral("version"), QStringLiteral("1.0")}, {QStringLiteral("createSurface"), QJsonObject{
        {QStringLiteral("surfaceId"), id}, {QStringLiteral("catalogId"), Catalog::basic().api().id()},
        {QStringLiteral("components"), components}, {QStringLiteral("dataModel"), data}}}};
}
inline QJsonArray components(const char *text) { return QJsonDocument::fromJson(text).array(); }
}
