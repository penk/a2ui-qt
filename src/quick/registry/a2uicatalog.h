// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include "implementationregistry.h"
#include <QtQml/qqmlregistration.h>

namespace a2ui { class MessageProcessor; }
namespace a2ui::quick {
/// Host-authored GUI-thread builder. Owns schema/callback copies, never agent code.
class A2UIQUICK_EXPORT A2uiCatalog : public QObject {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(QString catalogId READ catalogId WRITE setCatalogId NOTIFY catalogIdChanged)
    Q_PROPERTY(QString lastError READ lastError NOTIFY lastErrorChanged)
public:
    /// Creates a builder owned by parent. GUI thread only.
    explicit A2uiCatalog(QObject *parent = nullptr) : QObject(parent) {}
    /// Returns an owned ID copy. GUI thread only; no callbacks.
    QString catalogId() const { return m_id; }
    /// Sets the ID. Never throws; notification callbacks may reenter.
    void setCatalogId(QString id) noexcept;
    /// Returns an owned diagnostic copy. GUI thread only; no callbacks.
    QString lastError() const { return m_error; }
    /// Copies props schema and local QML URL. Never throws; notifications may reenter.
    /// Target names an Item-valued root property, then a descendant objectName; empty selects root.
    Q_INVOKABLE bool addComponent(QString name, QJsonObject schema, QUrl qmlUrl, QString accessibilityTarget = {}) noexcept;
    /// Copies a function schema and C++ callback. Never throws; notifications may reenter.
    /// An empty callback declares an agent function. Invocation context is a synchronous borrow.
    bool addFunction(QString name, QJsonObject schema, FunctionImplementation implementation = {}) noexcept;
    /// Installs into the QML engine only, before mounting. Never throws; notifications may reenter.
    /// C++ hosts should use install(processor, registry) to change both destinations together.
    Q_INVOKABLE bool registerWithEngine() noexcept;
    /// Returns an owned protocol document. GUI thread; throws A2uiCatalogError on invalid input.
    QJsonObject generatedDocument() const;
    /// Returns an owned executable catalog. GUI thread; throws on invalid schema/catalog.
    Catalog build() const;
    /// Installs engine entries only before mounting; throws on invalid/duplicate registration.
    Catalog install(ImplementationRegistry &) const;
    /// Preflights both destinations, then changes both or neither. GUI thread, before messages.
    /// Never throws. Owns installed copies; local notification callbacks may reenter after commit.
    bool install(MessageProcessor &, ImplementationRegistry &) noexcept;
signals:
    /// Emitted on a real ID transition, on the GUI thread.
    void catalogIdChanged();
    /// Emitted on any builder definition change, on the GUI thread.
    void changed();
    /// Emitted when lastError changes, including clearing, on the GUI thread.
    void lastErrorChanged();
    /// Emitted once for a refused operation. Message is an owned local diagnostic.
    void registrationFailed(QString message);
private:
    bool fail(QString message) noexcept;
    void clearError();
    QMap<QPair<QString, QString>, ComponentImplementation> prepare(ImplementationRegistry &, const Catalog &) const;
    QString m_id, m_error;
    QMap<QString, QJsonObject> m_schemas, m_functionSchemas;
    QMap<QString, FunctionImplementation> m_functions;
    QMap<QString, QUrl> m_urls;
    QMap<QString, QString> m_targets;
};
}
