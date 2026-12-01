// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include <core/processing/messageprocessor.h>
#include <quick/registry/a2uibasiccatalog.h>
#include <quick/registry/a2uicatalog.h>
#include <quick/surface/a2uisurface.h>
#include <QFile>
#include <QGuiApplication>
#include <QJsonDocument>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQmlError>
#include <QQuickWindow>
#include <QtTest/QTest>
#include <memory>

QByteArray read(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) qFatal("Missing consumer resource");
    return file.readAll();
}
QQuickItem *findItem(QQuickItem *parent, const QString &name)
{
    if (parent->objectName() == name) return parent;
    for (auto *child : parent->childItems())
        if (auto *found = findItem(child, name)) return found;
    return nullptr;
}
int main(int argc, char **argv)
{
    QGuiApplication app(argc, argv);
    QQmlEngine engine;
    QObject::connect(&engine, &QQmlEngine::warnings, &engine, [](const QList<QQmlError> &errors) {
        if (!errors.isEmpty()) qFatal("QML warning: %s", qPrintable(errors.first().toString()));
    });
    a2ui::quick::A2uiCatalog custom;
    custom.setCatalogId(QStringLiteral("urn:package:custom:1"));
    if (!custom.addComponent(QStringLiteral("Tile"),
            QJsonDocument::fromJson(read(QStringLiteral(":/custom/Tile.schema.json"))).object(),
            QUrl(QStringLiteral("qrc:/custom/TileAdapter.qml")))) return 1;
    a2ui::MessageProcessor processor({a2ui::quick::A2uiBasicCatalog::createCatalog(&engine),
        custom.install(a2ui::quick::ImplementationRegistry::forEngine(&engine))});
    QQuickWindow window;
    window.resize(400, 300);
#ifdef QML_HOST
    QQmlComponent component(&engine, QUrl(QStringLiteral("qrc:/qt/qml/PackageDemo/Main.qml")));
    if (!component.isReady()) qFatal("%s", qPrintable(component.errorString()));
    std::unique_ptr<QObject> object(component.create());
    auto *surface = qobject_cast<a2ui::quick::A2uiSurface *>(object.get());
#else
    auto object = std::make_unique<a2ui::quick::A2uiSurface>();
    auto *surface = object.get();
    surface->setEngine(&engine);
#endif
    if (!surface) return 2;
    surface->setParentItem(window.contentItem());
    surface->setSize(QSizeF(400, 300));
    processor.processBytes(read(QStringLiteral(":/custom/message.json")));
    auto *model = processor.model().surface(u"s");
    if (!model) return 3;
    int actions = 0;
    auto subscription = model->actions().subscribe([&](QJsonObject action) {
        if (action.value(QStringLiteral("name")).toString() == QLatin1String("clicked")) ++actions;
    });
    surface->setSurface(model);
    window.show();
    QTest::qWait(200);
    auto *tile = findItem(surface, QStringLiteral("a2ui.s.tile"));
    auto *button = findItem(surface, QStringLiteral("a2ui.s.button"));
    if (!surface->ready() || !tile || !button || tile->property("label").toString() != QLatin1String("Custom component")) return 4;
    QTest::mouseClick(&window, Qt::LeftButton, Qt::NoModifier,
        button->mapToScene(QPointF(button->width() / 2, button->height() / 2)).toPoint());
    QTest::qWait(50);
    surface->setSurface(nullptr);
    return actions == 1 && model->subscriptionStats().total() == 0 ? 0 : 5;
}
