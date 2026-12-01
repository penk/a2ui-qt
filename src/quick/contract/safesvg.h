// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include <QObject>
#include <QtQml/qqmlregistration.h>
#include "a2uicontract_export.h"
namespace a2ui::quick::contract {
// SVG path data only: no XML, URLs, styles, entities or external resources.
class A2UICONTRACT_EXPORT SafeSvg : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON
public:
    using QObject::QObject;
    Q_INVOKABLE static QString prepare(const QString &path);
};
}
