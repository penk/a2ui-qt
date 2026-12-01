// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <a2uicontract_export.h>
#include <QObject>
#include <QVariantMap>
#include <QtQml/qqmlregistration.h>

namespace a2ui::quick::contract {
// Locale and ISO conversion only; independent of protocol and Core.
class A2UICONTRACT_EXPORT TemporalValue : public QObject
{
    Q_OBJECT
    QML_ANONYMOUS
public:
    using QObject::QObject;
    Q_INVOKABLE QVariantMap describe(const QString &value, bool date, bool time,
                                    const QString &minimum, const QString &maximum) const;
    Q_INVOKABLE QVariantMap edit(const QString &dateText, const QString &timeText,
                                bool date, bool time, const QString &previous,
                                const QString &minimum, const QString &maximum) const;
    Q_INVOKABLE QString dateText(int year, int month, int day) const;
    Q_INVOKABLE QString timeText(int hour, int minute, int second) const;
};
}
