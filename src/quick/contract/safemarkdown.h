// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <QObject>
#include <QtQml/qqmlregistration.h>
#include "a2uicontract_export.h"

namespace a2ui::quick::contract {
class A2UICONTRACT_EXPORT SafeMarkdown : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON
public:
    using QObject::QObject;
    static constexpr qsizetype MaximumInput = 65536; // UTF-16 code units
    Q_INVOKABLE static QString prepare(const QString &input);
};
}
