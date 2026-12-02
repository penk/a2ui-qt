// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include <QObject>
#include <QVariant>
#include <QColor>
#include <QtQml/qqmlregistration.h>
#include <a2uidata_export.h>

namespace a2ui::quick::data {
class A2UIDATA_EXPORT ChartGeometry : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON
public:
    using QObject::QObject;
    Q_INVOKABLE QVariantMap build(const QVariant &series, const QString &axis,
                                  bool bars, bool stacked) const;
    Q_INVOKABLE QVariantMap pie(const QVariant &values) const;
    Q_INVOKABLE QColor color(int index, const QColor &background) const;
};
}
