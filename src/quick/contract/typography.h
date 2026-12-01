// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <QFont>
#include <QObject>
#include <QtQml/qqmlregistration.h>
#include "a2uicontract_export.h"

namespace a2ui::quick::contract {
class A2UICONTRACT_EXPORT Typography : public QObject
{
    Q_OBJECT
    QML_ANONYMOUS
public:
    using QObject::QObject;
    Q_INVOKABLE QFont scaled(QFont font, qreal scale, bool italic) const
    {
        if (font.pixelSize() > 0)
            font.setPixelSize(qMax(1, qRound(font.pixelSize() * scale)));
        else
            font.setPointSizeF(qMax(1., font.pointSizeF() * scale));
        font.setItalic(font.italic() || italic);
        return font;
    }
};
}
