// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include "a2uicontract_export.h"
#include <QQuickItem>
#include <QPointer>
#include <QtQml/qqmlregistration.h>

namespace a2ui::quick::contract {
// Observes native clicked signals without replacing the component's handler or
// knowing its implementation type. Non-control triggers can use a TapHandler.
class A2UICONTRACT_EXPORT ActivationObserver : public QObject {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(QQuickItem *target READ target WRITE setTarget NOTIFY targetChanged)
public:
    using QObject::QObject;
    QQuickItem *target() const { return m_target; }
    void setTarget(QQuickItem *target);
    Q_INVOKABLE void refresh();
signals:
    void targetChanged();
    void activated();
private:
    QPointer<QQuickItem> m_target;
    QList<QMetaObject::Connection> m_connections;
};
}
