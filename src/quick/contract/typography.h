// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <QFont>
#include <QColor>
#include <QVariantList>
#include <cmath>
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
    Q_INVOKABLE QColor contrastingText(const QColor &background, const QVariantList &candidates) const
    {
        const auto luminance = [](const QColor &color) {
            const auto linear = [](double value) { return value <= .04045 ? value / 12.92 : std::pow((value + .055) / 1.055, 2.4); };
            return .2126 * linear(color.redF()) + .7152 * linear(color.greenF()) + .0722 * linear(color.blueF());
        };
        const double base = luminance(background);
        const auto contrast = [base, &luminance](const QColor &color) {
            const double ink = luminance(color);
            return (qMax(base, ink) + .05) / (qMin(base, ink) + .05);
        };
        double best = 0;
        QColor result;
        for (const auto &candidate : candidates) {
            const auto color = candidate.value<QColor>();
            if (!color.isValid() || color.alpha() == 0) continue;
            const double ratio = contrast(color);
            if (ratio > best) { result = color; best = ratio; }
            if (ratio >= 4.5) return color;
        }
        if (!result.isValid()) return result;
        // Keep the palette hue when no foreground role is readable.
        const auto hsl = result.toHsl();
        const qreal target = (base + .05) / .05 >= 1.05 / (base + .05) ? 0 : 1;
        for (int step = 1; step <= 64; ++step) {
            const qreal tone = hsl.lightnessF() + (target - hsl.lightnessF()) * step / 64;
            result.setHslF(hsl.hslHueF(), hsl.hslSaturationF(), tone, hsl.alphaF());
            result = QColor::fromRgba(result.rgba());
            if (contrast(result) >= 4.5) break;
        }
        return result;
    }
    Q_INVOKABLE QFont resolved(QFont font) const
    {
        font.setResolveMask(QFont::AllPropertiesResolved);
        return font;
    }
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
