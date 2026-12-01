// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <QObject>
#include <QPointer>
#include <QString>
#include <QtQml/qqmlregistration.h>
#include "a2uicontract_export.h"

namespace a2ui::quick::contract {
// Observe user edit transactions, including IME commits that TextEdit's native
// textEdited signal omits. On Qt 6.8, which has no textEdited signal, edits made
// by a host menu calling paste()/undo() look programmatic and are not reported.
// No private TextEdit APIs are used.
class A2UICONTRACT_EXPORT EditObserver : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(QObject *target READ target WRITE setTarget NOTIFY targetChanged)
public:
    using QObject::QObject;
    ~EditObserver() override;
    QObject *target() const { return m_target; }
    void setTarget(QObject *target);
protected:
    bool eventFilter(QObject *watched, QEvent *event) override;
signals:
    void targetChanged();
    void edited();
private slots:
    void nativeEdited();
private:
    void beginEdit(bool accept = true);
    void finishEdit();
    void publishEdit();
    QPointer<QObject> m_target;
    QMetaObject::Connection m_connection;
    QString m_before;
    int m_editDepth = 0;
    bool m_nativeSignal = false;
    bool m_acceptTransaction = true;
    bool m_publishing = false;
};
}
